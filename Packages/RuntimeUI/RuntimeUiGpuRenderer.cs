using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.RuntimeUI;

/// <summary>
/// 图形后端无关的 RuntimeUI GPUGraph 叠层渲染器：
/// 仅通过公开 ViewportFrame.Graph / Color / Device 契约上传增量几何与纹理，
/// 录制预乘 Alpha 混合与逐 DrawCall 显式 Scissor 的叠层 RenderPass（自动兼容 Vulkan 与 D3D12）。
/// </summary>
public sealed class RuntimeUiGpuRenderer : IDisposable
{
    public const string DefaultShaderPath = "Shaders/RuntimeUi";
    public const string ParamBlockName = "uiParams";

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

    private sealed class CachedUniformBuffer : IDisposable
    {
        public Gfx.GPUBuffer Buffer;
        public byte[] LastBytes;
        public void Dispose() => Buffer?.Dispose();
    }

    private readonly string shaderPath;
    private readonly Dictionary<uint, CachedGeometry> geometries = new();
    private readonly Dictionary<uint, Gfx.GPUTexture> textures = new();
    private readonly List<CachedUniformBuffer> uniformSlots = new();
    private Gfx.GPUTexture whiteTexture;
    private RuntimeUiContext boundContext;
    private bool disposed;

    private static readonly VertexInputsDescriptor UiVertexLayout = new()
    {
        stride = 32,
        attributes = new[]
        {
            new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat, offset = 0 },
            new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32A32_SFloat, offset = 8 },
            new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 24 },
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
    }

    public int CachedGeometryCount => geometries.Count;
    public int CachedTextureCount => textures.Count;

    /// <summary>
    /// 在 frame.Graph 末尾追加一层预乘 Alpha UI 叠层 Pass（保留既有 frame.Color 场景内容）。
    /// 返回是否成功录制（若无可见绘制命令也返回 true）。
    /// 注意：同一 RuntimeUiGpuRenderer 实例在单次 Render(ViewportFrame) 回调内仅支持录制一次 UI Pass。
    /// </summary>
    public unsafe bool RenderOverlay(ViewportFrame frame, RuntimeUiContext context)
    {
        ArgumentNullException.ThrowIfNull(frame);
        return RenderToTarget(frame, context, frame.Color, frame.Width, frame.Height, clearTransparent: false);
    }

    /// <summary>
    /// 将 UI 渲染至指定的颜色目标 <paramref name="targetColor"/>（支持项目离屏纹理后处理/投影合成）。
    /// 当 <paramref name="clearTransparent"/> 为 true 时，先将目标清为透明黑 (0,0,0,0)（即使本帧无绘制命令也会清屏，避免残留旧帧像素）。
    /// 注意：同一 RuntimeUiGpuRenderer 实例在单次 Render(ViewportFrame) 回调内仅支持录制一次 UI Pass。
    /// </summary>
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

        var root = frame.Device.FindShaderRootStructData(shaderPath);
        if (root == null)
        {
            frame.Diagnostic = $"RuntimeUI shader '{shaderPath}' is not mounted.";
            return false;
        }
        var blockRef = root.m_SubStructReferences?.FirstOrDefault(r => r.m_Name == ParamBlockName) ?? default;
        if (string.IsNullOrEmpty(blockRef.m_StructTypeName))
        {
            frame.Diagnostic = $"RuntimeUI shader '{shaderPath}' missing parameter block '{ParamBlockName}'.";
            return false;
        }
        string structTypeName = blockRef.m_StructTypeName;

        bool ok = true;
        bool rendered = context.TryRenderNative(nativeFrame =>
        {
            // 1. Release retired native geometries & textures first.
            for (uint i = 0; i < nativeFrame.GeomReleaseCount; ++i)
            {
                uint gid = nativeFrame.GeomReleases[i];
                if (geometries.Remove(gid, out var oldG)) oldG.Dispose();
            }
            for (uint i = 0; i < nativeFrame.TexReleaseCount; ++i)
            {
                uint tid = nativeFrame.TexReleases[i];
                if (textures.Remove(tid, out var oldT)) oldT.Dispose();
            }

            // 2. Stage all new/dirty geometry, texture, white-fallback, and per-draw uniform uploads in one graph.
            var newGeoms = new List<(uint Id, CachedGeometry Geom)>();
            var newTexs = new List<(uint Id, Gfx.GPUTexture Tex)>();
            Gfx.GPUTexture pendingWhite = null;
            bool hasUploads = false;

            using var upload = Gfx.GPUGraph.Create();
            try
            {
                if (whiteTexture == null)
                {
                    pendingWhite = frame.Device.CreateGPUTexture(new Gfx.GPUTextureDescriptor
                    {
                        format = ETextureFormat.E_R8G8B8A8_UNORM,
                        textureType = ETextureType.e2D,
                        width = 1,
                        height = 1,
                        layers = 1,
                        mipLevels = 1,
                        samples = EMultiSampleCount.e1,
                    }, ETextureAccessType.eTransferDst | ETextureAccessType.eSampled);
                    var whiteHandle = Gfx.ImageHandle.FromGPUTexture(pendingWhite);
                    upload.ScheduleData(whiteHandle, new byte[] { 255, 255, 255, 255 }, 0, true);
                    upload.Finalize(whiteHandle, ETextureAccessType.eSampled);
                    hasUploads = true;
                }

                for (uint i = 0; i < nativeFrame.GeomUploadCount; ++i)
                {
                    var g = nativeFrame.GeomUploads[i];
                    if (g.VertexCount == 0 || g.IndexCount == 0 || g.Vertices == null || g.Indices == null)
                        continue;

                    int vBytesLen = checked((int)(g.VertexCount * 32u));
                    int iBytesLen = checked((int)(g.IndexCount * sizeof(uint)));
                    byte[] vBytes = new byte[vBytesLen];
                    byte[] iBytes = new byte[iBytesLen];
                    new ReadOnlySpan<byte>(g.Vertices, vBytesLen).CopyTo(vBytes);
                    new ReadOnlySpan<byte>(g.Indices, iBytesLen).CopyTo(iBytes);

                    var vb = frame.Device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, g.VertexCount, 32u);
                    var ib = frame.Device.CreateGPUBuffer(EBufferUsage.eIndexBuffer | EBufferUsage.eDataDst, g.IndexCount, sizeof(uint));
                    upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(vb), vBytes, 0, true);
                    upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(ib), iBytes, 0, true);
                    newGeoms.Add((g.GeometryId, new CachedGeometry { VertexBuffer = vb, IndexBuffer = ib, IndexCount = g.IndexCount }));
                    hasUploads = true;
                }

                for (uint i = 0; i < nativeFrame.TexUploadCount; ++i)
                {
                    var t = nativeFrame.TexUploads[i];
                    if (t.Width == 0 || t.Height == 0 || t.Rgba8Premul == null) continue;
                    int byteLen = checked((int)(t.Width * t.Height * 4u));
                    byte[] pixels = new byte[byteLen];
                    new ReadOnlySpan<byte>(t.Rgba8Premul, byteLen).CopyTo(pixels);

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
                    upload.ScheduleData(imgHandle, pixels, 0, true);
                    upload.Finalize(imgHandle, ETextureAccessType.eSampled);
                    newTexs.Add((t.TextureId, tex));
                    hasUploads = true;
                }

                // Stage per-draw uniforms (reusing buffers across frames, only uploading changed slots).
                uint drawCount = nativeFrame.DrawCmdCount;
                float invW = 1.0f / targetWidth;
                float invH = 1.0f / targetHeight;
                var uniformWrites = new List<(CachedUniformBuffer Slot, byte[] Bytes)>();

                for (uint i = 0; i < drawCount; ++i)
                {
                    var cmd = nativeFrame.DrawCmds[i];
                    UiDrawUniform u = default;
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

                    byte[] bytes = MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref u, 1)).ToArray();
                    while (uniformSlots.Count <= (int)i)
                    {
                        var buf = frame.Device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1, UiDrawUniform.Stride);
                        uniformSlots.Add(new CachedUniformBuffer { Buffer = buf });
                    }
                    var slot = uniformSlots[(int)i];
                    if (slot.LastBytes == null || !bytes.AsSpan().SequenceEqual(slot.LastBytes))
                    {
                        upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(slot.Buffer), bytes, 0, true);
                        uniformWrites.Add((slot, bytes));
                        hasUploads = true;
                    }
                }

                if (hasUploads)
                {
                    var outcome = frame.Device.ExecuteGraphWithResult(upload);
                    if (outcome.status != Gfx.GraphStatus.Success || outcome.error != Gfx.GraphError.None || outcome.submissions == 0)
                    {
                        frame.Diagnostic = $"RuntimeUI upload failed: {outcome.status}/{outcome.error}";
                        ok = false;
                        return;
                    }
                    if (pendingWhite != null)
                    {
                        whiteTexture = pendingWhite;
                        pendingWhite = null;
                    }
                    foreach (var (id, geom) in newGeoms)
                    {
                        if (geometries.TryGetValue(id, out var prev)) prev.Dispose();
                        geometries[id] = geom;
                    }
                    newGeoms.Clear();
                    foreach (var (id, tex) in newTexs)
                    {
                        if (textures.TryGetValue(id, out var prev)) prev.Dispose();
                        textures[id] = tex;
                    }
                    newTexs.Clear();
                    foreach (var (slot, bytes) in uniformWrites)
                        slot.LastBytes = bytes;
                }
            }
            finally
            {
                pendingWhite?.Dispose();
                foreach (var (_, g) in newGeoms) g.Dispose();
                foreach (var (_, t) in newTexs) t.Dispose();
            }

            if (nativeFrame.DrawCmdCount == 0)
            {
                if (clearTransparent)
                {
                    var clearPass = RenderPass.New(
                        targetColor,
                        AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.0f, 0.0f, 0.0f, 0.0f)));
                    frame.Graph.Rast(clearPass);
                }
                return;
            }

            // 3. Record premultiplied-alpha UI RenderPass targeting targetColor.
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

            var structs = new List<Gfx.ShaderStruct>((int)nativeFrame.DrawCmdCount);
            int vpW = (int)targetWidth;
            int vpH = (int)targetHeight;
            try
            {
                for (uint i = 0; i < nativeFrame.DrawCmdCount; ++i)
                {
                    var cmd = nativeFrame.DrawCmds[i];
                    if (!geometries.TryGetValue(cmd.GeometryId, out var geom) || geom.IndexCount == 0)
                        continue;

                    var tex = (cmd.TextureId != 0 && textures.TryGetValue(cmd.TextureId, out var foundTex))
                        ? foundTex
                        : whiteTexture;

                    // ALWAYS set explicit scissor on EVERY DrawCall to prevent Vulkan sticky scissor state.
                    int sx = cmd.ScissorEnabled != 0 ? Math.Clamp(cmd.ScissorX, 0, vpW) : 0;
                    int sy = cmd.ScissorEnabled != 0 ? Math.Clamp(cmd.ScissorY, 0, vpH) : 0;
                    int sw = cmd.ScissorEnabled != 0 ? Math.Clamp(cmd.ScissorW, 0, vpW - sx) : vpW;
                    int sh = cmd.ScissorEnabled != 0 ? Math.Clamp(cmd.ScissorH, 0, vpH - sy) : vpH;
                    if (sw <= 0 || sh <= 0) continue;

                    var param = frame.Device.CreateShaderStruct(structTypeName);
                    structs.Add(param);
                    param.SetBuffer("drawData", Gfx.BufferHandle.FromGPUBuffer(uniformSlots[(int)i].Buffer), 0);
                    param.SetImage("uiTex", tex, 0u);
                    param.SetSampler("uiSamp", UiSampler, 0u);

                    var call = DrawCall.New()
                        .SetVertexBuffer("vertices", Gfx.BufferHandle.FromGPUBuffer(geom.VertexBuffer))
                        .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(geom.IndexBuffer))
                        .ViewPort(0, 0, vpW, vpH)
                        .Scissor(sx, sy, sw, sh)
                        .DrawIndexed(geom.IndexCount);

                    pass.Batch(DrawCallBatch.New()
                        .SetPipelineState(uiStates)
                        .SetShaderInfo(new ShaderInfo { path = shaderPath })
                        .SetParam(ParamBlockName, param)
                        .VertexStream("vertices", UiVertexLayout)
                        .DrawCall(call));
                }

                frame.Graph.Rast(pass);
            }
            finally
            {
                foreach (var s in structs) s.Dispose();
            }
        });

        return rendered && ok;
    }

    public void ResetSessionCache()
    {
        foreach (var g in geometries.Values) g.Dispose();
        geometries.Clear();
        foreach (var t in textures.Values) t.Dispose();
        textures.Clear();
        foreach (var u in uniformSlots) u.Dispose();
        uniformSlots.Clear();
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
