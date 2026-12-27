using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

public sealed partial class MeshProject : IGameScript, IProjectRendering, IProjectSceneComponents, Scripting.Managed.Editor.IMeshAuthoring
{
    partial void SelectViews(ref MeshQuery previewQuery, ref MeshQuery gameQuery);
    partial void Simulate(GameUpdateContext update);
    partial void RegisterExtraSceneComponents(SceneComponentRegistry registry);

    public void RegisterSceneComponents(SceneComponentRegistry registry)
    {
        if (registry.Find(TransformParent.ComponentId) == null)
            global::Cascaded.Generated.GameScripts.SceneComponents.Register(registry);
        RegisterExtraSceneComponents(registry);
    }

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
