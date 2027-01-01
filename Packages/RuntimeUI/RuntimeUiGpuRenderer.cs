using System;
using System.Collections.Generic;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.RuntimeUI;

/// <summary>
/// 图形后端无关的 RuntimeUI GPUGraph 叠层渲染器（UI-PERF 合批与单图上传版）：
/// 1. 将白图、增量几何 VB/IB、纹理与统一 UiDrawData 缓冲全部经 ReadOnlySpan&lt;byte&gt; 合并录制到当帧 frame.Graph（零额外同步 ExecuteGraphWithResult）；
/// 2. 使用单一按需 2 倍扩容的 StructuredBuffer&lt;UiDrawData&gt; + 4B 逐实例顶点流 (TEXCOORD1 + firstInstance) 索引，稳态零逐 DrawCall GPUBuffer / byte[96] 分配；
/// 3. 按 textureId 缓存复用 ShaderStruct（稳态每帧 CreateShaderStruct == 0），连续同纹理 DrawCall 合并至同一个 DrawCallBatch（逐 DrawCall 保留显式 Scissor 防 Vulkan sticky scissor）；
/// 4. 将着色器参数块反射缓存绑定到渲染器实例生命周期与 shaderPath（避免逐帧 FindShaderRootStructData 与 LINQ）。
/// </summary>
public sealed class RuntimeUiGpuRenderer : IDisposable
{
    public const string DefaultShaderPath = "Shaders/RuntimeUi";
    public const string ParamBlockName = "uiParams";
    private const uint InitialUniformCapacity = 64;

    [StructLayout(LayoutKind.Explicit, Size = 96)]
    private struct UiDrawUniform
    {
        public const uint Stride = 96;
        [FieldOffset(0)] public Vector4 ScreenInvAndTranslate; // (invW, invH, translateX, translateY)
        [FieldOffset(16)] public Vector4 Flags;                // (hasTransform, 0, 0, 0)
        [FieldOffset(32)] public Vector4 Col0;
        [FieldOffset(48)] public Vector4 Col1;
        [FieldOffset(64)] public Vector4 Col2;
        [FieldOffset(80)] public Vector4 Col3;
    }

    private sealed class CachedGeometry : IDisposable
    {
        public Gfx.GPUBuffer VertexBuffer;
        public Gfx.GPUBuffer IndexBuffer;
        public uint IndexCount;
        public void Dispose()
        {
            VertexBuffer?.Dispose();
            IndexBuffer?.Dispose();
        }
    }

    private readonly string shaderPath;
    private readonly ShaderInfo shaderInfo;
    private readonly Dictionary<uint, CachedGeometry> geometries = new();
    private readonly Dictionary<uint, Gfx.GPUTexture> textures = new();
    private readonly Dictionary<uint, Gfx.ShaderStruct> cachedTextureStructs = new();
    private Gfx.GPUTexture whiteTexture;
    private Gfx.GPUBuffer unifiedUniformBuffer;
    private Gfx.GPUBuffer drawIndexBuffer;
    private uint uniformCapacity;
    private UiDrawUniform[] uniformScratch = Array.Empty<UiDrawUniform>();
    private UiDrawUniform[] lastUploadedUniforms = Array.Empty<UiDrawUniform>();
    private uint lastUploadedDrawCount;
    private bool uniformBufferDirty = true;

    private string cachedStructTypeName;
    private RuntimeUiContext boundContext;
    private bool disposed;

    private static readonly byte[] WhitePixelRgba = { 255, 255, 255, 255 };

