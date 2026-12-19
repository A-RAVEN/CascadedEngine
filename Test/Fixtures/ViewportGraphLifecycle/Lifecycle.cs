using System;
using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Managed;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;
using Pass = Scripting.Generated.Graph.RenderPass;
using Config = Scripting.Generated.Graph.AttachmentConfig;
using Fields = Scripting.Generated.Bindings.GraphicsBackend;

// Only the public game API is referenced. The tester changes the requested
// action between callbacks and independently checks execution and pixels.
public sealed class Lifecycle : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines pipelines)
    {
        bool legacy = Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_LEGACY") == "1";
        pipelines.RegisterGraph(ViewportPurpose.Preview, () => new Probe(false));
        if (legacy) pipelines.Register(ViewportPurpose.Game, () => new Probe(true));
        else pipelines.RegisterGraph(ViewportPurpose.Game, () => new Probe(false));
        Duplicate(() => pipelines.Register(ViewportPurpose.Game, () => new Probe(true)));
        Duplicate(() => pipelines.RegisterGraph(ViewportPurpose.Game, () => new Probe(false)));
    }

    private static void Duplicate(Action register)
    {
        try { register(); }
        catch (InvalidOperationException) { return; }
        throw new Exception("A duplicate viewport registration succeeded");
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }

    private sealed class Probe(bool legacy) : IViewportPipeline
    {
        private static ImageHandle preview;
        private ViewportPurpose purpose;
        private ImageHandle previous;
        private GPUGraph expired;
        private CRenderBackend expiredDevice;
        private Pass cached;
        private GPUGraph owned;
        private GPUTexture texture;
        private int ownedUses;
        private ShaderStruct parameters;

        private static void Observed(string key)
        {
            Environment.SetEnvironmentVariable("CASCADED_VIEWPORT_OBSERVED", key);
            EngineLog.Write("viewport-observed " + key);
        }

        private static Pass Blue(ImageHandle target, EAttachmentStoreOp store = EAttachmentStoreOp.eStore) =>
            Pass.New(target, Config.Clear(GraphicsClearValue.ClearColor(0, 0, 1, 1), store));

        private static void Legacy(ViewportFrame frame, bool mixed)
        {
            var device = ScriptRenderBackend.Current;
            using var graph = device.CreateGraph() ?? throw new Exception(device.GetLastError());
            if (!mixed) frame.Clear(graph, new Vector4(0, 0, 1, 1));
            int status = device.SubmitGraph(graph);
            if ((status != 0) != mixed) throw new Exception($"Unexpected explicit submission status {status}");
            if (mixed && !device.GetLastError().Contains("Viewport host owns submission and presentation"))
                throw new Exception("Wrong rejection: " + device.GetLastError());
            Observed(mixed ? "mix-rejected" : "explicit");
        }

        // Establish that this is a complete, serializable field record on an
        // owned target before testing exactly the same record with a borrowed one.
        private static Fields.RenderPass OldPass(ImageHandle target)
        {
            return new Fields.RenderPass
            {
                m_Attachments = new[] { target },
                m_AttachmentConfigs = new[]
                {
                    new Fields.AttachmentConfig { loadOp = EAttachmentLoadOp.eClear,
                        storeOp = EAttachmentStoreOp.eStore, clearValue = new byte[16] }
                },
                m_PipelineStates = new PipelineDescData
                {
                    m_ShaderInfo = new ShaderInfo { path = string.Empty },
                    m_InputAssemblyStates = new InputAssemblyStates { topology = ETopology.eTriangleList },
                    m_Viewport = new RectSate(), m_Scissor = new RectSate(),
                    m_PipelineStates = ScriptRenderGraph.CreatePipelineStates()
                }
            };
        }

        private void Reuse(CRenderBackend device)
        {
            if (owned == null)
            {
                texture = device.CreateGPUTexture(new GPUTextureDescriptor
                {
                    width = 16, height = 16, format = ETextureFormat.E_R8G8B8A8_UNORM,
                    textureType = ETextureType.e2D, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1
                }, ETextureAccessType.eRT | ETextureAccessType.eSampled | ETextureAccessType.eTransferSrc);
                owned = GPUGraph.Create();
                owned.Rast(Blue(ImageHandle.FromGPUTexture(texture)));
            }
            device.ExecuteGraph(owned);
            device.WaitIdle();
            Observed("owned-" + ++ownedUses);
        }

        private static void Reject(string action, Action attempt, bool swallow = false, string reason = null)
        {
            try { attempt(); }
            catch (InvalidOperationException ex) when (reason == null || ex.Message == reason)
            {
                Observed(action + "-rejected");
                EngineLog.Write($"viewport-rejected {action}: {ex.Message}");
                if (action == "cross") EngineLog.Write("Other viewport rejected");
                if (swallow) return;
                throw;
            }
            throw new Exception($"Forbidden operation succeeded: {action}");
        }

        private void CheckExpiredUpload(CRenderBackend device)
        {
            const string reason = "Expired viewport graph or color";
            using var block = device.CreateShaderStruct("TestComputeBufferParams")
                ?? throw new Exception("Missing TestComputeBufferParams");
            int writes = 0;
            float[] data = { 3.5f };
            using var target = ShaderBuffer<float>.Create(device, block, "RWVertexBuffer", 1, (records, bytes) =>
            {
                ++writes;
                MemoryMarshal.AsBytes(records).CopyTo(bytes);
            });
            using var active = GPUGraph.Create();
            active.ScheduleData(target, data);
            if (writes != 1 || active.PendingUploadBytes() != 0 || active.GetPassIndices().Length != 1)
                throw new Exception("Live graph did not record a typed upload");

            // Only the graph alias changes. Never inspect the expired graph's native storage.
            Reject("expired-typed-upload", () => expired.ScheduleData(target, data), swallow: true, reason: reason);
            if (writes != 1) throw new Exception("Expired graph entered the shader writer");
            EngineLog.Write("viewport-typed-upload activeWrites=1 expiredWrites=0");
            Reject("expired-upload", () => expired.ScheduleData(BufferHandle.FromName("expired"),
                new byte[] { 1 }.AsSpan(), 0), reason: reason);
        }

        public bool Render(ViewportFrame frame)
        {
            purpose = frame.Purpose;
            if (legacy)
            {
                Legacy(frame, false);
                return true;
            }
            string action = Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_ACTION") ?? "draw";
            var graph = frame.Graph;
            var color = frame.Color;
            if (purpose == ViewportPurpose.Preview)
            {
                preview = color;
                if (Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_RELOAD") == "1")
                    AppContext.SetData("viewport.previous", color);
            }
            if (ReferenceEquals(previous, color) || ReferenceEquals(expired, graph))
                throw new Exception("Viewport wrapper reused");
            if (action == "empty") { Observed(action); return true; }
            if (action == "unwritten")
            {
                graph.Rast(Pass.New(color)); // Load + Store without clearing or drawing.
                Observed(action);
                return true;
            }
            var pass = Blue(color);
            graph.Rast(pass);
            switch (action)
            {
                case "draw":
                    previous = color;
                    expired = graph;
                    expiredDevice = frame.Device;
                    cached = pass;
                    Observed(action);
                    return true;
                case "skip":
                    Observed(action);
                    return false;
                case "partial":
                    Observed(action);
                    throw new Exception("Rejected after submission");
                case "discard":
                    graph.Rast(Blue(color, EAttachmentStoreOp.eDontCare));
                    Observed(action);
                    return true;
                case "multi":
                    graph.Rast(Blue(color));
                    Observed(action);
                    return true;
                case "owned":
                    Reuse(frame.Device);
                    return true;
                case "mix":
                    Legacy(frame, true);
                    return true; // A rejected explicit submission must poison this frame.
                case "cross":
                    if (purpose == ViewportPurpose.Preview) return true;
                    if (preview == null) throw new Exception("Missing preview target");
                    Reject(action, () => graph.Rast(Blue(preview)));
                    break;
                case "dispose": Reject(action, graph.Dispose); break;
                case "dispose-device": Reject(action, frame.Device.Dispose); break;
                case "expired-device": Reject(action, expiredDevice.WaitIdle); break;
                case "present": Reject(action, () => graph.Present(color)); break;
                case "caught-present":
                    Reject(action, () => graph.Present(color), swallow: true);
                    return true;
                case "execute": Reject(action, () => frame.Device.ExecuteGraph(graph)); break;
                case "clear":
                    using (var other = ScriptRenderBackend.Current.CreateGraph())
                        Reject(action, () => frame.Clear(other, Vector4.One));
                    break;
                case "expired-graph": Reject(action, () => expired.Rast(pass)); break;
                case "expired-upload": CheckExpiredUpload(frame.Device); break;
                case "expired-execute": Reject(action, () => frame.Device.ExecuteGraph(expired)); break;
                case "caught-expired":
                    // The intervening successful owned-1 frame retired this graph's native lease.
                    Reject(action, () => frame.Device.ExecuteGraph(expired), swallow: true);
                    return true;
                case "expired-color":
                case "resized":
                    Reject(action, () => graph.Rast(Blue(previous)));
                    break;
                case "cached-pass": Reject(action, () => graph.Rast(cached)); break;
                case "nested":
                    Reject(action, () => graph.Rast(Pass.New(new[] { color, previous })));
                    break;
                case "owned-capture":
                    using (var other = GPUGraph.Create()) Reject(action, () => other.Rast(pass));
                    break;
                case "fields":
                case "fields-rast":
                    using (var other = GPUGraph.Create())
                    {
                        other.Rast(OldPass(ImageHandle.FromName("control")));
                        if (other.GetPassIndices().Length != 1) throw new Exception("Invalid legacy control");
                        if (action == "fields") Reject(action, () => other.AddPass(OldPass(color)));
                        else Reject(action, () => other.Rast(OldPass(color)));
                    }
                    break;
                case "parameter":
                    parameters ??= frame.Device.CreateShaderStruct("Presentation::ViewportSource")
                        ?? throw new Exception("Missing Presentation::ViewportSource");
                    Reject(action, () => parameters.SetImage("image", color,
                        new GPUTextureView { mipCount = 1, layerCount = 1 }, 0));
                    break;
                default: throw new Exception("Unknown viewport action " + action);
            }
            throw new Exception("Missing rejection " + action);
        }

        public void Dispose()
        {
            parameters?.Dispose();
            owned?.Dispose();
            texture?.Dispose();
            if (purpose == ViewportPurpose.Preview) preview = null;
            EngineLog.Write("viewport-disposed " + purpose);
        }
    }
}
