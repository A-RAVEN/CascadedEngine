using System;
using System.Collections.Generic;
using System.Threading;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using System.Runtime.InteropServices;
// PKG-03: pure runtime (decoupled from Scripting.Generated.Bindings.ImguiDisplay)
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed;

/// <summary>Pointer movement captured by this viewport, in physical pixels; wheel is in steps.</summary>
public readonly record struct ViewportPointer(float RightDragX, float RightDragY, float MiddleDragX,
    float MiddleDragY, float Wheel);

[Flags]
public enum ViewportNavFlags : uint
{
    None = 0u,
    Hovered = 1u << 0,
    Focused = 1u << 1,
    RightHeld = 1u << 2,
    FastModifier = 1u << 3,
    SlowModifier = 1u << 4,
    FrameSelectedPressed = 1u << 5,
    LeftClicked = 1u << 6,
    LeftDown = 1u << 7,
    LeftPressed = 1u << 8,
    LeftReleased = 1u << 9,
    CancelPressed = 1u << 10,
    ToolTranslatePressed = 1u << 11,
    ToolRotatePressed = 1u << 12,
    ToolScalePressed = 1u << 13,
}

public enum TransformEditPhase
{
    Preview = 0,
    Commit = 1,
    Cancel = 2,
}

/// <summary>Dimension-agnostic viewport navigation and pointer input for preview pipelines.</summary>
public readonly record struct ViewportNavigation(
    float RightDragX, float RightDragY,
    float AltLeftDragX, float AltLeftDragY,
    float MiddleDragX, float MiddleDragY,
    float Wheel,
    float MoveRight, float MoveUp, float MoveForward,
    float DeltaSeconds,
    float PointerX, float PointerY,
    ViewportNavFlags Flags,
    float CameraSpeed = 1.0f)
{
    public const float MinCameraSpeed = 0.25f;
    public const float MaxCameraSpeed = 20.0f;
    /// <summary>Normalizes the editor preview camera speed multiplier to [0.25, 20.0]; non-finite falls back to 1.0.</summary>
    public static float NormalizeCameraSpeed(float speed) =>
        float.IsFinite(speed) ? Math.Clamp(speed, MinCameraSpeed, MaxCameraSpeed) : 1.0f;
    /// <summary>Only the Preview viewport honors the editor camera speed preference; Game always stays at 1.0.</summary>
    public static float CameraSpeedFor(ViewportPurpose purpose, float speed) =>
        purpose == ViewportPurpose.Preview ? NormalizeCameraSpeed(speed) : 1.0f;
    public bool Hovered => (Flags & ViewportNavFlags.Hovered) != 0;
    public bool Focused => (Flags & ViewportNavFlags.Focused) != 0;
    public bool RightHeld => (Flags & ViewportNavFlags.RightHeld) != 0;
    public bool FastModifier => (Flags & ViewportNavFlags.FastModifier) != 0;
    public bool SlowModifier => (Flags & ViewportNavFlags.SlowModifier) != 0;
    public bool FrameSelectedPressed => (Flags & ViewportNavFlags.FrameSelectedPressed) != 0;
    public bool LeftClicked => (Flags & ViewportNavFlags.LeftClicked) != 0;
    public bool LeftDown => (Flags & ViewportNavFlags.LeftDown) != 0;
    public bool LeftPressed => (Flags & ViewportNavFlags.LeftPressed) != 0;
    public bool LeftReleased => (Flags & ViewportNavFlags.LeftReleased) != 0;
    public bool CancelPressed => (Flags & ViewportNavFlags.CancelPressed) != 0;
    public bool ToolTranslatePressed => (Flags & ViewportNavFlags.ToolTranslatePressed) != 0;
    public bool ToolRotatePressed => (Flags & ViewportNavFlags.ToolRotatePressed) != 0;
    public bool ToolScalePressed => (Flags & ViewportNavFlags.ToolScalePressed) != 0;
}

public enum ViewportPurpose { Preview, Game }

/// <summary>
/// Non-destructive Inspector animation preview state passed to Preview viewports (ANIM-02 D6).
/// Pure data contract in Scripting.Managed (zero dependency on Cascaded.Animation.dll).
/// </summary>
public readonly record struct AnimationPreviewOverride(
    string EntityId,
    string ClipPath,
    float Time,
    bool Playing)
{
    public bool Active => !string.IsNullOrEmpty(EntityId);
}

/// <summary>Implemented by a game script to register its viewport factories during assembly loading.</summary>
public interface IProjectRendering
{
    void RegisterPipelines(RenderPipelines pipelines);
}

