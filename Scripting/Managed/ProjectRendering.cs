using System;
using System.Collections.Generic;
using System.Threading;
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
    private readonly Dictionary<ViewportPurpose, Func<IViewportPipeline>> factories = new();
    private readonly Dictionary<RenderViewport, IViewportPipeline> instances = new();
    private bool sealedRegistry;

    internal RenderPipelines() { }

    public void Register(ViewportPurpose purpose, Func<IViewportPipeline> factory)
    {
        ArgumentNullException.ThrowIfNull(factory);
        if (sealedRegistry || !factories.TryAdd(purpose, factory))
            throw new InvalidOperationException($"Cannot register viewport pipeline for {purpose}");
    }

    internal bool Has(ViewportPurpose purpose) => factories.ContainsKey(purpose);
    internal void Seal() => sealedRegistry = true;

    internal IViewportPipeline Instance(RenderViewport viewport)
    {
        if (!factories.TryGetValue(viewport.Purpose, out var factory)) return null;
        if (!instances.TryGetValue(viewport, out var pipeline))
            instances.Add(viewport, pipeline = factory() ?? throw new InvalidOperationException("Viewport factory returned null"));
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
    internal bool Live => ReferenceEquals(RenderViewport.ActiveFrame, this);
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

    public void Clear(ScriptRenderGraph graph, System.Numerics.Vector4 color)
    {
        Bind(graph);
        graph.AddColorPass(Target, color, false);
    }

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
    private ScriptRenderTarget staging;
    private ScriptRenderTarget window;
    private ScriptRenderGraph presentation;
    private ScriptShaderStruct source;
    private ScriptRenderGraph emptyPresentation;
    internal ulong PresentationGraphSelf { get; private set; }
    private ScriptRenderGraph retainedGraph;
    private RenderPipelines graphOwner;

    internal void ReleaseGraph(RenderPipelines owner)
    {
        if (graphOwner != owner) return;
        retainedGraph?.ReleaseReference();
        retainedGraph = null;
        graphOwner = null;
        LastGraphSelf = LastGraphToken = LastPassCount = 0;
    }
    internal int LastPresentCount;
    private string lastFailure;
    internal void Record(ScriptRenderGraph graph)
    {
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
            LastPresentCount = 0;
            if (target.IsBackbuffer())
            {
                if (window != target || staging?.Width != width || staging.Height != height)
                {
                    var backend = ScriptRenderBackend.Current;
                    backend.WaitIdle();
                    ReleasePresentation();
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
                var frame = new ViewportFrame(this, target, width, height, snapshot, generation, navigation);
                ActiveFrame = frame;
                bool completed = pipeline.Render(frame);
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
        if (device.SubmitGraph(presentation) != 0) throw new InvalidOperationException(device.GetLastError());
        device.WaitIdle();
        PresentationGraphSelf = presentation.NativeSelf;
    }

    private void ReleasePresentation()
    {
        PresentationGraphSelf = 0;
        emptyPresentation?.Dispose();
        emptyPresentation = null;
        presentation?.Dispose();
        presentation = null;
        source?.Dispose();
        source = null;
        staging?.Dispose();
        staging = window = null;
    }

    public void Dispose()
    {
        lock (GameAssembly.RenderGate)
        {
            GameAssembly.Rendering?.Release(this);
            retainedGraph?.ReleaseReference();
            retainedGraph = null;
            ReleasePresentation();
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
