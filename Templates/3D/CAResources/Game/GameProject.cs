using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Cascaded.Math3D;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

public sealed class GameProject : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines registrations)
    {
        registrations.RegisterGraph(ViewportPurpose.Preview, () => new BasicLit3DPipeline());
        registrations.RegisterGraph(ViewportPurpose.Game, () => new BasicLit3DPipeline());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

internal sealed class BasicLit3DPipeline : IViewportPipeline, IViewportReloadState
{
    private const string LitShaderPath = "Shaders/BasicLit";
    private const string ParamBlockName = "sceneParams";
    private const uint VertexStride = 36; // 9 floats: pos(3), normal(3), color(3)

    [StructLayout(LayoutKind.Explicit, Size = 64)]
    private struct CameraUniform
    {
        public const int Stride = 64;
        [FieldOffset(0)] public Matrix4x4 ViewProj;
        public static CameraUniform Create(Matrix4x4 vp) => new() { ViewProj = Matrix4x4.Transpose(vp) };
    }

    [StructLayout(LayoutKind.Explicit, Size = 80)]
    private struct ObjectUniform
    {
        public const int Stride = 80;
        [FieldOffset(0)] public Matrix4x4 Model;
        [FieldOffset(64)] public Vector4 Tint;
        public static ObjectUniform Create(Matrix4x4 m, Vector4 tint) => new()
        {
            Model = Matrix4x4.Transpose(m),
            Tint = tint,
        };
    }

    private sealed class BufferEntry : IDisposable
    {
        internal Gfx.GPUBuffer Buffer;
        internal byte[] Bytes;
        public void Dispose() => Buffer?.Dispose();
    }

    private readonly SceneViewCamera3D previewCamera = new();
    private readonly Dictionary<string, BufferEntry> buffers = new(StringComparer.Ordinal);
    private int generation = -1;
    private bool cameraFitted;
    private float gameElapsed;

    private static readonly float[] UnitCubeVertices = BuildUnitCubeVertices();
    private static readonly uint[] UnitCubeIndices = BuildUnitCubeIndices();

    private static float[] BuildUnitCubeVertices()
    {
        var list = new List<float>(24 * 9);
        void Face(Vector3 n, Vector3 a, Vector3 b, Vector3 c, Vector3 d)
        {
            foreach (var p in new[] { a, b, c, d })
            {
                list.Add(p.X); list.Add(p.Y); list.Add(p.Z);
                list.Add(n.X); list.Add(n.Y); list.Add(n.Z);
                list.Add(1f); list.Add(1f); list.Add(1f);
            }
        }
        const float h = 0.5f;
        Face(new Vector3(0, 0, 1), new(-h, -h, h), new(h, -h, h), new(h, h, h), new(-h, h, h));
        Face(new Vector3(0, 0, -1), new(h, -h, -h), new(-h, -h, -h), new(-h, h, -h), new(h, h, -h));
        Face(new Vector3(0, 1, 0), new(-h, h, h), new(h, h, h), new(h, h, -h), new(-h, h, -h));
        Face(new Vector3(0, -1, 0), new(-h, -h, -h), new(h, -h, -h), new(h, -h, h), new(-h, -h, h));
        Face(new Vector3(1, 0, 0), new(h, -h, h), new(h, -h, -h), new(h, h, -h), new(h, h, h));
        Face(new Vector3(-1, 0, 0), new(-h, -h, -h), new(-h, -h, h), new(-h, h, h), new(-h, h, -h));
        return list.ToArray();
    }

    private static uint[] BuildUnitCubeIndices()
    {
        var idx = new uint[36];
        for (uint f = 0; f < 6; ++f)
        {
            uint v = f * 4;
            uint o = f * 6;
            idx[o + 0] = v + 0; idx[o + 1] = v + 1; idx[o + 2] = v + 2;
            idx[o + 3] = v + 0; idx[o + 4] = v + 2; idx[o + 5] = v + 3;
        }
        return idx;
    }

    public byte[] SaveViewportState() => previewCamera.SaveState(generation);

    public void RestoreViewportState(byte[] bytes)
    {
        if (bytes != null && previewCamera.RestoreState(bytes, out int restored))
        {
            generation = restored;
            cameraFitted = true;
        }
    }

    private static Vector4 TintForEntity(string name, int index)
    {
        if (!string.IsNullOrEmpty(name))
        {
            if (name.Contains("Ground", StringComparison.OrdinalIgnoreCase))
                return new Vector4(0.46f, 0.56f, 0.50f, 1.0f);
            if (name.Contains("Hero", StringComparison.OrdinalIgnoreCase))
                return new Vector4(0.94f, 0.58f, 0.24f, 1.0f);
            if (name.Contains("Accent", StringComparison.OrdinalIgnoreCase))
                return new Vector4(0.24f, 0.76f, 0.92f, 1.0f);
        }
        return (index % 3) switch
        {
            0 => new Vector4(0.92f, 0.42f, 0.36f, 1.0f),
            1 => new Vector4(0.32f, 0.80f, 0.62f, 1.0f),
            _ => new Vector4(0.74f, 0.52f, 0.92f, 1.0f),
        };
    }

    public bool Render(ViewportFrame frame)
    {
        var scene = frame.GetSceneSnapshot();
        var items = new List<(string Id, Matrix4x4 Model, Vector4 Tint)>();

        if (scene != null)
        {
            int idx = 0;
            foreach (var entity in scene.Entities)
            {
                if (entity == null || string.IsNullOrEmpty(entity.Id)) continue;
                var t = entity.Transform ?? Transform.Identity();
                var model = Space3D.CreateModelMatrix(
                    new Vector3(t.Position.x, t.Position.y, t.Position.z),
                    new Vector3(t.Rotation.x, t.Rotation.y, t.Rotation.z),
                    new Vector3(t.Scale.x, t.Scale.y, t.Scale.z));
                if (frame.Purpose == ViewportPurpose.Game &&
                    entity.Name != null && entity.Name.Contains("Hero", StringComparison.OrdinalIgnoreCase))
                {
                    model = Matrix4x4.CreateRotationY(gameElapsed * 0.8f) * model;
                }
                items.Add((entity.Id, model, TintForEntity(entity.Name, idx++)));
            }
        }
        if (items.Count == 0)
        {
            items.Add(("__default_cube__", Matrix4x4.CreateRotationY(gameElapsed * 0.6f), new Vector4(0.94f, 0.58f, 0.24f, 1.0f)));
        }

        if (generation != frame.DocumentGeneration)
        {
            generation = frame.DocumentGeneration;
            cameraFitted = false;
        }

        Matrix4x4 viewProj;
        Vector3 clearColor;
        if (frame.Purpose == ViewportPurpose.Preview)
        {
            clearColor = new Vector3(0.42f, 0.62f, 0.84f);
            if (!cameraFitted && frame.Height > 0)
            {
                var focus = Bounds3D.FromCenterHalfExtents(new Vector3(0f, 0.8f, 0f), new Vector3(3.5f, 2.0f, 3.5f));
                previewCamera.Frame(focus, (float)frame.Width / frame.Height, resetOrientation: true);
                previewCamera.Navigate(new CameraNavigationInput(0, 0, -45, 25, 0, 0, 0, 0, 0, 0, 0, false, false, false, false), frame.Height);
                cameraFitted = true;
            }
            var nav = frame.Navigation;
            previewCamera.Navigate(new CameraNavigationInput(
                nav.RightDragX, nav.RightDragY,
                nav.AltLeftDragX, nav.AltLeftDragY,
                nav.MiddleDragX, nav.MiddleDragY,
                nav.Wheel,
                nav.MoveRight, nav.MoveUp, nav.MoveForward,
                nav.DeltaSeconds,
                nav.RightHeld, nav.FastModifier, nav.SlowModifier, nav.FrameSelectedPressed), frame.Height);
            viewProj = CameraProjection3D.CreateViewProjection(
                previewCamera.ViewMatrix(), previewCamera.FieldOfViewDegrees, frame.Width, frame.Height,
                previewCamera.NearClip, previewCamera.FarClip);
        }
        else
        {
            gameElapsed += Math.Clamp(frame.Navigation.DeltaSeconds > 0f ? frame.Navigation.DeltaSeconds : 1f / 60f, 0f, 0.1f);
            clearColor = new Vector3(0.38f, 0.58f, 0.82f);
            var view = Matrix4x4.CreateLookAt(new Vector3(4.2f, 3.2f, 5.8f), new Vector3(0.4f, 0.5f, 0f), Space3D.Up);
            viewProj = CameraProjection3D.CreateViewProjection(view, 55f, frame.Width, frame.Height, 0.1f, 200f);
        }

        return Submit(frame, items, viewProj, clearColor);
    }

    private bool Submit(ViewportFrame frame, List<(string Id, Matrix4x4 Model, Vector4 Tint)> items,
        Matrix4x4 viewProj, Vector3 clearColor)
    {
        var graph = frame.Graph;
        var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(clearColor.X, clearColor.Y, clearColor.Z, 1f));
        var root = frame.Device.FindShaderRootStructData(LitShaderPath);
        if (root == null)
        {
            frame.Diagnostic = $"Shader '{LitShaderPath}' is not mounted.";
            return false;
        }
        var blockRef = root.m_SubStructReferences?.FirstOrDefault(r => r.m_Name == ParamBlockName) ?? default;
        if (string.IsNullOrEmpty(blockRef.m_StructTypeName))
        {
            frame.Diagnostic = $"Shader '{LitShaderPath}' missing parameter block '{ParamBlockName}'.";
            return false;
        }
        string structTypeName = blockRef.m_StructTypeName;

        var staged = new Dictionary<string, BufferEntry>(StringComparer.Ordinal);
        var used = new HashSet<string>(StringComparer.Ordinal);
        var writes = new List<(string Key, BufferEntry Entry, byte[] Bytes, bool New, BufferEntry Replaced)>();
        var pending = new List<BufferEntry>();

        BufferEntry Stage(string key, ReadOnlySpan<byte> bytes, uint stride, EBufferUsage usage)
        {
            if (!used.Add(key)) return staged[key];
            buffers.TryGetValue(key, out var prev);
            var entry = prev;
            bool replace = entry == null || entry.Buffer.GetDescriptor().count * stride != (ulong)bytes.Length;
            if (replace)
            {
                var buf = frame.Device.CreateGPUBuffer(usage | EBufferUsage.eDataDst, (ulong)bytes.Length / stride, stride);
                entry = new BufferEntry { Buffer = buf };
                pending.Add(entry);
            }
            staged[key] = entry;
            if (entry.Bytes == null || !bytes.SequenceEqual(entry.Bytes))
                writes.Add((key, entry, bytes.ToArray(), replace, replace ? prev : null));
            return entry;
        }

        try
        {
            var camData = CameraUniform.Create(viewProj);
            Stage("camera", MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref camData, 1)),
                CameraUniform.Stride, EBufferUsage.eStructuredBuffer);
            Stage("cube_v", MemoryMarshal.AsBytes(UnitCubeVertices.AsSpan()), VertexStride, EBufferUsage.eVertexBuffer);
            Stage("cube_i", MemoryMarshal.AsBytes(UnitCubeIndices.AsSpan()), sizeof(uint), EBufferUsage.eIndexBuffer);

            for (int i = 0; i < items.Count; ++i)
            {
                var objData = ObjectUniform.Create(items[i].Model, items[i].Tint);
                Stage($"o:{items[i].Id}#{i}", MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref objData, 1)),
                    ObjectUniform.Stride, EBufferUsage.eStructuredBuffer);
            }

            if (writes.Count > 0)
            {
                using var upload = Gfx.GPUGraph.Create();
                foreach (var w in writes)
                    upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(w.Entry.Buffer), w.Bytes, 0, true);
                var outcome = frame.Device.ExecuteGraphWithResult(upload);
                if (outcome.status != Gfx.GraphStatus.Success || outcome.error != Gfx.GraphError.None || outcome.submissions == 0)
                {
                    frame.Diagnostic = $"BasicLit3D upload failed: {outcome.status}/{outcome.error}";
                    return false;
                }
                foreach (var w in writes)
                {
                    if (w.New) buffers[w.Key] = w.Entry;
                    w.Entry.Bytes = w.Bytes;
                    w.Replaced?.Dispose();
                }
                pending.Clear();
            }
        }
        finally
        {
            foreach (var p in pending) p.Dispose();
        }

        var depth = Gfx.ImageHandle.FromName("basic3d_depth");
        graph.AllocImage(depth, new Gfx.GPUTextureDescriptor
        {
            format = ETextureFormat.E_D32_SFLOAT,
            textureType = ETextureType.e2D,
            width = frame.Width,
            height = frame.Height,
            layers = 1,
            mipLevels = 1,
            samples = EMultiSampleCount.e1,
        });

        var states = ScriptRenderGraph.CreatePipelineStates();
        states.depthStencilStates.depthTestEnable = true;
        states.depthStencilStates.depthWriteEnable = true;
        states.depthStencilStates.depthCompareOp = ECompareOp.eLess;

        var pass = RenderPass.New(frame.Color, depth, clear, AttachmentConfig.ClearDepthStencil())
            .SetPipelineState(states);

        var layout = new VertexInputsDescriptor
        {
            stride = VertexStride,
            attributes = new[]
            {
                new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32B32_SFloat, offset = 0 },
                new VertexAttribute { semanticName = "NORMAL", format = VertexInputFormat.eR32G32B32_SFloat, offset = 12 },
                new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32_SFloat, offset = 24 },
            },
        };

        Gfx.BufferHandle Buf(string key) => Gfx.BufferHandle.FromGPUBuffer(buffers[key].Buffer);
        var structs = new List<Gfx.ShaderStruct>(items.Count);
        try
        {
            var camBuf = Buf("camera");
            var vBuf = Buf("cube_v");
            var iBuf = Buf("cube_i");
            for (int i = 0; i < items.Count; ++i)
            {
                var param = frame.Device.CreateShaderStruct(structTypeName);
                structs.Add(param);
                param.SetBuffer("camera", camBuf, 0);
                param.SetBuffer("objectData", Buf($"o:{items[i].Id}#{i}"), 0);

                pass.Batch(DrawCallBatch.New()
                    .SetPipelineState(states)
                    .SetShaderInfo(new ShaderInfo { path = LitShaderPath })
                    .SetParam(ParamBlockName, param)
                    .VertexStream("vertices", layout)
                    .DrawCall(DrawCall.New()
                        .SetVertexBuffer("vertices", vBuf)
                        .SetIndexBuffer(EIndexBufferType.e32, iBuf)
                        .DrawIndexed((uint)UnitCubeIndices.Length)));
            }
            graph.Rast(pass);
        }
        finally
        {
            foreach (var s in structs) s.Dispose();
        }

        foreach (var k in buffers.Keys.Where(k => !used.Contains(k)).ToArray())
        {
            buffers[k].Dispose();
            buffers.Remove(k);
        }
        return true;
    }

    public void Dispose()
    {
        foreach (var b in buffers.Values) b.Dispose();
        buffers.Clear();
    }
}
