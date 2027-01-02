using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.Rendering;

/// <summary>
/// GPU line-list renderer for pure-data <see cref="DebugDraw3D"/> primitives (ED-12).
/// Uses native ETopology.eLineList with cached depth-tested (eLEqual, depthWriteEnable=false) and overlay pipelines,
/// 2x growing vertex buffer uploaded via frame.Graph.ScheduleData, and 0 passes/uploads when empty.
/// </summary>
public sealed class DebugLineRenderer : IDisposable
{
    public const string DefaultShaderPath = "Shaders/DebugLines";
    private const string ParamBlockName = "lineParams";
    private const int InitialVertexCapacity = 4096;
    private const int RetireDelayFrames = 4;

    [StructLayout(LayoutKind.Explicit, Size = 64)]
    private struct CameraUniform
    {
        public const int Stride = 64;
        [FieldOffset(0)] public Matrix4x4 ViewProj;
    }

    private static readonly VertexInputsDescriptor LineVertexLayout = new()
    {
        stride = DebugLineVertex.Stride,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32B32_SFloat, offset = 0 },
            new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32A32_SFloat, offset = 12 },
        },
    };

    private static readonly InputAssemblyStates LineListAssembly = new()
    {
        topology = ETopology.eLineList,
    };

    private readonly string m_shaderPath;
    private readonly ShaderInfo m_shaderInfo;
    private readonly CPipelineStateObject m_depthTestedState;
    private readonly CPipelineStateObject m_overlayState;
    private readonly List<(Gfx.GPUBuffer Buffer, int FramesLeft)> m_retireQueue = new();

    private string m_structTypeName;
    private Gfx.GPUBuffer m_cameraBuffer;
    private Gfx.GPUBuffer m_vertexBuffer;
    private int m_vertexCapacity;
    private Gfx.ShaderStruct m_params;
    private bool m_disposed;

    public int LastRenderedVertexCount { get; private set; }
    public int LastShaderStructAllocations { get; private set; }
    public int VertexBufferCapacity => m_vertexCapacity;

    public DebugLineRenderer(string shaderPath = DefaultShaderPath)
    {
        m_shaderPath = string.IsNullOrWhiteSpace(shaderPath) ? DefaultShaderPath : shaderPath;
        m_shaderInfo = new ShaderInfo { path = m_shaderPath };
        m_depthTestedState = CreateLinePipelineState(depthTest: true);
        m_overlayState = CreateLinePipelineState(depthTest: false);
    }

    private static CPipelineStateObject CreateLinePipelineState(bool depthTest)
    {
        var state = ScriptRenderGraph.CreatePipelineStates();
        state.depthStencilStates.depthTestEnable = depthTest;
        state.depthStencilStates.depthWriteEnable = false;
        state.depthStencilStates.depthCompareOp = ECompareOp.eLEqual;
        state.rasterizationStates.cullMode = ECullMode.eNone;
        var blend = state.colorAttachments.attachmentBlendStates[0];
        blend.blendEnable = true;
        blend.channelMask = EColorChannelMask.eRGBA;
        blend.sourceColorBlendFactor = EBlendFactor.eSrcAlpha;
        blend.destColorBlendFactor = EBlendFactor.eOneMinusSrcAlpha;
        blend.sourceAlphaBlendFactor = EBlendFactor.eOne;
        blend.destAlphaBlendFactor = EBlendFactor.eOneMinusSrcAlpha;
        blend.colorBlendOp = EBlendOp.eAdd;
        blend.alphaBlendOp = EBlendOp.eAdd;
        return state;
    }

    /// <summary>
    /// Emits built-in scene visualizations (grid + origin axes, Directional/Point/Spot lights using solved world
    /// matrices, and Scene Camera frustums) into <paramref name="draw"/> according to <paramref name="options"/>.
    /// </summary>
    public static void EmitSceneVisualizations(
        DebugDraw3D draw,
        DebugDrawOptions options,
        Scene scene,
        SceneComponentRegistry registry,
        IReadOnlyDictionary<string, Matrix4x4> worlds,
        float aspectRatio)
    {
        if (draw == null || !options.Enabled) return;

        if (options.ShowGrid)
        {
            draw.DrawGrid(
                Vector3.Zero,
                halfCount: 12,
                cellSize: 1.0f,
                majorEvery: 4,
                minorColor: new Vector4(0.38f, 0.44f, 0.52f, 0.45f),
                majorColor: new Vector4(0.58f, 0.68f, 0.78f, 0.72f));
            // Origin X/Y/Z axis indicators
            draw.DrawLine(Vector3.Zero, new Vector3(1.5f, 0f, 0f), new Vector4(0.95f, 0.22f, 0.22f, 0.95f));
            draw.DrawLine(Vector3.Zero, new Vector3(0f, 1.5f, 0f), new Vector4(0.22f, 0.92f, 0.30f, 0.95f));
            draw.DrawLine(Vector3.Zero, new Vector3(0f, 0f, 1.5f), new Vector4(0.24f, 0.52f, 0.98f, 0.95f));
        }

        if (scene?.Entities == null) return;

        float aspect = float.IsFinite(aspectRatio) && aspectRatio > 0.05f ? aspectRatio : (16f / 9f);
        for (int i = 0; i < scene.Entities.Count; ++i)
        {
            Entity entity = scene.Entities[i];
            if (entity == null) continue;

            Matrix4x4 world = worlds != null && !string.IsNullOrEmpty(entity.Id) && worlds.TryGetValue(entity.Id, out var w)
                ? w
                : (entity.Transform != null
                    ? SceneTransformMath.CreateModelMatrix(
                        SceneTransformMath.ToVector3(entity.Transform.Position),
                        SceneTransformMath.ToVector3(entity.Transform.Rotation),
                        SceneTransformMath.ToVector3(entity.Transform.Scale))
                    : Matrix4x4.Identity);
            Vector3 worldPos = world.Translation;

            if (options.ShowLights && registry != null)
            {
                if (entity.TryGetComponent(out DirectionalLight dirLight, registry))
                {
                    Vector3 dir = ForwardPbrMath.GetWorldLightDirection(world);
                    Vector4 c = new(
                        Math.Clamp(dirLight.Color.X, 0.2f, 1f),
                        Math.Clamp(dirLight.Color.Y, 0.2f, 1f),
                        Math.Clamp(dirLight.Color.Z, 0.2f, 1f),
                        0.95f);
                    draw.DrawCross(worldPos, 0.45f, c);
                    draw.DrawRay(worldPos, dir, 2.2f, c);
                    Vector3 right = Vector3.Normalize(Vector3.Cross(MathF.Abs(dir.Y) < 0.99f ? Vector3.UnitY : Vector3.UnitX, dir));
                    draw.DrawRay(worldPos + right * 0.25f, dir, 1.8f, c);
                    draw.DrawRay(worldPos - right * 0.25f, dir, 1.8f, c);
                }

                if (entity.TryGetComponent(out PointLight pointLight, registry) && pointLight.Enabled && pointLight.Range > 0f)
                {
                    Vector4 c = new(
                        Math.Clamp(pointLight.Color.X, 0.25f, 1f),
                        Math.Clamp(pointLight.Color.Y, 0.25f, 1f),
                        Math.Clamp(pointLight.Color.Z, 0.25f, 1f),
                        0.85f);
                    draw.DrawCross(worldPos, 0.35f, c, overlay: true);
                    draw.DrawWireSphere(worldPos, Math.Clamp(pointLight.Range, 0.05f, 200f), c, segments: 20);
                }

                if (entity.TryGetComponent(out SpotLight spotLight, registry) && spotLight.Enabled && spotLight.Range > 0f)
                {
                    Vector3 dir = ForwardPbrMath.GetWorldLightDirection(world);
                    Vector4 c = new(
                        Math.Clamp(spotLight.Color.X, 0.25f, 1f),
                        Math.Clamp(spotLight.Color.Y, 0.25f, 1f),
                        Math.Clamp(spotLight.Color.Z, 0.25f, 1f),
                        0.90f);
                    float range = Math.Clamp(spotLight.Range, 0.05f, 200f);
                    float outerDeg = float.IsFinite(spotLight.OuterConeDegrees)
                        ? Math.Clamp(spotLight.OuterConeDegrees, 1f, 85f)
                        : 35f;
                    float outerRad = outerDeg * (MathF.PI / 180f);
                    draw.DrawCross(worldPos, 0.30f, c, overlay: true);
                    draw.DrawCone(worldPos, dir, range, outerRad, c, segments: 20);
                    float rawInner = float.IsFinite(spotLight.InnerConeDegrees) ? spotLight.InnerConeDegrees : 0.5f;
                    float innerDeg = Math.Clamp(rawInner, 0.5f, outerDeg);
                    if (innerDeg < outerDeg - 0.5f)
                    {
                        draw.DrawCone(worldPos, dir, range, innerDeg * (MathF.PI / 180f),
                            new Vector4(c.X, c.Y, c.Z, 0.45f), segments: 12);
                    }
                }
            }

            if (options.ShowCameras && entity.Camera != null && entity.Camera.InvalidField == null)
            {
                Camera cam = entity.Camera;
                Vector3 forward = ForwardPbrMath.GetWorldLightDirection(world);
                Vector3 upVec = new(world.M21, world.M22, world.M23);
                if (upVec.LengthSquared() < 1e-6f) upVec = Vector3.UnitY;
                else upVec = Vector3.Normalize(upVec);
                if (MathF.Abs(Vector3.Dot(forward, upVec)) > 0.99f)
                    upVec = MathF.Abs(forward.Y) < 0.99f ? Vector3.UnitY : Vector3.UnitX;

                float nearPlane = MathF.Max(0.05f, cam.NearClip);
                float farPlane = MathF.Min(MathF.Max(nearPlane + 0.5f, cam.FarClip), 12.0f);
                Matrix4x4 view = Matrix4x4.CreateLookAt(worldPos, worldPos + forward, upVec);
                Matrix4x4 proj = Matrix4x4.CreatePerspectiveFieldOfView(
                    cam.VerticalFovDegrees * (MathF.PI / 180f), aspect, nearPlane, farPlane);
                if (Matrix4x4.Invert(view * proj, out Matrix4x4 invVp))
                {
                    draw.DrawFrustum(invVp, new Vector4(0.95f, 0.95f, 0.98f, 0.85f));
                }
            }
        }
    }

    /// <summary>
    /// Records the debug wireframe pass into <paramref name="frame"/>'s Graph (loading frame.Color and optionally
    /// <paramref name="depthTarget"/>). No-ops with 0 passes and 0 uploads when <paramref name="draw"/> is empty.
    /// </summary>
    public bool RecordPass(ViewportFrame frame, DebugDraw3D draw, Matrix4x4 viewProj, Gfx.ImageHandle depthTarget, bool hasDepthTarget)
    {
        LastRenderedVertexCount = 0;
        LastShaderStructAllocations = 0;
        if (m_disposed || frame == null || draw == null || draw.IsEmpty)
        {
            TickRetireQueue();
            return true;
        }

        int depthCount = draw.DepthTestedVertexCount;
        int overlayCount = draw.OverlayVertexCount;
        int total = depthCount + overlayCount;
        if (total <= 0)
        {
            TickRetireQueue();
            return true;
        }

        Gfx.CRenderBackend device = frame.Device;
        Gfx.GPUGraph graph = frame.Graph;

        if (string.IsNullOrEmpty(m_structTypeName))
        {
            var root = device.FindShaderRootStructData(m_shaderPath);
            var block = root?.m_SubStructReferences?.FirstOrDefault(r => r.m_Name == ParamBlockName) ?? default;
            if (string.IsNullOrEmpty(block.m_StructTypeName))
                return true; // Fail soft if a custom project does not bundle DebugLines.slang.
            m_structTypeName = block.m_StructTypeName;
        }

        TickRetireQueue();

        if (m_cameraBuffer == null)
        {
            m_cameraBuffer = device.CreateGPUBuffer(
                EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, CameraUniform.Stride);
        }

        if (m_params == null)
        {
            m_params = device.CreateShaderStruct(m_structTypeName);
            m_params.SetBuffer("camera", Gfx.BufferHandle.FromGPUBuffer(m_cameraBuffer), 0u);
            LastShaderStructAllocations++;
        }

        EnsureVertexCapacity(device, total);

        var cam = new CameraUniform { ViewProj = Matrix4x4.Transpose(viewProj) };
        graph.ScheduleData(
            Gfx.BufferHandle.FromGPUBuffer(m_cameraBuffer),
            MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref cam, 1)),
            0);

        Gfx.BufferHandle vbHandle = Gfx.BufferHandle.FromGPUBuffer(m_vertexBuffer);
        if (depthCount > 0)
        {
            graph.ScheduleData(vbHandle, MemoryMarshal.AsBytes(draw.DepthTestedVertices), 0);
        }
        if (overlayCount > 0)
        {
            graph.ScheduleData(vbHandle, MemoryMarshal.AsBytes(draw.OverlayVertices), (ulong)depthCount * DebugLineVertex.Stride);
        }

        var colorLoad = AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore);
        bool useDepthPass = depthCount > 0 && hasDepthTarget;
        RenderPass pass = useDepthPass
            ? RenderPass.New(
                frame.Color,
                depthTarget,
                colorLoad,
                AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore))
            : RenderPass.New(frame.Color, colorLoad);

        pass.SetInputAssemblyStates(LineListAssembly);

        if (depthCount > 0)
        {
            var state = useDepthPass ? m_depthTestedState : m_overlayState;
            pass.Batch(DrawCallBatch.New()
                .SetPipelineState(state)
                .SetInputAssemblyStates(LineListAssembly)
                .SetShaderInfo(m_shaderInfo)
                .SetParam(ParamBlockName, m_params)
                .VertexStream("lines", LineVertexLayout)
                .DrawCall(DrawCall.New()
                    .SetVertexBuffer("lines", vbHandle)
                    .Draw((uint)depthCount, 1u, 0u, 0u)));
        }

        if (overlayCount > 0)
        {
            pass.Batch(DrawCallBatch.New()
                .SetPipelineState(m_overlayState)
                .SetInputAssemblyStates(LineListAssembly)
                .SetShaderInfo(m_shaderInfo)
                .SetParam(ParamBlockName, m_params)
                .VertexStream("lines", LineVertexLayout)
                .DrawCall(DrawCall.New()
                    .SetVertexBuffer("lines", vbHandle)
                    .Draw((uint)overlayCount, 1u, (uint)depthCount, 0u)));
        }

        graph.Rast(pass);
        LastRenderedVertexCount = total;
        return true;
    }

    private void EnsureVertexCapacity(Gfx.CRenderBackend device, int requiredVertices)
    {
        if (m_vertexBuffer != null && m_vertexCapacity >= requiredVertices)
            return;
        int nextCap = m_vertexCapacity > 0 ? m_vertexCapacity : InitialVertexCapacity;
        while (nextCap < requiredVertices)
            nextCap *= 2;
        if (m_vertexBuffer != null)
            m_retireQueue.Add((m_vertexBuffer, RetireDelayFrames));
        m_vertexBuffer = device.CreateGPUBuffer(
            EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst,
            (ulong)nextCap,
            DebugLineVertex.Stride);
        m_vertexCapacity = nextCap;
    }

    private void TickRetireQueue()
    {
        for (int i = m_retireQueue.Count - 1; i >= 0; --i)
        {
            var entry = m_retireQueue[i];
            if (entry.FramesLeft <= 1)
            {
                entry.Buffer?.Dispose();
                m_retireQueue.RemoveAt(i);
            }
            else
            {
                m_retireQueue[i] = (entry.Buffer, entry.FramesLeft - 1);
            }
        }
    }

    public void Dispose()
    {
        if (m_disposed) return;
        m_disposed = true;
        m_params?.Dispose();
        m_params = null;
        m_cameraBuffer?.Dispose();
        m_cameraBuffer = null;
        m_vertexBuffer?.Dispose();
        m_vertexBuffer = null;
        for (int i = 0; i < m_retireQueue.Count; ++i)
            m_retireQueue[i].Buffer?.Dispose();
        m_retireQueue.Clear();
        m_vertexCapacity = 0;
    }
}
