using System;
using System.Collections.Generic;
using System.Threading;
using Scripting.Generated.Graph;
using GraphPass = Scripting.Generated.Graph.RenderPass;
using GraphAttachment = Scripting.Generated.Graph.AttachmentConfig;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using System.Runtime.InteropServices;
using Scripting.Generated.Bindings.ImguiDisplay;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed;

/// <summary>Pointer movement captured by this viewport, in physical pixels; wheel is in steps.</summary>
public readonly record struct ViewportPointer(float RightDragX, float RightDragY, float MiddleDragX,
    float MiddleDragY, float Wheel);

public enum ViewportPurpose { Preview, Game }

/// <summary>Implemented by a game script to register its viewport factories during assembly loading.</summary>
public interface IProjectRendering
{
    void RegisterPipelines(RenderPipelines pipelines);
}

public interface IViewportPipeline : IDisposable
{
    bool Render(ViewportFrame frame);
}

/// <summary>Optional, project-defined viewport state transferred between compatible script versions.</summary>
public interface IViewportReloadState
{
    byte[] SaveViewportState();
    void RestoreViewportState(byte[] bytes);
}

public sealed class RenderPipelines
{
    private readonly Dictionary<ViewportPurpose, (Func<IViewportPipeline> Create, bool Automatic)> factories = new();
    private readonly Dictionary<RenderViewport, IViewportPipeline> instances = new();
    private bool sealedRegistry;

    internal RenderPipelines() { }

    public void Register(ViewportPurpose purpose, Func<IViewportPipeline> factory) =>
        Add(purpose, factory, false);

    /// <summary>Record into frame.Graph. Only the host submits a successful, stored output.</summary>
    public void RegisterGraph(ViewportPurpose purpose, Func<IViewportPipeline> factory) =>
        Add(purpose, factory, true);

    internal bool Automatic(ViewportPurpose purpose) => factories[purpose].Automatic;

    private void Add(ViewportPurpose purpose, Func<IViewportPipeline> factory, bool automatic)
    {
        ArgumentNullException.ThrowIfNull(factory);
        if (sealedRegistry || !factories.TryAdd(purpose, (factory, automatic)))
            throw new InvalidOperationException($"Cannot register viewport pipeline for {purpose}");
    }

    internal bool Has(ViewportPurpose purpose) => factories.ContainsKey(purpose);
    internal void Seal() => sealedRegistry = true;

    internal IViewportPipeline Instance(RenderViewport viewport)
    {
        if (!factories.TryGetValue(viewport.Purpose, out var factory)) return null;
        if (!instances.TryGetValue(viewport, out var pipeline))
            instances.Add(viewport, pipeline = factory.Create() ?? throw new InvalidOperationException("Viewport factory returned null"));
        return pipeline;
    }

    internal void PrepareViews(RenderPipelines previous)
    {
        foreach (var (viewport, old) in previous.instances)
        {
            var replacement = Instance(viewport);
            if (old is IViewportReloadState source && replacement is IViewportReloadState target)
                target.RestoreViewportState(source.SaveViewportState());
        }
    }

    internal void Release(RenderViewport viewport)
    {
        if (instances.Remove(viewport, out var pipeline))
        {
            try
            {
                viewport.Drain();
                Host.BoundRenderBackend?.WaitIdle();
                viewport.ReleaseGraph(this);
                pipeline.Dispose();
            }
            catch (Exception e) { Host.LogFromEditor($"Viewport {viewport.Id} disposal failed: {e.Message}"); }
        }
    }

    internal void Retire()
    {
        foreach (var viewport in new List<RenderViewport>(instances.Keys)) Release(viewport);
        factories.Clear();
        if (Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_RELOAD") == "1")
            EngineLog.Write($"viewport-retired liveBorrowed={RenderViewport.LiveBorrowed}");
    }
}

/// <summary>Valid only inside the synchronous Render callback for this viewport.</summary>
public sealed class ViewportFrame
{
    internal readonly ScriptRenderTarget Target;
    public string Diagnostic { internal get; set; }
    internal readonly RenderViewport Owner;
    private readonly Func<SceneModel> snapshot;
    internal bool Submitted;
    internal bool Failed;
    private bool returned;
    internal bool Live => !returned && ReferenceEquals(RenderViewport.ActiveFrame, this);
    internal void Revoke() => returned = true;
    public long Id { get; }
    public ViewportPurpose Purpose { get; }
    public uint Width { get; }
    public uint Height { get; }
    public ViewportPointer Pointer { get; }
    public int DocumentGeneration { get; }
    public SceneModel GetSceneSnapshot() => Live ? snapshot?.Invoke() : throw new InvalidOperationException("Expired viewport frame");

