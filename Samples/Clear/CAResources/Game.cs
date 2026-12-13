using Scripting.Generated.Graph;
using Scripting.Managed;

public sealed class Game : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.RegisterGraph(ViewportPurpose.Preview, () => new ClearPipeline());
        pipelines.RegisterGraph(ViewportPurpose.Game, () => new ClearPipeline());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

public sealed class ClearPipeline : IViewportPipeline
{
    public bool Render(ViewportFrame frame)
    {
        var blue = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0, 0, 1, 1));
        frame.Graph.Rast(RenderPass.New(frame.Color, blue));
        return true;
    }

    public void Dispose() { }
}