/// <summary>Optional candidate preparation before publication. The editor supplies a detached
/// copy of the current document. Throw to reject this script version.</summary>
public interface IProjectScenePreview
{
    void PreparePreview(SceneModel snapshot, int documentGeneration);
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
                Host.BoundRenderBackend?.WaitIdle();
                viewport.ReleaseOutput();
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

/// <summary>Dimension-agnostic incremental viewport snap settings forwarded from editor toolbar to Preview pipelines.</summary>
public readonly record struct ViewportSnapSettings(
    bool Enabled,
    float TranslateStep,
    float RotateDegreesStep,
    float ScaleStep)
{
    public static ViewportSnapSettings Disabled => new(false, 0.5f, 15.0f, 0.1f);

    public ViewportSnapSettings Normalize()
    {
        float t = float.IsFinite(TranslateStep) && TranslateStep > 0f ? TranslateStep : 0.5f;
        float r = float.IsFinite(RotateDegreesStep) && RotateDegreesStep > 0f ? RotateDegreesStep : 15.0f;
        float s = float.IsFinite(ScaleStep) && ScaleStep > 0f ? ScaleStep : 0.1f;
        return new ViewportSnapSettings(Enabled, t, r, s);
    }
}

/// <summary>Valid only inside the synchronous Render callback for this viewport.</summary>
public sealed class ViewportFrame
{
    internal readonly ScriptRenderTarget Target;
    public string Diagnostic { internal get; set; }
    internal readonly RenderViewport Owner;
    private readonly Func<SceneModel> snapshot;
    internal bool OutputAttempted;
    internal bool Submitted;
    internal bool Failed;
    internal bool SelectionRequested { get; private set; }
    internal string RequestedSelectionId { get; private set; }
    internal bool TransformEditRequested { get; private set; }
    internal string RequestedTransformEntityId { get; private set; }
    internal TransformEditPhase RequestedTransformPhase { get; private set; }
    internal float3 RequestedTransformPosition { get; private set; }
    internal float3 RequestedTransformRotation { get; private set; }
    internal float3 RequestedTransformScale { get; private set; }
    private bool returned;
    internal bool Live => !returned && ReferenceEquals(RenderViewport.ActiveFrame, this);
    internal void Revoke() => returned = true;
    public long Id { get; }
    public ViewportPurpose Purpose { get; }
    public uint Width { get; }
    public uint Height { get; }
    public ViewportPointer Pointer { get; }
    public ViewportNavigation Navigation { get; }
    public ViewportSnapSettings Snap { get; }
    public AnimationPreviewOverride AnimationPreview { get; }
    public DebugDraw3D DebugDraw { get; }
    public DebugDrawOptions DebugDrawOptions { get; }
    public string SelectedEntityId { get; }
    public int DocumentGeneration { get; }
    public SceneModel GetSceneSnapshot() => Live ? snapshot?.Invoke() : throw new InvalidOperationException("Expired viewport frame");

    /// <summary>
    /// Request the editor preview host to update its active entity selection (null/empty clears selection).
    /// Only honored for ViewportPurpose.Preview while the editor is neither playing nor awaiting confirmation.
    /// </summary>
    public void RequestSelection(string entityId)
    {
        if (!Live) throw Rejected("RequestSelection outside Render callback");
        if (Purpose != ViewportPurpose.Preview) return;
        SelectionRequested = true;
        RequestedSelectionId = string.IsNullOrWhiteSpace(entityId) ? null : entityId;
    }

    /// <summary>
    /// Request the editor preview host to preview, commit, or cancel a transform edit on an entity.
    /// Dimension-agnostic contract usable by both 2D and 3D project gizmos; ignored outside Preview.
    /// </summary>
    public void RequestTransformEdit(string entityId, TransformEditPhase phase, float3 position, float3 rotation, float3 scale)
    {
        if (!Live) throw Rejected("RequestTransformEdit outside Render callback");
        if (Purpose != ViewportPurpose.Preview || string.IsNullOrWhiteSpace(entityId)) return;
        if (phase != TransformEditPhase.Cancel && (!IsFinite(position) || !IsFinite(rotation) || !IsFinite(scale)))
            return;
        TransformEditRequested = true;
        RequestedTransformEntityId = entityId;
        RequestedTransformPhase = phase;
        RequestedTransformPosition = position;
        RequestedTransformRotation = rotation;
        RequestedTransformScale = scale;
    }

    private static bool IsFinite(float3 v) => float.IsFinite(v.x) && float.IsFinite(v.y) && float.IsFinite(v.z);

