using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

public sealed partial class MeshProject : IGameScript, IProjectRendering, Scripting.Managed.Editor.IMeshAuthoring
{
    partial void SelectViews(ref MeshQuery previewQuery, ref MeshQuery gameQuery);
    partial void Simulate(GameUpdateContext update);

    public void RegisterPipelines(RenderPipelines pipelines)
    {
        MeshQuery preview = null, game = null;
        SelectViews(ref preview, ref game);
        pipelines.RegisterGraph(ViewportPurpose.Preview, () => new SceneRenderer(preview));
        pipelines.RegisterGraph(ViewportPurpose.Game, () => new SceneRenderer(game));
    }

    public void OnEngineReady() { }

    public MeshRenderer CreateMesh(string assetKey) =>
        MeshRenderer.FromMesh("Shaders/SceneColor", SceneValues.Vec(1, 1, 1), assetKey);

    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) => Simulate(update);
}