    internal ViewportFrame(RenderViewport viewport, ScriptRenderTarget target, uint width, uint height,
        Func<SceneModel> snapshot, int generation, SceneViewRect navigation)
    {
        Owner = viewport;
        Id = viewport.Id;
        Purpose = viewport.Purpose;
        Target = target;
        Width = width;
        Height = height;
        this.snapshot = snapshot;
        DocumentGeneration = generation;
        Pointer = new(navigation.orbitX, navigation.orbitY, navigation.panX, navigation.panY, navigation.zoom);
    }

    // The game receives guarded aliases only. The underlying lease and image belong to the host.
    private GPUGraph graph;
    private ImageHandle color;
    private CRenderBackend device;
    internal bool Automatic => graph != null;
    public GPUGraph Graph => Live && Automatic ? graph : throw Rejected("Graph outside RegisterGraph callback");
    public ImageHandle Color => Live && Automatic ? color : throw Rejected("Color outside RegisterGraph callback");
    public CRenderBackend Device => Live && Automatic ? device : throw Rejected("Device outside RegisterGraph callback");

    internal InvalidOperationException Rejected(string reason)
    {
        if (RenderViewport.ActiveFrame is { Live: true } current)
        {
            current.Failed = true;
            current.Diagnostic ??= reason;
        }
        return new InvalidOperationException(reason);
    }

    internal void Borrow(GPUGraph owned, CRenderBackend backend)
    {
        graph = owned.Borrow(CheckGraph);
        color = new ImageHandle(Target.Image.Kind, Target.Image.Handle, Target.Image.Name) { Access = CheckGraph };
        device = backend.Borrow(CheckDevice);
        device.CheckArgument = CheckDeviceArgument;
    }

    private void CheckDeviceArgument(object argument)
    {
        if (argument is not GPUGraph candidate) return;
        // Check the alias even when the underlying diagnostic lease has already retired.
        candidate.Access?.Invoke("Export");
        if (!candidate.Disposed && candidate.HasPresentation())
            throw Rejected("Only the host may present a viewport");
    }

    private void CheckGraph(string operation)
    {
        if (!Live) throw Rejected("Expired viewport graph or color");
        if (operation is "Dispose" or "Export" or "Present")
            throw Rejected($"Viewport host owns graph submission and presentation ({operation})");
    }

    private void CheckDevice(string operation)
    {
        if (!Live || operation is "Dispose" or "GetWindowHandle" or "Export")
            throw Rejected($"Invalid viewport device operation ({operation})");
    }

    [Obsolete("Use RegisterGraph and frame.Graph.Rast(RenderPass.New(frame.Color, config)).")]
    public void Clear(ScriptRenderGraph graph, System.Numerics.Vector4 color)
    {
        Bind(graph);
        graph.AddColorPass(Target, color, false);
    }

    [Obsolete("Use RegisterGraph and append DrawCall records to a batch.")]
    public int AddTrianglePass(ScriptRenderGraph graph, string shader, string stream, string buffer,
        uint count, System.Numerics.Vector4 clear)
    {
        Bind(graph);
        return graph.AddTrianglePass(Target, shader, stream, buffer, count, clear.X, clear.Y, clear.Z, clear.W,
            0, 0, (int)Width, (int)Height);
    }

    internal void Bind(ScriptRenderGraph graph)
    {
        ArgumentNullException.ThrowIfNull(graph);
        if (Automatic) throw Rejected("RegisterGraph does not allow explicit output submission");
        if (!Live || graph.Frame != null && graph.Frame != this || graph.Materialized)
            throw new InvalidOperationException("Invalid frame or submitted viewport graph");
        graph.Frame = this;
    }
}

internal sealed class RenderViewport(ViewportPurpose purpose) : IDisposable
{
    private static long nextId;
    [ThreadStatic] internal static ViewportFrame ActiveFrame;
    internal long Id { get; } = Interlocked.Increment(ref nextId);
    internal ViewportPurpose Purpose { get; } = purpose;
    internal ulong LastGraphSelf, LastGraphToken;
    internal uint LastPassCount;
    internal int DrawnFrames;
    internal ScriptRenderTarget Capture;
    private readonly ViewportSlot[] slots = { new(), new() };
    private int nextSlot, index, epoch;
    private bool deferred;
    private ScriptRenderTarget surface;
    private RenderPipelines registry;
    private ViewportSlot Current => slots[index];
    private ScriptRenderTarget staging => Current.Staging;
    private static readonly bool Probe = Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_FRAME_PROBE") == "1";
    private long serial, waitNs;
    private int pending, depth;
    private string marker;