    internal ViewportFrame(RenderViewport viewport, ScriptRenderTarget target, uint width, uint height,
        Func<SceneModel> snapshot, int generation, ViewportInputState navigation, string selectedEntityId = null,
        ViewportSnapSettings snap = default, float cameraSpeed = 1.0f,
        AnimationPreviewOverride animationPreview = default,
        DebugDrawOptions debugDrawOptions = default)
    {
        Owner = viewport;
        Id = viewport.Id;
        Purpose = viewport.Purpose;
        Target = target;
        Width = width;
        Height = height;
        this.snapshot = snapshot;
        DocumentGeneration = generation;
        SelectedEntityId = viewport.Purpose == ViewportPurpose.Preview ? selectedEntityId : null;
        Snap = viewport.Purpose == ViewportPurpose.Preview ? snap.Normalize() : ViewportSnapSettings.Disabled;
        AnimationPreview = viewport.Purpose == ViewportPurpose.Preview ? animationPreview : default;
        DebugDraw = viewport.DebugDraw;
        DebugDrawOptions = viewport.Purpose == ViewportPurpose.Preview ? debugDrawOptions : DebugDrawOptions.Disabled;
        Pointer = new(navigation.orbitX, navigation.orbitY, navigation.panX, navigation.panY, navigation.zoom);
        Navigation = new(
            navigation.orbitX, navigation.orbitY,
            navigation.altOrbitX, navigation.altOrbitY,
            navigation.panX, navigation.panY,
            navigation.zoom,
            navigation.moveRight, navigation.moveUp, navigation.moveForward,
            navigation.deltaSeconds,
            navigation.pointerX, navigation.pointerY,
            (ViewportNavFlags)navigation.navFlags,
            ViewportNavigation.CameraSpeedFor(viewport.Purpose, cameraSpeed));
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
        if (!Live || operation is "Dispose" or "GetWindowHandle" or "CreateRecordingGraph" or "Export")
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
    internal readonly DebugDraw3D DebugDraw = new();
    internal int LastDebugDrawVertexCount;
    internal ScriptRenderTarget Capture;
    private ScriptRenderTarget staging;
    private ScriptRenderTarget window;
    private ScriptRenderGraph presentation;
    private ScriptShaderStruct source;
    private ScriptRenderGraph emptyPresentation;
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

    internal enum OutputKind { Scene, Clear, ClearPresent, Present }

    // Queue acceptance and completion have different owners. Never re-submit a
    // graph on a partial or unknown result, including when observing a frame.
    internal static void SubmitOutput(CRenderBackend backend, GPUGraph graph, OutputKind kind)
    {
        var trace = Scene.SceneProbe.CurrentSubmission;
        trace?.Attempt(kind, (ulong)graph.NativeSelf);
        var result = backend.ExecuteGraphWithResult(graph);
        trace?.Result(kind, (ulong)graph.NativeSelf, result);
        if (result.status != GraphStatus.Success || result.error != GraphError.None || result.submissions == 0)
        {
            // Transient WSI swapchain out-of-date / minimize-restore acquire miss (0 GPU submissions):
            // backend has already marked the swapchain for recreation on the next frame.
            bool isTransientSwapchainAcquire =
                (kind == OutputKind.Present || kind == OutputKind.ClearPresent) &&
                result.status == GraphStatus.Failed &&
                result.error == GraphError.Acquire &&
                result.submissions == 0 &&
                trace == null &&
                Environment.GetEnvironmentVariable("CASCADED_PIPELINE_PROBE") != "1";
            if (isTransientSwapchainAcquire) return;
            throw new InvalidOperationException($"Viewport {kind} submission: {result.status}/{result.error}, accepted {result.submissions}");
        }
    }

    private bool RenderAutomatic(IViewportPipeline pipeline, ViewportFrame frame)
    {
        var backend = ScriptRenderBackend.Current;
        var owned = backend.Native.CreateRecordingGraph();
        Interlocked.Increment(ref LiveBorrowed);
        try
        {
            frame.Borrow(owned, backend.Native);
            var check = ViewportLifetimeProbe.RetainForTest(frame);
            bool completed;
            try { completed = pipeline.Render(frame); }
            finally { frame.Revoke(); }
            check?.Invoke();
            if (!completed || frame.Failed) return false;
            if (owned.HasPresentation() || !owned.StoresExternalColor(frame.Target.Image))
                throw frame.Rejected("Viewport graph must write and store frame.Color without presenting");
            var count = (uint)owned.GetPassIndices().Length;
            SubmitOutput(backend.Native, owned, OutputKind.Scene);
            ++backend.ExecuteGraphCount;
            ++Executions;
            // The backend retains in-flight resources and tracks subsequent reads of the target.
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
        Func<SceneModel> snapshot = null, int generation = 0, ViewportInputState navigation = default,
        string selectedEntityId = null, Action<string> onSelectionRequested = null,
        Action<string, TransformEditPhase, float3, float3, float3> onTransformEditRequested = null,
        ViewportSnapSettings snap = default, float cameraSpeed = 1.0f,
        AnimationPreviewOverride animationPreview = default,
        DebugDrawOptions debugDrawOptions = default)
    {
        lock (GameAssembly.RenderGate)
        {
            error = string.Empty;
            if (width == 0 || height == 0 || target == null) return false;
            LastGraphSelf = LastGraphToken = LastPassCount = 0;
            Executions = LastPresentCount = 0;
            DebugDraw.Clear();
            LastDebugDrawVertexCount = 0;
            if (target.IsBackbuffer())
            {
                if (window != target || staging?.Width != width || staging.Height != height)
                {
                    var backend = ScriptRenderBackend.Current;
                    backend.WaitIdle();
                    ReleaseOutput();
                    staging = backend.CreateCaptureTarget(width, height) ?? throw new InvalidOperationException(backend.GetLastError());
                    window = target;
                }
                target = staging;
            }
            Capture = target;
            var previous = ActiveFrame;
            try
            {
                var pipeline = GameAssembly.Rendering?.Instance(this);
                if (pipeline == null) return false;
                var frame = new ViewportFrame(this, target, width, height, snapshot, generation, navigation, selectedEntityId, snap, cameraSpeed, animationPreview, debugDrawOptions);
                ActiveFrame = frame;
                bool completed = GameAssembly.Rendering.Automatic(Purpose)
                    ? RenderAutomatic(pipeline, frame) : pipeline.Render(frame);
                LastDebugDrawVertexCount = DebugDraw.TotalVertexCount;
                bool drawn = completed && frame.Submitted && !frame.Failed;
                if (!frame.Failed && Purpose == ViewportPurpose.Preview)
                {
                    if (frame.SelectionRequested)
                        onSelectionRequested?.Invoke(frame.RequestedSelectionId);
                    if (frame.TransformEditRequested)
                        onTransformEditRequested?.Invoke(
                            frame.RequestedTransformEntityId,
                            frame.RequestedTransformPhase,
                            frame.RequestedTransformPosition,
                            frame.RequestedTransformRotation,
                            frame.RequestedTransformScale);
                }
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
            finally { ActiveFrame = previous; }
        }
    }

    internal void Finish(ScriptRenderBackend device, ScriptRenderTarget target, bool drawn)
    {
        if (!target.IsBackbuffer())
        {
            if (!drawn) WindowOutput.Clear(device, target);
            return;
        }
        if (!drawn)
        {
            emptyPresentation ??= WindowOutput.CreateClearGraph(device, target);
            if (device.SubmitOutput(emptyPresentation, OutputKind.ClearPresent) != 0) throw new InvalidOperationException(device.GetLastError());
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
        if (device.SubmitOutput(presentation, OutputKind.Present) != 0) throw new InvalidOperationException(device.GetLastError());
        PresentationGraphSelf = presentation.NativeSelf;
    }

    internal bool HasLiveOutput => staging != null || presentation != null || emptyPresentation != null;

    internal void ReleaseOutput()
    {
        PresentationGraphSelf = 0;
        emptyPresentation?.Dispose();
        emptyPresentation = null;
        presentation?.Dispose();
        presentation = null;
        source?.Dispose();
        source = null;
        staging?.Dispose();
        staging = window = Capture = null;
    }

    public void Dispose()
    {
        lock (GameAssembly.RenderGate)
        {
            if (staging != null || presentation != null || emptyPresentation != null)
                ScriptRenderBackend.Current?.WaitIdle();
            GameAssembly.Rendering?.Release(this);
            ReleaseAutomatic();
            retainedGraph?.ReleaseReference();
            retainedGraph = null;
            ReleaseOutput();
            Capture = null;
            LastGraphSelf = LastGraphToken = LastPassCount = 0;
        }
    }
}

internal static class WindowOutput
{
    internal static void Clear(ScriptRenderBackend backend, ScriptRenderTarget target)
    {
        using var scope = Profiler.Scope("Viewport.Clear");
        using var graph = CreateClearGraph(backend, target);
        if (backend.SubmitOutput(graph, RenderViewport.OutputKind.Clear) != 0) throw new InvalidOperationException(backend.GetLastError());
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
