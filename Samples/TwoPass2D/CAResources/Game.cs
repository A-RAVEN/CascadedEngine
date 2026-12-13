using Scripting.Managed;

public sealed class Game : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines registrations)
    {
        registrations.RegisterGraph(ViewportPurpose.Preview, () => new TwoPass());
        registrations.RegisterGraph(ViewportPurpose.Game, () => new TwoPass());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
