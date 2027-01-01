using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.Animation;

/// <summary>单次蒙皮网格渲染提交描述。</summary>
public readonly record struct SkinnedDrawSubmission(
    string MeshCacheKey,
    Mesh Mesh,
    Matrix4x4 LocalToWorld,
    Vector4 Tint,
    ReadOnlyMemory<Matrix4x4> CpuSkinMatrices);

/// <summary>
/// 双后端（Vulkan / D3D12）GPU 蒙皮渲染器（ANIM-02 D5）：
/// - 单一按需 2× 几何扩容的 StructuredBuffer&lt;float4x4&gt; skinMatrices；
/// - 将全部可见蒙皮角色的矩阵经单次 Matrix4x4.Transpose 顺序写入可复用 CPU 暂存缓冲，
///   再以单次 ReadOnlySpan&lt;byte&gt; 直接挂入当帧 frame.Graph（额外同步提交 = 0、稳态 ShaderStruct 分配 = 0）；
/// - 未绑定 Animator 或矩阵为空时自动填充单位矩阵切片（安全绑定态）；
/// - 扩容替换旧 GPUBuffer 时走帧延迟回收队列，确保 GPU 飞行中零悬空访问。
/// </summary>
public sealed class SkinnedMeshGpuRenderer : IDisposable
{
    public const string DefaultShaderPath = "Shaders/SkinnedLit";
    public const string ParamBlockName = "skinnedParams";
    private const uint InitialMatrixCapacity = 256;
    private const uint InitialInstanceCapacity = 64;
    private const int DeferredRetireFrames = 4;

    [StructLayout(LayoutKind.Explicit, Size = 64)]
    private struct CameraUniform
    {
        public const uint Stride = 64;
        [FieldOffset(0)] public Matrix4x4 ViewProj;
        public static CameraUniform Create(Matrix4x4 vp) => new() { ViewProj = Matrix4x4.Transpose(vp) };
    }

    [StructLayout(LayoutKind.Explicit, Size = 96)]
    private struct SkinnedInstanceUniform
    {
        public const uint Stride = 96;
        [FieldOffset(0)] public Matrix4x4 Model;
        [FieldOffset(64)] public Vector4 Tint;
        [FieldOffset(80)] public uint SkinMatrixOffset;
        [FieldOffset(84)] public uint JointCount;
        [FieldOffset(88)] public uint Pad0;
        [FieldOffset(92)] public uint Pad1;
    }

    private sealed class CachedMeshBuffers : IDisposable
    {
        public Gfx.GPUBuffer PositionBuffer;
        public Gfx.GPUBuffer AttributeBuffer;
        public Gfx.GPUBuffer SkinBuffer;
        public Gfx.GPUBuffer IndexBuffer;
        public uint IndexCount;
        public int VertexCount;
        public bool Uploaded;

        public void Dispose()
        {
            PositionBuffer?.Dispose();
            AttributeBuffer?.Dispose();
            SkinBuffer?.Dispose();
            IndexBuffer?.Dispose();
        }
    }

    private readonly string m_shaderPath;
    private readonly ShaderInfo m_shaderInfo;
    private readonly Dictionary<string, CachedMeshBuffers> m_meshBuffers = new(StringComparer.Ordinal);
    private readonly Queue<(int RetireAtFrame, Gfx.GPUBuffer Buffer)> m_retiredBuffers = new();

    private Gfx.GPUBuffer m_cameraBuffer;
    private Gfx.GPUBuffer m_instanceBuffer;
    private Gfx.GPUBuffer m_skinMatrixBuffer;
    private Gfx.GPUBuffer m_drawIndexBuffer;
    private Gfx.ShaderStruct m_sharedParamStruct;

    private uint m_skinMatrixCapacity;
    private uint m_instanceCapacity;
    private Matrix4x4[] m_stagingSkinMatrices = Array.Empty<Matrix4x4>();
    private SkinnedInstanceUniform[] m_stagingInstances = Array.Empty<SkinnedInstanceUniform>();
    private uint[] m_drawIndices = Array.Empty<uint>();
    private string m_cachedStructTypeName;
    private int m_frameCounter;
    private bool m_disposed;

