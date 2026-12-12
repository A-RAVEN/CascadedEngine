using Scripting.Managed;

public sealed class Game : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines registrations)
    {
        registrations.Register(ViewportPurpose.Preview, () => new TwoPass());
        registrations.Register(ViewportPurpose.Game, () => new TwoPass());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
