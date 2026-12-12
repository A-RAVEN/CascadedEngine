using System;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

public sealed class MeshProject : IGameScript, IProjectRendering, Scripting.Managed.Editor.IMeshAuthoring
{
    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.Register(ViewportPurpose.Preview, () => new SceneRenderer());
        pipelines.Register(ViewportPurpose.Game, () => new SceneRenderer());
    }

    public void OnEngineReady() { }

    public MeshRenderer CreateMesh(string assetKey) =>
        MeshRenderer.FromMesh("Shaders/SceneColor", SceneValues.Vec(1, 1, 1), assetKey);

    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