    internal string FrameProbe => !Probe ? string.Empty :
        $" serial={serial} slot={index} depth={depth} pending={pending} waitNs={waitNs} inputMarker={marker}";

    internal void Drain()
    {
        foreach (var slot in slots) slot.Release();
        surface = Capture = null;
        registry = null;
        nextSlot = index = 0;
        PresentationGraphSelf = 0;
        deferred = false;
    }

    private ScriptRenderTarget Begin(ScriptRenderTarget target, uint width, uint height, int generation)
    {
        var owner = GameAssembly.Rendering;
        bool candidate = owner?.Has(Purpose) == true && owner.Automatic(Purpose) &&
            Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_FRAMES") == "2";
        if (surface != target || epoch != generation || owner != registry || candidate != deferred ||
            (staging != null && (staging.Width != width || staging.Height != height)))
        {
            Drain();
            surface = target;
            registry = owner;
            epoch = generation;
            deferred = candidate;
        }
        if (Probe)
        {
            marker = Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_INPUT_MARKER");
            pending = deferred && slots[1 - nextSlot].Pending ? 1 : 0;
            depth = 0;
            // Mesh import can tick the host before the first marked input.
            if (!string.IsNullOrEmpty(marker)) ++serial;
        }
        index = nextSlot;
        waitNs = Current.Retire();
        if (target.IsBackbuffer() || deferred)
        {
            var backend = ScriptRenderBackend.Current;
            Current.Staging ??= backend.CreateCaptureTarget(width, height) ??
                throw new InvalidOperationException(backend.GetLastError());
            target = staging;
        }
        if (deferred)
        {
            Current.Begin();
            nextSlot ^= 1;
        }
        return Capture = target;
    }

    internal void RegisterUI()
    {
        if (!deferred) return;
        Current.Reserve();
        Current.Seal();
        ViewportTicket ui = null;
        try { ui = ViewportTicket.ReserveUI(); }
        finally { Current.Resolve(ui); }
    }
    internal ulong PresentationGraphSelf { get; private set; }
    private ScriptRenderGraph retainedGraph;
    private RenderPipelines graphOwner;
    private GPUGraph retainedAutomatic;
    internal static int LiveBorrowed;
    internal int Executions;

    private void ReleaseAutomatic()
    {
        if (retainedAutomatic == null) return;
        retainedAutomatic.Dispose();
        retainedAutomatic = null;
        Interlocked.Decrement(ref LiveBorrowed);
    }

    // The experiment is available only inside the native tester. Production hosts
    // have no export and never transfer submission ownership to the project.
    private static unsafe class MainIdleTrial
    {
        private static readonly delegate* unmanaged<nuint, int> decide = Resolve();

        private static delegate* unmanaged<nuint, int> Resolve()
        {
            if (Environment.GetEnvironmentVariable("CASCADED_MAIN_IDLE_TRIAL") is not ("ABBA" or "BAAB"))
                return null;
            return NativeLibrary.TryGetExport(NativeLibrary.GetMainProgramHandle(), "TrySkipMainGraphIdle", out var address)
                ? (delegate* unmanaged<nuint, int>)address : null;
        }

        internal static bool Skip(GPUGraph graph) => decide != null && decide((nuint)graph.NativeSelf) == 1;
    }

