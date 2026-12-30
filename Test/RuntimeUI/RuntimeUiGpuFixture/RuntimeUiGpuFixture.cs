using System;
using System.Linq;
using System.Numerics;
using System.Runtime.InteropServices;
using Cascaded.RuntimeUI;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.Tests.RuntimeUiGpuFixture;

public sealed class RuntimeUiGpuFixtureScript : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.RegisterGraph(ViewportPurpose.Game, () => new FixturePipeline());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }

    private sealed class FixturePipeline : IViewportPipeline
    {
        [StructLayout(LayoutKind.Explicit, Size = 96)]
        private struct CompositeUniform
        {
            public const uint Stride = 96;
            [FieldOffset(0)] public Vector4 ScreenInvAndTranslate;
            [FieldOffset(16)] public Vector4 Flags;
            [FieldOffset(32)] public Vector4 Col0;
            [FieldOffset(48)] public Vector4 Col1;
            [FieldOffset(64)] public Vector4 Col2;
            [FieldOffset(80)] public Vector4 Col3;
        }

        private static readonly VertexInputsDescriptor QuadLayout = new()
        {
            stride = 32,
            attributes = new[]
            {
                new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat, offset = 0 },
                new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32A32_SFloat, offset = 8 },
                new VertexAttribute { semanticName = "TEXCOORD", format = VertexInputFormat.eR32G32_SFloat, offset = 24 },
            },
        };

        private static readonly Gfx.TextureSamplerDescriptor LinearSampler = new()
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

        private RuntimeUiContext ui;
        private RuntimeUiDataModel model;
        private uint docId;
        private readonly RuntimeUiGpuRenderer renderer = new();
        private Gfx.GPUTexture offscreenTex;
        private Gfx.GPUBuffer quadVb;
        private Gfx.GPUBuffer quadIb;
        private Gfx.GPUBuffer quadUniform;
        private uint offscreenW;
        private uint offscreenH;
        private int renderCount;

        private void EnsureUi(uint w, uint h)
        {
            if (ui != null)
            {
                ui.SetViewport((int)w, (int)h, 1.0f);
                return;
            }
            ui = new RuntimeUiContext("gpu_fixture", string.Empty, (int)w, (int)h, 1.0f);
            ui.TryLoadDefaultSystemFonts();
            model = ui.CreateDataModel("fx")
                .BindBool("clicked", false)
                .BindAction("toggle", _ => model.SetBool("clicked", !model.GetBool("clicked")))
                .Seal();

            string rml = """
                <rml>
                <head>
                <style>
                  body, div, button { display: block; }
                  body { margin: 0; padding: 0; width: 100%; height: 100%; pointer-events: none; font-family: sans-serif; font-size: 16px; color: #ffffff; }
                  #tl-red { position: absolute; left: 10px; top: 10px; width: 60px; height: 60px; background-color: #ff0000; }
                  #br-blue { position: absolute; left: 250px; top: 170px; width: 60px; height: 60px; background-color: #0000ff; }
                  #alpha-white { position: absolute; left: 100px; top: 10px; width: 60px; height: 60px; background-color: rgba(255, 255, 255, 128); }
                  #clip-box { position: absolute; left: 10px; top: 100px; width: 60px; height: 60px; overflow: hidden; }
                  #clip-inner { width: 120px; height: 120px; background-color: #ffff00; }
                  #after-clip-magenta { position: absolute; left: 200px; top: 100px; width: 40px; height: 40px; background-color: #ff00ff; }
                  #toggle-btn { position: absolute; left: 125px; top: 100px; width: 40px; height: 40px; background-color: #00ffff; pointer-events: auto; }
                  #toggle-btn.on { background-color: #ff8800; }
                  #cjk-label { position: absolute; left: 10px; top: 185px; width: 140px; height: 32px; color: #ffffff; font-size: 18px; }
                </style>
                </head>
                <body data-model="fx">
                  <div id="tl-red"></div>
                  <div id="br-blue"></div>
                  <div id="alpha-white"></div>
                  <div id="clip-box"><div id="clip-inner"></div></div>
                  <div id="after-clip-magenta"></div>
                  <button id="toggle-btn" data-class-on="clicked" data-event-click="toggle('btn')"></button>
                  <div id="cjk-label">中文UI</div>
                </body>
                </rml>
                """;
            docId = ui.LoadDocumentFromMemory(rml, showImmediately: true);
        }

        private bool EnsureOffscreenResources(ViewportFrame frame)
        {
            if (offscreenTex != null && offscreenW == frame.Width && offscreenH == frame.Height)
                return true;

            DisposeOffscreenResources();
            offscreenW = frame.Width;
            offscreenH = frame.Height;

            offscreenTex = frame.Device.CreateGPUTexture(new Gfx.GPUTextureDescriptor
            {
                format = ETextureFormat.E_R8G8B8A8_UNORM,
                textureType = ETextureType.e2D,
                width = offscreenW,
                height = offscreenH,
                layers = 1,
                mipLevels = 1,
                samples = EMultiSampleCount.e1,
            }, ETextureAccessType.eRT | ETextureAccessType.eSampled);

            float fw = offscreenW;
            float fh = offscreenH;
            float[] verts =
            {
                0f, 0f,  1f, 1f, 1f, 1f,  0f, 0f,
                fw, 0f,  1f, 1f, 1f, 1f,  1f, 0f,
                fw, fh,  1f, 1f, 1f, 1f,  1f, 1f,
                0f, fh,  1f, 1f, 1f, 1f,  0f, 1f,
            };
            uint[] indices = { 0u, 1u, 2u, 0u, 2u, 3u };
            var u = new CompositeUniform
            {
                ScreenInvAndTranslate = new Vector4(1.0f / fw, 1.0f / fh, 0f, 0f),
                Flags = Vector4.Zero,
                Col0 = new Vector4(1, 0, 0, 0),
                Col1 = new Vector4(0, 1, 0, 0),
                Col2 = new Vector4(0, 0, 1, 0),
                Col3 = new Vector4(0, 0, 0, 1),
            };

            quadVb = frame.Device.CreateGPUBuffer(EBufferUsage.eVertexBuffer | EBufferUsage.eDataDst, 4u, 32u);
            quadIb = frame.Device.CreateGPUBuffer(EBufferUsage.eIndexBuffer | EBufferUsage.eDataDst, 6u, sizeof(uint));
            quadUniform = frame.Device.CreateGPUBuffer(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst, 1u, CompositeUniform.Stride);

            using var upload = Gfx.GPUGraph.Create();
            upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(quadVb), MemoryMarshal.AsBytes(verts.AsSpan()).ToArray(), 0, true);
            upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(quadIb), MemoryMarshal.AsBytes(indices.AsSpan()).ToArray(), 0, true);
            upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(quadUniform), MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref u, 1)).ToArray(), 0, true);
            var outcome = frame.Device.ExecuteGraphWithResult(upload);
            if (outcome.status != Gfx.GraphStatus.Success || outcome.error != Gfx.GraphError.None)
            {
                frame.Diagnostic = $"RuntimeUiGpuFixture offscreen quad upload failed: {outcome.status}/{outcome.error}";
                return false;
            }
            return true;
        }

        private bool CompositeOffscreenOntoColor(ViewportFrame frame)
        {
            var root = frame.Device.FindShaderRootStructData(RuntimeUiGpuRenderer.DefaultShaderPath);
            var blockRef = root?.m_SubStructReferences?.FirstOrDefault(r => r.m_Name == RuntimeUiGpuRenderer.ParamBlockName) ?? default;
            if (string.IsNullOrEmpty(blockRef.m_StructTypeName))
            {
                frame.Diagnostic = "RuntimeUiGpuFixture missing RuntimeUi shader parameter block for composite.";
                return false;
            }

            var states = ScriptRenderGraph.CreatePipelineStates();
            states.depthStencilStates.depthTestEnable = false;
            states.depthStencilStates.depthWriteEnable = false;
            states.rasterizationStates.cullMode = ECullMode.eNone;
            var blend = states.colorAttachments.attachmentBlendStates[0];
            blend.blendEnable = true;
            blend.channelMask = EColorChannelMask.eRGBA;
            blend.sourceColorBlendFactor = EBlendFactor.eOne;
            blend.destColorBlendFactor = EBlendFactor.eOneMinusSrcAlpha;
            blend.sourceAlphaBlendFactor = EBlendFactor.eOne;
            blend.destAlphaBlendFactor = EBlendFactor.eOneMinusSrcAlpha;
            blend.colorBlendOp = EBlendOp.eAdd;
            blend.alphaBlendOp = EBlendOp.eAdd;

            using var param = frame.Device.CreateShaderStruct(blockRef.m_StructTypeName);
            param.SetBuffer("drawData", Gfx.BufferHandle.FromGPUBuffer(quadUniform), 0);
            param.SetImage("uiTex", offscreenTex, 0u);
            param.SetSampler("uiSamp", LinearSampler, 0u);

            var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.0f, 0.65f, 0.0f, 1.0f));
            var call = DrawCall.New()
                .SetVertexBuffer("vertices", Gfx.BufferHandle.FromGPUBuffer(quadVb))
                .SetIndexBuffer(EIndexBufferType.e32, Gfx.BufferHandle.FromGPUBuffer(quadIb))
                .ViewPort(0, 0, (int)frame.Width, (int)frame.Height)
                .Scissor(0, 0, (int)frame.Width, (int)frame.Height)
                .DrawIndexed(6u);

            frame.Graph.Rast(RenderPass.New(frame.Color, clear)
                .SetPipelineState(states)
                .Batch(DrawCallBatch.New()
                    .SetPipelineState(states)
                    .SetShaderInfo(new ShaderInfo { path = RuntimeUiGpuRenderer.DefaultShaderPath })
                    .SetParam(RuntimeUiGpuRenderer.ParamBlockName, param)
                    .VertexStream("vertices", QuadLayout)
                    .DrawCall(call)));
            return true;
        }

        public bool Render(ViewportFrame frame)
        {
            EnsureUi(frame.Width, frame.Height);
            ++renderCount;

            if (renderCount == 2)
            {
                // Simulate real mouse click on #toggle-btn center (145, 120)
                ui.SendMouseMove(145, 120);
                ui.SendMouseButton(0, true);
                ui.SendMouseButton(0, false);
            }
            else if (renderCount == 4)
            {
                // Hide document so DrawCmdCount == 0 to verify RenderToTarget(clearTransparent: true) clears stale pixels
                ui.SetDocumentVisible(docId, false);
            }
            ui.Update(0.016);

            if (renderCount <= 2)
            {
                // Clear background to pure dark green (0, 166, 0, 255)
                var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.0f, 0.65f, 0.0f, 1.0f));
                frame.Graph.Rast(RenderPass.New(frame.Color, clear));
                return renderer.RenderOverlay(frame, ui);
            }

            // Frame 3 & Frame 4: exercise RenderToTarget offscreen rendering + empty-frame transparent clear
            if (renderCount == 3)
            {
                bool threwNullTarget = false;
                try { renderer.RenderToTarget(frame, ui, null, frame.Width, frame.Height, clearTransparent: true); }
                catch (ArgumentNullException) { threwNullTarget = true; }
                if (!threwNullTarget)
                {
                    frame.Diagnostic = "RenderToTarget failed to throw ArgumentNullException for null targetColor";
                    return false;
                }
            }

            if (!EnsureOffscreenResources(frame))
                return false;

            var offscreenHandle = Gfx.ImageHandle.FromGPUTexture(offscreenTex);
            if (!renderer.RenderToTarget(frame, ui, offscreenHandle, frame.Width, frame.Height, clearTransparent: true))
                return false;

            return CompositeOffscreenOntoColor(frame);
        }

        private void DisposeOffscreenResources()
        {
            quadUniform?.Dispose();
            quadUniform = null;
            quadIb?.Dispose();
            quadIb = null;
            quadVb?.Dispose();
            quadVb = null;
            offscreenTex?.Dispose();
            offscreenTex = null;
        }

        public void Dispose()
        {
            DisposeOffscreenResources();
            renderer.Dispose();
            ui?.Dispose();
            ui = null;
        }
    }
}