    private static readonly VertexInputsDescriptor UiVertexLayout = new()
    {
        stride = 32,
        perInstance = false,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat, offset = 0 },
            new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32A32_SFloat, offset = 8 },
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 24, sematicIndex = 0 },
        },
    };

    private static readonly VertexInputsDescriptor DrawIndexLayout = new()
    {
        stride = sizeof(uint),
        perInstance = true,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32_UInt, offset = 0, sematicIndex = 1 },
        },
    };

    private static readonly Gfx.TextureSamplerDescriptor UiSampler = new()
    {
        magFilterMode = Gfx.ETextureSamplerFilterMode.eLinear,
        minFilterMode = Gfx.ETextureSamplerFilterMode.eLinear,
        mipmapFilterMode = Gfx.ETextureSamplerFilterMode.eLinear,
        addressModeU = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        addressModeV = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        addressModeW = Gfx.ETextureSamplerAddressMode.eClampToEdge,
        boarderColor = Gfx.ETextureSamplerBorderColor.eTransparentBlack,
        integerFormat = false,
    };

    public RuntimeUiGpuRenderer(string shaderPath = DefaultShaderPath)
    {
        this.shaderPath = string.IsNullOrWhiteSpace(shaderPath) ? DefaultShaderPath : shaderPath;
        this.shaderInfo = new ShaderInfo { path = this.shaderPath };
    }

    public int CachedGeometryCount => geometries.Count;
    public int CachedTextureCount => textures.Count;
    public int CachedShaderStructCount => cachedTextureStructs.Count;

    /// <summary>最近一帧实际提交的 UI DrawCall 数。</summary>
    public int LastDrawCallCount { get; private set; }
    /// <summary>最近一帧按连续同纹理合并后的 DrawCallBatch 数。</summary>
    public int LastBatchCount { get; private set; }
    /// <summary>最近一帧在 frame.Graph 之外额外同步提交的上传图数量（同帧合图上传路径下为 0）。</summary>
    public int LastExtraUploadSubmissions { get; private set; }
    /// <summary>最近一帧实际调用 Device.CreateShaderStruct 的次数（稳态动态帧下为 0）。</summary>
    public int LastShaderStructAllocations { get; private set; }

    public unsafe bool RenderOverlay(ViewportFrame frame, RuntimeUiContext context)
    {
        ArgumentNullException.ThrowIfNull(frame);
        return RenderToTarget(frame, context, frame.Color, frame.Width, frame.Height, clearTransparent: false);
    }

    public unsafe bool RenderToTarget(
        ViewportFrame frame,
        RuntimeUiContext context,
        Gfx.ImageHandle targetColor,
        uint targetWidth,
        uint targetHeight,
        bool clearTransparent = true)
    {
        ArgumentNullException.ThrowIfNull(frame);
        ArgumentNullException.ThrowIfNull(context);
        ArgumentNullException.ThrowIfNull(targetColor);
        if (disposed || context.IsDisposed || targetWidth == 0 || targetHeight == 0)
            return true;

        // If bound to a fresh RuntimeUiContext (e.g. Play -> Stop -> Play), evict prior session's GPU cache cleanly.
        if (!ReferenceEquals(boundContext, context))
        {
            ResetSessionCache();
            boundContext = context;
        }

        string structTypeName = ResolveStructTypeName(frame);
        if (string.IsNullOrEmpty(structTypeName))
            return false;

        int extraUploadSubmissions = 0;
        int shaderStructAllocations = 0;
        int drawCallCount = 0;
        int batchCount = 0;
        bool ok = true;

        bool rendered = context.TryRenderNative(nativeFrame =>
        {
            var graph = frame.Graph;

            // 1. Release retired native geometries & textures (and matching cached ShaderStructs).
            for (uint i = 0; i < nativeFrame.GeomReleaseCount; ++i)
            {
                uint gid = nativeFrame.GeomReleases[i];
                if (geometries.Remove(gid, out var oldG)) oldG.Dispose();
            }
            for (uint i = 0; i < nativeFrame.TexReleaseCount; ++i)
            {
                uint tid = nativeFrame.TexReleases[i];
                if (cachedTextureStructs.Remove(tid, out var oldParam)) oldParam.Dispose();
                if (textures.Remove(tid, out var oldT)) oldT.Dispose();
            }

            // 2. Stage all uploads directly into the current frame.Graph (zero extra synchronous ExecuteGraphWithResult).
            if (whiteTexture == null)
            {
                var wt = frame.Device.CreateGPUTexture(new Gfx.GPUTextureDescriptor
                {
                    format = ETextureFormat.E_R8G8B8A8_UNORM,
                    textureType = ETextureType.e2D,
                    width = 1,
                    height = 1,
                    layers = 1,
                    mipLevels = 1,
                    samples = EMultiSampleCount.e1,
                }, ETextureAccessType.eTransferDst | ETextureAccessType.eSampled);
                var whiteHandle = Gfx.ImageHandle.FromGPUTexture(wt);
                graph.ScheduleData(whiteHandle, WhitePixelRgba.AsSpan(), 0);
                graph.Finalize(whiteHandle, ETextureAccessType.eSampled);
                whiteTexture = wt;
            }

            for (uint i = 0; i < nativeFrame.GeomUploadCount; ++i)
            {
                var g = nativeFrame.GeomUploads[i];
                if (g.VertexCount == 0 || g.IndexCount == 0 || g.Vertices == null || g.Indices == null)
                    continue;

                int vBytesLen = checked((int)(g.VertexCount * 32u));
                int iBytesLen = checked((int)(g.IndexCount * sizeof(uint)));
                var vb = frame.Device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, g.VertexCount, 32u);
                Gfx.GPUBuffer ib = null;
                try
                {
                    ib = frame.Device.CreateGPUBuffer(EBufferUsage.eIndexBuffer | EBufferUsage.eDataDst, g.IndexCount, sizeof(uint));
                }
                catch
                {
                    vb.Dispose();
                    throw;
                }
                graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(vb), new ReadOnlySpan<byte>(g.Vertices, vBytesLen), 0);
                graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(ib), new ReadOnlySpan<byte>(g.Indices, iBytesLen), 0);

                if (geometries.TryGetValue(g.GeometryId, out var prevG)) prevG.Dispose();
                geometries[g.GeometryId] = new CachedGeometry { VertexBuffer = vb, IndexBuffer = ib, IndexCount = g.IndexCount };
            }

            for (uint i = 0; i < nativeFrame.TexUploadCount; ++i)
            {
                var t = nativeFrame.TexUploads[i];
                if (t.Width == 0 || t.Height == 0 || t.Rgba8Premul == null) continue;
                int byteLen = checked((int)(t.Width * t.Height * 4u));
                var tex = frame.Device.CreateGPUTexture(new Gfx.GPUTextureDescriptor
                {
                    format = ETextureFormat.E_R8G8B8A8_UNORM,
                    textureType = ETextureType.e2D,
                    width = t.Width,
                    height = t.Height,
                    layers = 1,
                    mipLevels = 1,
                    samples = EMultiSampleCount.e1,
                }, ETextureAccessType.eTransferDst | ETextureAccessType.eSampled);
                var imgHandle = Gfx.ImageHandle.FromGPUTexture(tex);
                graph.ScheduleData(imgHandle, new ReadOnlySpan<byte>(t.Rgba8Premul, byteLen), 0);
                graph.Finalize(imgHandle, ETextureAccessType.eSampled);

                if (cachedTextureStructs.Remove(t.TextureId, out var prevParam)) prevParam.Dispose();
                if (textures.TryGetValue(t.TextureId, out var prevT)) prevT.Dispose();
                textures[t.TextureId] = tex;
            }

            uint drawCount = nativeFrame.DrawCmdCount;
            if (drawCount == 0)
            {
                if (clearTransparent)
                {
                    var clearPass = RenderPass.New(
                        targetColor,
                        AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.0f, 0.0f, 0.0f, 0.0f)));
                    graph.Rast(clearPass);
                }
                return;
            }

            // 3. Ensure unified StructuredBuffer<UiDrawData> and static sequential per-instance draw index buffer capacity.
            if (unifiedUniformBuffer == null || drawCount > uniformCapacity)
            {
                const uint MaxUniformCapacity = 1u << 20;
                if (drawCount > MaxUniformCapacity)
                    throw new InvalidOperationException($"RuntimeUI drawCount ({drawCount}) exceeds maximum supported capacity ({MaxUniformCapacity}).");
                uint nextCap = Math.Max(InitialUniformCapacity, uniformCapacity == 0 ? InitialUniformCapacity : uniformCapacity);
                while (nextCap < drawCount && nextCap < MaxUniformCapacity) nextCap *= 2u;
                if (nextCap < drawCount) nextCap = drawCount;

                InvalidateTextureStructs();
                unifiedUniformBuffer?.Dispose();
                unifiedUniformBuffer = null;
                drawIndexBuffer?.Dispose();
                drawIndexBuffer = null;
                uniformCapacity = 0;

                var nextUniformBuf = frame.Device.CreateGPUBuffer(
                    EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, nextCap, UiDrawUniform.Stride);
                Gfx.GPUBuffer nextIndexBuf = null;
                try
                {
                    nextIndexBuf = frame.Device.CreateGPUBuffer(
                        EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, nextCap, sizeof(uint));
                }
                catch
                {
                    nextUniformBuf.Dispose();
                    throw;
                }
                unifiedUniformBuffer = nextUniformBuf;
                drawIndexBuffer = nextIndexBuf;

                uint[] seqIndices = new uint[nextCap];
                for (uint idx = 0; idx < nextCap; ++idx) seqIndices[idx] = idx;
                graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(drawIndexBuffer), MemoryMarshal.AsBytes(seqIndices.AsSpan()), 0);

                uniformCapacity = nextCap;
                uniformScratch = new UiDrawUniform[nextCap];
                lastUploadedUniforms = new UiDrawUniform[nextCap];
                lastUploadedDrawCount = 0;
                uniformBufferDirty = true;
            }

            float invW = 1.0f / targetWidth;
            float invH = 1.0f / targetHeight;
            for (uint i = 0; i < drawCount; ++i)
            {
                var cmd = nativeFrame.DrawCmds[i];
                ref UiDrawUniform u = ref uniformScratch[i];
                u.ScreenInvAndTranslate = new Vector4(invW, invH, cmd.TranslateX, cmd.TranslateY);
                u.Flags = new Vector4(cmd.HasTransform != 0 ? 1.0f : 0.0f, 0f, 0f, 0f);
                if (cmd.HasTransform != 0)
                {
                    u.Col0 = new Vector4(cmd.Transform[0], cmd.Transform[1], cmd.Transform[2], cmd.Transform[3]);
                    u.Col1 = new Vector4(cmd.Transform[4], cmd.Transform[5], cmd.Transform[6], cmd.Transform[7]);
                    u.Col2 = new Vector4(cmd.Transform[8], cmd.Transform[9], cmd.Transform[10], cmd.Transform[11]);
                    u.Col3 = new Vector4(cmd.Transform[12], cmd.Transform[13], cmd.Transform[14], cmd.Transform[15]);
                }
                else
                {
                    u.Col0 = new Vector4(1, 0, 0, 0);
                    u.Col1 = new Vector4(0, 1, 0, 0);
                    u.Col2 = new Vector4(0, 0, 1, 0);
                    u.Col3 = new Vector4(0, 0, 0, 1);
                }
            }

            _ = checked((int)(drawCount * UiDrawUniform.Stride));
            ReadOnlySpan<byte> curBytes = MemoryMarshal.AsBytes(uniformScratch.AsSpan(0, (int)drawCount));
            bool changed = uniformBufferDirty || drawCount != lastUploadedDrawCount ||
                !curBytes.SequenceEqual(MemoryMarshal.AsBytes(lastUploadedUniforms.AsSpan(0, (int)drawCount)));
            if (changed)
            {
                graph.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(unifiedUniformBuffer), curBytes, 0);
                uniformScratch.AsSpan(0, (int)drawCount).CopyTo(lastUploadedUniforms.AsSpan(0, (int)drawCount));
                lastUploadedDrawCount = drawCount;
                uniformBufferDirty = false;
            }

            // 4. Record premultiplied-alpha UI RenderPass with contiguous texture-keyed DrawCallBatch merging.
            var uiStates = ScriptRenderGraph.CreatePipelineStates();
            uiStates.depthStencilStates.depthTestEnable = false;
            uiStates.depthStencilStates.depthWriteEnable = false;
            uiStates.rasterizationStates.cullMode = ECullMode.eNone;
            var blend = uiStates.colorAttachments.attachmentBlendStates[0];
            blend.blendEnable = true;
            blend.channelMask = EColorChannelMask.eRGBA;
            blend.sourceColorBlendFactor = EBlendFactor.eOne;
            blend.destColorBlendFactor = EBlendFactor.eOneMinusSrcAlpha;
            blend.sourceAlphaBlendFactor = EBlendFactor.eOne;
            blend.destAlphaBlendFactor = EBlendFactor.eOneMinusSrcAlpha;
            blend.colorBlendOp = EBlendOp.eAdd;
            blend.alphaBlendOp = EBlendOp.eAdd;

            var colorConfig = clearTransparent
                ? AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.0f, 0.0f, 0.0f, 0.0f))
                : AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore);
            var pass = RenderPass.New(targetColor, colorConfig)
                .SetPipelineState(uiStates);

            int vpW = (int)targetWidth;
            int vpH = (int)targetHeight;
            var drawIndexHandle = Gfx.BufferHandle.FromGPUBuffer(drawIndexBuffer);
            var uniformHandle = Gfx.BufferHandle.FromGPUBuffer(unifiedUniformBuffer);

            DrawCallBatch activeBatch = null;
            uint activeTexKey = uint.MaxValue;

            for (uint i = 0; i < drawCount; ++i)
            {
                var cmd = nativeFrame.DrawCmds[i];
                if (!geometries.TryGetValue(cmd.GeometryId, out var geom) || geom.IndexCount == 0)
                    continue;

                // ALWAYS set explicit scissor on EVERY DrawCall to prevent Vulkan sticky scissor state.
                // Clamp start/end endpoints before differencing so negative ScissorX/ScissorY clips accurately and culls off-screen rects.
                int sx = 0, sy = 0, sw = vpW, sh = vpH;
                if (cmd.ScissorEnabled != 0)
                {
                    long x0 = Math.Clamp((long)cmd.ScissorX, 0L, vpW);
                    long x1 = Math.Clamp((long)cmd.ScissorX + cmd.ScissorW, 0L, vpW);
                    long y0 = Math.Clamp((long)cmd.ScissorY, 0L, vpH);
                    long y1 = Math.Clamp((long)cmd.ScissorY + cmd.ScissorH, 0L, vpH);
                    sx = (int)x0;
                    sy = (int)y0;
                    sw = (int)(x1 - x0);
                    sh = (int)(y1 - y0);
                }
                if (sw <= 0 || sh <= 0) continue;

                uint texKey = (cmd.TextureId != 0 && textures.ContainsKey(cmd.TextureId)) ? cmd.TextureId : 0u;
                if (activeBatch == null || texKey != activeTexKey)
                {
                    if (activeBatch != null)
                        pass.Batch(activeBatch);

                    if (!cachedTextureStructs.TryGetValue(texKey, out var param))
                    {
                        var tex = texKey != 0u ? textures[texKey] : whiteTexture;
                        param = frame.Device.CreateShaderStruct(structTypeName);
                        param.SetBuffer("drawData", uniformHandle, 0);
                        param.SetImage("uiTex", tex, 0u);
                        param.SetSampler("uiSamp", UiSampler, 0u);
                        cachedTextureStructs[texKey] = param;
                        ++shaderStructAllocations;
                    }

                    activeBatch = DrawCallBatch.New()
                        .SetPipelineState(uiStates)
                        .SetShaderInfo(shaderInfo)
                        .SetParam(ParamBlockName, param)
                        .VertexStream("vertices", UiVertexLayout)
                        .VertexStream("drawIndices", DrawIndexLayout);
                    activeTexKey = texKey;
                    ++batchCount;
                }

                var call = DrawCall.New()
                    .SetVertexBuffer("vertices", Gfx.BufferHandle.FromGPUBuffer(geom.VertexBuffer))
                    .SetVertexBuffer("drawIndices", drawIndexHandle)
                    .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(geom.IndexBuffer))
                    .ViewPort(0, 0, vpW, vpH)
                    .Scissor(sx, sy, sw, sh)
                    .DrawIndexed(geom.IndexCount, 1u, 0u, 0, i);

                activeBatch.DrawCall(call);
                ++drawCallCount;
            }

            if (activeBatch != null)
                pass.Batch(activeBatch);

            graph.Rast(pass);
        });

        LastDrawCallCount = drawCallCount;
        LastBatchCount = batchCount;
        LastExtraUploadSubmissions = extraUploadSubmissions;
        LastShaderStructAllocations = shaderStructAllocations;
        return rendered && ok;
    }

    private string ResolveStructTypeName(ViewportFrame frame)
    {
        if (!string.IsNullOrEmpty(cachedStructTypeName))
            return cachedStructTypeName;

        var root = frame.Device.FindShaderRootStructData(shaderPath);
        if (root == null)
        {
            frame.Diagnostic = $"RuntimeUI shader '{shaderPath}' is not mounted.";
            return null;
        }
        var subs = root.m_SubStructReferences;
        if (subs != null)
        {
            for (int i = 0; i < subs.Length; ++i)
            {
                if (string.Equals(subs[i].m_Name, ParamBlockName, StringComparison.Ordinal) &&
                    !string.IsNullOrEmpty(subs[i].m_StructTypeName))
                {
                    cachedStructTypeName = subs[i].m_StructTypeName;
                    return cachedStructTypeName;
                }
            }
        }
        frame.Diagnostic = $"RuntimeUI shader '{shaderPath}' missing parameter block '{ParamBlockName}'.";
        return null;
    }

    private void InvalidateTextureStructs()
    {
        foreach (var s in cachedTextureStructs.Values) s.Dispose();
        cachedTextureStructs.Clear();
    }

    public void ResetSessionCache()
    {
        InvalidateTextureStructs();
        foreach (var g in geometries.Values) g.Dispose();
        geometries.Clear();
        foreach (var t in textures.Values) t.Dispose();
        textures.Clear();
        unifiedUniformBuffer?.Dispose();
        unifiedUniformBuffer = null;
        drawIndexBuffer?.Dispose();
        drawIndexBuffer = null;
        uniformCapacity = 0;
        uniformScratch = Array.Empty<UiDrawUniform>();
        lastUploadedUniforms = Array.Empty<UiDrawUniform>();
        lastUploadedDrawCount = 0;
        uniformBufferDirty = true;
        cachedStructTypeName = null;
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        boundContext = null;
        ResetSessionCache();
        whiteTexture?.Dispose();
        whiteTexture = null;
    }
}