    private bool RenderAutomatic(IViewportPipeline pipeline, ViewportFrame frame, bool stableWindow)
    {
        var backend = ScriptRenderBackend.Current;
        var owned = GPUGraph.Create();
        Interlocked.Increment(ref LiveBorrowed);
        try
        {
            frame.Borrow(owned, backend.Native);
            var checkBorrow = Probe && serial == 1 ? ViewportLifetimeProbe.Retain(frame) : null;
            bool completed;
            try { completed = pipeline.Render(frame); }
            finally { frame.Revoke(); }
            checkBorrow?.Invoke();
            if (checkBorrow != null && deferred) ViewportLifetimeProbe.DelayReaders();
            if (!completed || frame.Failed) return false;
            if (owned.HasPresentation() || !owned.StoresExternalColor(frame.Target.Image))
                throw frame.Rejected("Viewport graph must write and store frame.Color without presenting");
            if (Probe && Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_VERIFY_COLOR") is string rgb)
            {
                var c = rgb.Split(',');
                var clear = GraphicsClearValue.ClearColor(byte.Parse(c[0]) / 255f, byte.Parse(c[1]) / 255f,
                    byte.Parse(c[2]) / 255f, 1);
                owned.Rast(GraphPass.New(frame.Target.Image, GraphAttachment.Clear(clear)));
            }
            var count = (uint)owned.GetPassIndices().Length;
            if (deferred) Current.Produce(owned);
            else backend.Native.ExecuteGraph(owned);
            ++backend.ExecuteGraphCount;
            ++Executions;
            if (!deferred && (!stableWindow || !MainIdleTrial.Skip(owned)))
            {
                backend.Native.WaitIdle();
                ++backend.WaitIdleCount;
            }
            ReleaseAutomatic();
            graphOwner = GameAssembly.Rendering;
            retainedAutomatic = owned;
            LastGraphSelf = (ulong)owned.NativeSelf;
            LastGraphToken = (ulong)owned.Token;
            LastPassCount = count;
            frame.Submitted = true;
            return true;
        }
        finally
        {
            if (retainedAutomatic != owned)
            {
                owned.Dispose();
                Interlocked.Decrement(ref LiveBorrowed);
            }
        }
    }

    internal void ReleaseGraph(RenderPipelines owner)
    {
        if (graphOwner != owner) return;
        ReleaseAutomatic();
        retainedGraph?.ReleaseReference();
        retainedGraph = null;
        graphOwner = null;
        LastGraphSelf = LastGraphToken = LastPassCount = 0;
    }
    internal int LastPresentCount;
    private string lastFailure;
    internal void Record(ScriptRenderGraph graph)
    {
        ++Executions;
        if (graph != retainedGraph)
        {
            retainedGraph?.ReleaseReference();
            graphOwner = GameAssembly.Rendering;
            retainedGraph = graph;
            retainedGraph.RetainReference();
        }
        LastGraphSelf = graph.NativeSelf;
        LastGraphToken = graph.Token;
        LastPassCount = graph.GetPassCount();
    }
    internal bool Draw(ScriptRenderTarget target, uint width, uint height, out string error,
        Func<SceneModel> snapshot = null, int generation = 0, SceneViewRect navigation = default)
    {
        lock (GameAssembly.RenderGate)
        {
            error = string.Empty;
            if (width == 0 || height == 0 || target == null) return false;
            LastGraphSelf = LastGraphToken = LastPassCount = 0;
            Executions = LastPresentCount = 0;
            bool stableWindow = surface == target && target.IsBackbuffer() && staging?.Width == width &&
                staging.Height == height && Purpose == ViewportPurpose.Game && DrawnFrames > 0 && ActiveFrame == null;
            target = Begin(target, width, height, generation);
            var previous = ActiveFrame;
            try
            {
                var pipeline = GameAssembly.Rendering?.Instance(this);
                if (pipeline == null) return false;
                var frame = new ViewportFrame(this, target, width, height, snapshot, generation, navigation);
                ActiveFrame = frame;
                bool completed = GameAssembly.Rendering.Automatic(Purpose)
                    ? RenderAutomatic(pipeline, frame, stableWindow) : pipeline.Render(frame);
                bool drawn = completed && frame.Submitted && !frame.Failed;
                error = frame.Diagnostic ?? (completed && !frame.Submitted ? "Viewport callback completed without submitting its output" : string.Empty);
                if (error.Length != 0 && lastFailure != error) Host.LogFromEditor($"{Purpose} viewport {Id}: {error}");
                lastFailure = error;
                if (drawn) ++DrawnFrames;
                return drawn;
            }
            catch (Exception e)
            {
                error = $"{Purpose} viewport {Id}: {e.Message}";
                if (lastFailure != error) Host.LogFromEditor(error);
                lastFailure = error;
                return false;
            }
            finally
            {
                if (deferred && ActiveFrame?.Submitted != true) Current.Seal();
                ActiveFrame = previous;
            }
        }
    }

    internal void Finish(ScriptRenderBackend device, ScriptRenderTarget target, bool drawn)
    {
        bool copy = deferred && drawn && target.IsBackbuffer();
        bool screenshot = deferred && drawn && Probe &&
            Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_SCREENSHOT") == "1";
        ViewportTicket capture = null;
        if (copy) Current.Reserve();
        if (screenshot) Current.Reserve();
        Current.Seal();
        try
        {
            if (target.IsBackbuffer()) Present(device, target, drawn, copy);
            else if (!drawn) WindowOutput.Clear(device, Capture);
            // The readback owner blocks on its token before handing control back
            // for the next Tick. Keep this version in the slot across the handoff.
            if (screenshot)
            {
                Current.WaitForCapture();
                capture = ViewportTicket.ReserveCapture();
            }
        }
        finally
        {
            if (copy) Current.Resolve(null);
            if (screenshot) Current.Resolve(capture);
        }
        if (Probe && deferred) depth = (slots[0].Pending ? 1 : 0) + (slots[1].Pending ? 1 : 0);
    }

    private void Present(ScriptRenderBackend device, ScriptRenderTarget target, bool drawn, bool copy)
    {
        ref var presentation = ref Current.Presentation;
        ref var emptyPresentation = ref Current.EmptyPresentation;
        ref var source = ref Current.Source;
        if (!drawn)
        {
            emptyPresentation ??= WindowOutput.CreateClearGraph(device, target);
            if (device.SubmitGraph(emptyPresentation) != 0) throw new InvalidOperationException(device.GetLastError());
            device.WaitIdle();
            PresentationGraphSelf = emptyPresentation.NativeSelf;
            if (staging != null) WindowOutput.Clear(device, staging);
            return;
        }
        if (presentation == null)
        {
            var graph = device.CreateGraph() ?? throw new InvalidOperationException(device.GetLastError());
            try
            {
                const string stream = "screen";
                var xy = new float[] { -1, -1, -1, 3, 3, -1 };
                graph.SetVertexStream(stream, new VertexInputsDescriptor { stride = 8, attributes = new[] {
                    new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat } } });
                var library = device.FindRootStructData("Editor::Shaders/ViewportCopy") != null ? "Editor" : "Presentation";
                source = device.CreateShaderStruct(library + "::ViewportSource") ?? throw new InvalidOperationException(device.GetLastError());
                if (source.SetTargetImage("image", staging) != 0) throw new InvalidOperationException(source.GetLastError());
                if (graph.AddBuffer(stream, new GPUBufferDescriptor { count = 3, stride = 8 },
                        MemoryMarshal.AsBytes(xy.AsSpan()).ToArray()) != 0 ||
                    graph.AddTrianglePass(target, library + "::Shaders/ViewportCopy", stream, stream, 3, 0, 0, 0, 1,
                        0, 0, (int)staging.Width, (int)staging.Height) != 0 ||
                    graph.SetPassParam(0, "source", source) != 0 || graph.Present(target) != 0)
                    throw new InvalidOperationException(graph.GetLastError());
                presentation = graph;
            }
            catch { graph.Dispose(); source?.Dispose(); source = null; throw; }
        }
        if (device.SubmitGraphCore(presentation, copy ? Current : null) != 0)
            throw new InvalidOperationException(device.GetLastError());
        if (!copy) device.WaitIdle();
        PresentationGraphSelf = presentation.NativeSelf;
    }

    public void Dispose()
    {
        lock (GameAssembly.RenderGate)
        {
            GameAssembly.Rendering?.Release(this);
            ReleaseAutomatic();
            retainedGraph?.ReleaseReference();
            retainedGraph = null;
            Drain();
            Capture = null;
            LastGraphSelf = LastGraphToken = LastPassCount = 0;
        }
    }
}

internal static class WindowOutput
{
    internal static void Clear(ScriptRenderBackend backend, ScriptRenderTarget target)
    {
        using var graph = CreateClearGraph(backend, target);
        if (backend.SubmitGraph(graph) != 0) throw new InvalidOperationException(backend.GetLastError());
        backend.WaitIdle();
    }

    internal static ScriptRenderGraph CreateClearGraph(ScriptRenderBackend backend, ScriptRenderTarget target)
    {
        var graph = backend.CreateGraph() ?? throw new InvalidOperationException(backend.GetLastError());
        graph.AddColorPass(target, new System.Numerics.Vector4(0, 0, 0, 1), false);
        if (target.IsBackbuffer() && graph.Present(target) != 0)
        {
            graph.Dispose();
            throw new InvalidOperationException(graph.GetLastError());
        }
        return graph;
    }
}