    private static readonly VertexInputsDescriptor PositionStreamLayout = new()
    {
        stride = Mesh.PositionStreamStride,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32B32_SFloat, offset = 0 },
        },
    };

    private static readonly VertexInputsDescriptor AttributeStreamLayout = new()
    {
        stride = Mesh.AttributeStreamStride,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "NORMAL", format = VertexInputFormat.eR32G32B32_SFloat, offset = 0 },
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 12, sematicIndex = 0 },
            new VertexAttribute { semanticName = "TANGENT", format = VertexInputFormat.eR32G32B32A32_SFloat, offset = 20 },
        },
    };

    // 24B SkinStream: 4 x ushort joints packed as two existing eR32_UInt attributes + float4 weights (0 C++ RHI changes!).
    private static readonly VertexInputsDescriptor SkinStreamLayout = new()
    {
        stride = Mesh.SkinStreamStride,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "BLENDINDICES", format = VertexInputFormat.eR32_UInt, offset = 0, sematicIndex = 0 },
            new VertexAttribute { semanticName = "BLENDINDICES", format = VertexInputFormat.eR32_UInt, offset = 4, sematicIndex = 1 },
            new VertexAttribute { semanticName = "BLENDWEIGHT", format = VertexInputFormat.eR32G32B32A32_SFloat, offset = 8, sematicIndex = 0 },
        },
    };

    private static readonly VertexInputsDescriptor DrawIndexStreamLayout = new()
    {
        stride = sizeof(uint),
        perInstance = true,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32_UInt, offset = 0, sematicIndex = 1 },
        },
    };

    public SkinnedMeshGpuRenderer(string shaderPath = DefaultShaderPath)
    {
        m_shaderPath = string.IsNullOrWhiteSpace(shaderPath) ? DefaultShaderPath : shaderPath;
        m_shaderInfo = new ShaderInfo { path = m_shaderPath };
    }

    public int LastDrawCount { get; private set; }
    public int LastUploadedMatrixCount { get; private set; }
    public int LastExtraUploadSubmissions { get; private set; }
    public int LastShaderStructAllocations { get; private set; }
    public uint SkinMatrixBufferCapacity => m_skinMatrixCapacity;

    public bool RecordPass(
        Gfx.CRenderBackend device,
        Gfx.GPUGraph graph,
        Gfx.ImageHandle targetColor,
        uint width,
        uint height,
        Matrix4x4 viewProjection,
        Vector3 clearColor,
        IReadOnlyList<SkinnedDrawSubmission> submissions,
        bool clearTarget = true)
    {
        ArgumentNullException.ThrowIfNull(device);
        ArgumentNullException.ThrowIfNull(graph);
        ArgumentNullException.ThrowIfNull(targetColor);
        if (m_disposed || width == 0 || height == 0) return true;

        m_frameCounter++;
        DrainRetiredBuffers();

        LastExtraUploadSubmissions = 0;
        int structAllocs = 0;

        string structTypeName = ResolveStructTypeName(device);
        if (string.IsNullOrEmpty(structTypeName))
            return false;

        int drawCount = submissions?.Count ?? 0;
        LastDrawCount = drawCount;

        // 1. Pack all skin matrices & instance records into reusable staging arrays (0 steady-state allocs).
        int totalMatrices = 0;
        for (int i = 0; i < drawCount; ++i)
        {
            int jCount = submissions[i].CpuSkinMatrices.Length;
            totalMatrices += jCount > 0 ? jCount : 1; // Bind-pose identity fallback uses 1 matrix slot.
        }
        int requiredMatrices = Math.Max(1, totalMatrices);
        int requiredInstances = Math.Max(1, drawCount);

        bool skinBufferRebuilt = EnsureSkinMatrixBuffer(device, (uint)requiredMatrices);
        bool instanceBufferRebuilt = EnsureInstanceBuffers(device, (uint)requiredInstances);
        bool cameraBufferCreated = false;
        if (m_cameraBuffer == null)
        {
            m_cameraBuffer = device.CreateGPUBuffer(
                EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, CameraUniform.Stride);
            cameraBufferCreated = true;
        }

        uint matrixCursor = 0;
        if (drawCount == 0)
        {
            m_stagingSkinMatrices[0] = Matrix4x4.Identity;
            m_stagingInstances[0] = new SkinnedInstanceUniform
            {
                Model = Matrix4x4.Identity,
                Tint = Vector4.One,
                SkinMatrixOffset = 0,
                JointCount = 1,
            };
            matrixCursor = 1;
        }
        else
        {
            for (int i = 0; i < drawCount; ++i)
            {
                var sub = submissions[i];
                var span = sub.CpuSkinMatrices.Span;
                uint jCount = span.Length > 0 ? (uint)span.Length : 1u;
                if (span.Length > 0)
                {
                    SkeletonPoseEvaluator.PackForGpuUpload(span, m_stagingSkinMatrices.AsSpan((int)matrixCursor, span.Length));
                }
                else
                {
                    m_stagingSkinMatrices[matrixCursor] = Matrix4x4.Identity;
                }
                m_stagingInstances[i] = new SkinnedInstanceUniform
                {
                    Model = Matrix4x4.Transpose(sub.LocalToWorld),
                    Tint = sub.Tint,
                    SkinMatrixOffset = matrixCursor,
                    JointCount = jCount,
                };
                matrixCursor += jCount;
            }
        }
        LastUploadedMatrixCount = (int)matrixCursor;

        // 2. Single-graph merged uploads (zero extra synchronous GPU submissions!).
        var camData = CameraUniform.Create(viewProjection);
        graph.ScheduleData(
            Gfx.BufferHandle.FromGPUBuffer(m_cameraBuffer),
            MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref camData, 1)), 0);
        graph.ScheduleData(
            Gfx.BufferHandle.FromGPUBuffer(m_skinMatrixBuffer),
            MemoryMarshal.AsBytes(m_stagingSkinMatrices.AsSpan(0, (int)matrixCursor)), 0);
        graph.ScheduleData(
            Gfx.BufferHandle.FromGPUBuffer(m_instanceBuffer),
            MemoryMarshal.AsBytes(m_stagingInstances.AsSpan(0, requiredInstances)), 0);
        if (instanceBufferRebuilt)
        {
            graph.ScheduleData(
                Gfx.BufferHandle.FromGPUBuffer(m_drawIndexBuffer),
                MemoryMarshal.AsBytes(m_drawIndices.AsSpan(0, (int)m_instanceCapacity)), 0);
        }

        // 3. Shared cached ShaderStruct (0 steady-state allocations!).
        if (m_sharedParamStruct == null)
        {
            m_sharedParamStruct = device.CreateShaderStruct(structTypeName);
            structAllocs++;
            m_sharedParamStruct.SetBuffer("camera", Gfx.BufferHandle.FromGPUBuffer(m_cameraBuffer), 0);
            m_sharedParamStruct.SetBuffer("instances", Gfx.BufferHandle.FromGPUBuffer(m_instanceBuffer), 0);
            m_sharedParamStruct.SetBuffer("skinMatrices", Gfx.BufferHandle.FromGPUBuffer(m_skinMatrixBuffer), 0);
        }
        else
        {
            if (cameraBufferCreated)
                m_sharedParamStruct.SetBuffer("camera", Gfx.BufferHandle.FromGPUBuffer(m_cameraBuffer), 0);
            if (instanceBufferRebuilt)
                m_sharedParamStruct.SetBuffer("instances", Gfx.BufferHandle.FromGPUBuffer(m_instanceBuffer), 0);
            if (skinBufferRebuilt)
                m_sharedParamStruct.SetBuffer("skinMatrices", Gfx.BufferHandle.FromGPUBuffer(m_skinMatrixBuffer), 0);
        }
        LastShaderStructAllocations = structAllocs;

        // 4. Upload static mesh streams lazily onto the same frame.Graph.
        var drawMeshes = new CachedMeshBuffers[drawCount];
        for (int i = 0; i < drawCount; ++i)
        {
            var sub = submissions[i];
            if (sub.Mesh == null || sub.Mesh.VertexCount <= 0 || sub.Mesh.IndexCount <= 0)
                continue;
            drawMeshes[i] = EnsureMeshUploaded(device, graph, sub.MeshCacheKey, sub.Mesh);
        }

        // 5. Render pass.
        var depth = Gfx.ImageHandle.FromName("skinned_depth");
        graph.AllocImage(depth, new Gfx.GPUTextureDescriptor
        {
            format = ETextureFormat.E_D32_SFLOAT,
            textureType = ETextureType.e2D,
            width = width,
            height = height,
            layers = 1,
            mipLevels = 1,
            samples = EMultiSampleCount.e1,
        });

        var states = ScriptRenderGraph.CreatePipelineStates();
        states.depthStencilStates.depthTestEnable = true;
        states.depthStencilStates.depthWriteEnable = true;
        states.depthStencilStates.depthCompareOp = ECompareOp.eLess;
        states.rasterizationStates.cullMode = ECullMode.eNone;

        var colorAttach = clearTarget
            ? AttachmentConfig.Clear(GraphicsClearValue.ClearColor(clearColor.X, clearColor.Y, clearColor.Z, 1f))
            : AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore);
        var pass = RenderPass.New(targetColor, depth, colorAttach, AttachmentConfig.ClearDepthStencil())
            .SetPipelineState(states);

        var batch = DrawCallBatch.New()
            .SetPipelineState(states)
            .SetShaderInfo(m_shaderInfo)
            .SetParam(ParamBlockName, m_sharedParamStruct)
            .VertexStream("positions", PositionStreamLayout)
            .VertexStream("attributes", AttributeStreamLayout)
            .VertexStream("skin", SkinStreamLayout)
            .VertexStream("drawIdx", DrawIndexStreamLayout);

        var drawIdxHandle = Gfx.BufferHandle.FromGPUBuffer(m_drawIndexBuffer);
        int submittedCalls = 0;
        for (int i = 0; i < drawCount; ++i)
        {
            var gm = drawMeshes[i];
            if (gm == null) continue;
            var call = DrawCall.New()
                .SetVertexBuffer("positions", Gfx.BufferHandle.FromGPUBuffer(gm.PositionBuffer))
                .SetVertexBuffer("attributes", Gfx.BufferHandle.FromGPUBuffer(gm.AttributeBuffer))
                .SetVertexBuffer("skin", Gfx.BufferHandle.FromGPUBuffer(gm.SkinBuffer))
                .SetVertexBuffer("drawIdx", drawIdxHandle)
                .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(gm.IndexBuffer))
                .DrawIndexed(gm.IndexCount, 1, 0, 0, (uint)i);
            batch.DrawCall(call);
            submittedCalls++;
        }

        if (submittedCalls > 0)
            pass.Batch(batch);

        graph.Rast(pass);
        return true;
    }

    private string ResolveStructTypeName(Gfx.CRenderBackend device)
    {
        if (!string.IsNullOrEmpty(m_cachedStructTypeName))
            return m_cachedStructTypeName;
        var root = device.FindShaderRootStructData(m_shaderPath);
        var blockRef = root.m_SubStructReferences?.FirstOrDefault(r => r.m_Name == ParamBlockName) ?? default;
        if (string.IsNullOrEmpty(blockRef.m_StructTypeName))
            return null;
        m_cachedStructTypeName = blockRef.m_StructTypeName;
        return m_cachedStructTypeName;
    }

    private bool EnsureSkinMatrixBuffer(Gfx.CRenderBackend device, uint requiredCount)
    {
        if (m_skinMatrixBuffer != null && m_skinMatrixCapacity >= requiredCount)
            return false;

        uint nextCap = m_skinMatrixCapacity == 0
            ? Math.Max(InitialMatrixCapacity, requiredCount)
            : Math.Max(requiredCount, m_skinMatrixCapacity * 2);

        if (m_skinMatrixBuffer != null)
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, m_skinMatrixBuffer));

        m_skinMatrixBuffer = device.CreateGPUBuffer(
            EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, nextCap, 64);
        m_skinMatrixCapacity = nextCap;
        m_stagingSkinMatrices = new Matrix4x4[nextCap];
        return true;
    }

    private bool EnsureInstanceBuffers(Gfx.CRenderBackend device, uint requiredCount)
    {
        if (m_instanceBuffer != null && m_drawIndexBuffer != null && m_instanceCapacity >= requiredCount)
            return false;

        uint nextCap = m_instanceCapacity == 0
            ? Math.Max(InitialInstanceCapacity, requiredCount)
            : Math.Max(requiredCount, m_instanceCapacity * 2);

        if (m_instanceBuffer != null)
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, m_instanceBuffer));
        if (m_drawIndexBuffer != null)
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, m_drawIndexBuffer));

        m_instanceBuffer = device.CreateGPUBuffer(
            EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, nextCap, SkinnedInstanceUniform.Stride);
        m_drawIndexBuffer = device.CreateGPUBuffer(
            EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, nextCap, sizeof(uint));
        m_instanceCapacity = nextCap;
        m_stagingInstances = new SkinnedInstanceUniform[nextCap];
        m_drawIndices = new uint[nextCap];
        for (uint i = 0; i < nextCap; ++i) m_drawIndices[i] = i;
        return true;
    }

    private CachedMeshBuffers EnsureMeshUploaded(Gfx.CRenderBackend device, Gfx.GPUGraph graph, string key, Mesh mesh)
    {
        if (m_meshBuffers.TryGetValue(key, out var cached) &&
            cached.VertexCount == mesh.VertexCount &&
            cached.IndexCount == (uint)mesh.IndexCount &&
            cached.Uploaded)
        {
            return cached;
        }

        if (cached != null)
        {
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, cached.PositionBuffer));
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, cached.AttributeBuffer));
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, cached.SkinBuffer));
            m_retiredBuffers.Enqueue((m_frameCounter + DeferredRetireFrames, cached.IndexBuffer));
            m_meshBuffers.Remove(key);
        }

        int vCount = mesh.VertexCount;
        byte[] posBytes = mesh.HasPositionStream ? mesh.PositionStream : ExtractPositionsFromV1(mesh);
        byte[] attrBytes = mesh.HasAttributeStream ? mesh.AttributeStream : BuildDefaultAttributes(vCount);
        byte[] skinBytes = mesh.HasSkinning ? mesh.SkinStream : BuildIdentitySkinStream(vCount);
        byte[] idxBytes = mesh.IndexData;

        var entry = new CachedMeshBuffers
        {
            PositionBuffer = device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, (ulong)vCount, Mesh.PositionStreamStride),
            AttributeBuffer = device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, (ulong)vCount, Mesh.AttributeStreamStride),
            SkinBuffer = device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, (ulong)vCount, Mesh.SkinStreamStride),
            IndexBuffer = device.CreateGPUBuffer(EBufferUsage.eIndexBuffer | EBufferUsage.eDataDst, (ulong)mesh.IndexCount, sizeof(uint)),
            VertexCount = vCount,
            IndexCount = (uint)mesh.IndexCount,
            Uploaded = true,
        };

        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.PositionBuffer), posBytes.AsSpan(), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.AttributeBuffer), attrBytes.AsSpan(), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.SkinBuffer), skinBytes.AsSpan(), 0);
        graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(entry.IndexBuffer), idxBytes.AsSpan(), 0);

        m_meshBuffers[key] = entry;
        return entry;
    }

    private static byte[] ExtractPositionsFromV1(Mesh mesh)
    {
        byte[] dst = new byte[mesh.VertexCount * (int)Mesh.PositionStreamStride];
        for (int i = 0; i < mesh.VertexCount; ++i)
            Buffer.BlockCopy(mesh.VertexData, i * (int)Mesh.VertexStride, dst, i * (int)Mesh.PositionStreamStride, 12);
        return dst;
    }

    private static byte[] BuildDefaultAttributes(int vertexCount)
    {
        byte[] dst = new byte[vertexCount * (int)Mesh.AttributeStreamStride];
        Span<byte> s = dst;
        for (int i = 0; i < vertexCount; ++i)
        {
            int o = i * (int)Mesh.AttributeStreamStride;
            System.Buffers.Binary.BinaryPrimitives.WriteSingleLittleEndian(s.Slice(o + 4), 1f);  // normal = (0,1,0)
            System.Buffers.Binary.BinaryPrimitives.WriteSingleLittleEndian(s.Slice(o + 20), 1f); // tangent.x = 1
            System.Buffers.Binary.BinaryPrimitives.WriteSingleLittleEndian(s.Slice(o + 32), 1f); // tangent.w = 1
        }
        return dst;
    }

    private static byte[] BuildIdentitySkinStream(int vertexCount)
    {
        byte[] dst = new byte[vertexCount * (int)Mesh.SkinStreamStride];
        Span<byte> s = dst;
        for (int i = 0; i < vertexCount; ++i)
        {
            int o = i * (int)Mesh.SkinStreamStride;
            System.Buffers.Binary.BinaryPrimitives.WriteSingleLittleEndian(s.Slice(o + 8), 1f); // weight.x = 1.0 on joint 0
        }
        return dst;
    }

    private void DrainRetiredBuffers()
    {
        while (m_retiredBuffers.Count > 0 && m_retiredBuffers.Peek().RetireAtFrame <= m_frameCounter)
        {
            var (_, buf) = m_retiredBuffers.Dequeue();
            buf?.Dispose();
        }
    }

    private void ResetDeviceResources()
    {
        while (m_retiredBuffers.Count > 0) m_retiredBuffers.Dequeue().Buffer?.Dispose();
        foreach (var gm in m_meshBuffers.Values) gm.Dispose();
        m_meshBuffers.Clear();
        m_sharedParamStruct?.Dispose();
        m_sharedParamStruct = null;
        m_cameraBuffer?.Dispose();
        m_cameraBuffer = null;
        m_instanceBuffer?.Dispose();
        m_instanceBuffer = null;
        m_skinMatrixBuffer?.Dispose();
        m_skinMatrixBuffer = null;
        m_drawIndexBuffer?.Dispose();
        m_drawIndexBuffer = null;
        m_skinMatrixCapacity = 0;
        m_instanceCapacity = 0;
        m_cachedStructTypeName = null;
    }

    public void Dispose()
    {
        if (m_disposed) return;
        m_disposed = true;
        ResetDeviceResources();
    }
}
