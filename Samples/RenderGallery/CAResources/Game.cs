using System;
using Scripting.Managed;

namespace Gallery;

public sealed class Game : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.RegisterGraph(ViewportPurpose.Game, Create);
        pipelines.RegisterGraph(ViewportPurpose.Preview, Create);
    }

    private static IViewportPipeline Create() =>
        Environment.GetEnvironmentVariable("CASCADED_GALLERY_EXAMPLE") switch
        {
            "texture" => new TextureExample(),
            "material" => new MaterialExample(),
            null or "triangle" => new TriangleExample(),
            var name => throw new ArgumentException($"Unknown gallery example: {name}")
        };

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
