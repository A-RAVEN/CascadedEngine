using System;
using System.Numerics;
using Scripting.Managed;

public sealed class Lifecycle : IGameScript, IProjectRendering
{
    private sealed class Probe : IViewportPipeline
    {
        private readonly TwoPass draw = new();
        private readonly ScriptRenderBackend device = ScriptRenderBackend.Current;
        private static ScriptRenderGraph previewGraph;
        private ScriptRenderGraph previous;
        private ViewportFrame previousFrame;
        public bool Render(ViewportFrame frame)
        {
            string mode = Environment.GetEnvironmentVariable("CASCADED_VIEWPORT_ACTION");
            if (mode == "cross" && frame.Purpose == ViewportPurpose.Game)
            {
                if (previewGraph == null || device.SubmitGraph(previewGraph) == 0)
                    throw new Exception("Another viewport graph was accepted");
                EngineLog.Write("Other viewport rejected");
                return false;
            }
            if (mode == "skip") return false;
            if (mode == "stale")
            {
                if (previous == null || device.SubmitGraph(previous) == 0)
                    throw new Exception("An expired graph was accepted");
                try { previousFrame.Clear(previous, Vector4.One); }
                catch (InvalidOperationException) { EngineLog.Write("Expired viewport rejected"); return false; }
                throw new Exception("An expired attachment was accepted");
            }
            if (mode == "retry")
            {
                using var first = device.CreateGraph();
                frame.Clear(first, Vector4.One);
                if (device.SubmitGraph(first) != 0) throw new Exception(device.GetLastError());
                int same = device.SubmitGraph(first);
                string firstError = device.GetLastError();
                using var other = device.CreateGraph();
                frame.Clear(other, Vector4.One);
                int replacement = device.SubmitGraph(other);
                string secondError = device.GetLastError();
                if (same == 0 || replacement == 0 ||
                    !firstError.Contains("submission already attempted") ||
                    !secondError.Contains("submission already attempted"))
                    throw new Exception($"Unexpected retry results: {same} {firstError}, {replacement} {secondError}");
                frame.Diagnostic = $"original rejected ({same}), replacement rejected ({replacement})";
                return false;
            }
            if (mode == "partial")
            {
                using var graph = device.CreateGraph();
                frame.Clear(graph, Vector4.One);
                if (device.SubmitGraph(graph) != 0) throw new Exception(device.GetLastError());
                throw new Exception("Rejected after submission");
            }
            previous?.Dispose();
            previous = device.CreateGraph();
            previousFrame = frame;
            if (frame.Purpose == ViewportPurpose.Preview) previewGraph = previous;
            frame.Clear(previous, Vector4.One);
            return draw.Render(frame);
        }
        public void Dispose()
        {
            if (ReferenceEquals(previous, previewGraph)) previewGraph = null;
            draw.Dispose();
            previous?.Dispose();
            previousFrame = null;
        }
    }
    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.Register(ViewportPurpose.Preview, () => new Probe());
        pipelines.Register(ViewportPurpose.Game, () => new Probe());
    }
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
