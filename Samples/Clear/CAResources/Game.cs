using System;
using System.Numerics;
using Scripting.Managed;

public sealed class Game : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.Register(ViewportPurpose.Preview, () => new ClearPipeline());
        pipelines.Register(ViewportPurpose.Game, () => new ClearPipeline());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

public sealed class ClearPipeline : IViewportPipeline
{
    public bool Render(ViewportFrame frame)
    {
        var device = ScriptRenderBackend.Current;
        using var graph = device.CreateGraph()
            ?? throw new InvalidOperationException(device.GetLastError());
        frame.Clear(graph, new Vector4(0, 0, 1, 1));
        if (device.SubmitGraph(graph) != 0)
            throw new InvalidOperationException(device.GetLastError());
        return true;
    }

    public void Dispose() { }
}
