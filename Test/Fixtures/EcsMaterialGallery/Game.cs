using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Numerics;
using Cascaded.Ecs;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Standard = Scripting.Managed.Assets.AssetHandle<Gallery.StandardMaterial>;
using Foliage = Scripting.Managed.Assets.AssetHandle<Gallery.FoliageMaterial>;

namespace Gallery;

public sealed class Game : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.RegisterGraph(ViewportPurpose.Game, () => new GalleryView());
        pipelines.RegisterGraph(ViewportPurpose.Preview, () => new GalleryView());
    }
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

internal sealed class GalleryView : IViewportPipeline
{
    private readonly World world = new();
    private readonly AssetDatabase db = AssetDatabase.Current;
    private readonly AssetScope assets;
    private readonly List<int> creation = new();
    private readonly Entity[] objects = new Entity[10];
    private readonly StandardMaterial shared;
    private readonly Standard standard;
    private readonly Foliage foliage;
    private readonly string a = Guid.NewGuid().ToString("N") + ".mat";
    private readonly string b = Guid.NewGuid().ToString("N") + ".mat";

    public GalleryView()
    {
        assets = db.OpenScope();
        shared = (StandardMaterial)db.Create("gallery.standard", a);
        shared.Red = 1;
        ((FoliageMaterial)db.Create("gallery.foliage", b)).Red = 1;
        standard = assets.Acquire<StandardMaterial>(a);
        foliage = assets.Acquire<FoliageMaterial>(b);
        var keys = Enumerable.Range(1, 9);
        if (Environment.GetEnvironmentVariable("CASCADED_GALLERY_ORDER") == "reverse") keys = keys.Reverse();
        foreach (int key in keys)
        {
            var e = objects[key] = world.Create();
            creation.Add(key);
            if (key != 6) world.Add(e, new Pose(-.75f + ((key - 1) % 4) * .5f, key > 4 ? .6f : 0));
            if (key != 7) world.Add(e, new Geometry(key));
            if (key is 1 or 2 or 5 or 6 or 7 or 9) world.Add(e, standard);
            if (key is 3 or 9) world.Add(e, foliage);
            if (key == 4) world.Add(e, new FlatColor(new(1, 1, 0)));
            if (key == 5) world.Add(e, new Hidden());
            if (key is 2 or 3 or 5) world.Add(e, new Outline());
        }
    }

    public bool Render(ViewportFrame frame)
    {
        string state = Environment.GetEnvironmentVariable("CASCADED_GALLERY_STATE");
        switch (state)
        {
            case "swap":
                world.Remove<Standard>(objects[1]);
                world.Add(objects[1], foliage);
                break;
            case "mark": world.Add(objects[1], new Outline()); break;
            case "unmark": world.Remove<Outline>(objects[1]); break;
            case "reset":
                world.Remove<Foliage>(objects[1]);
                world.Add(objects[1], standard);
                break;
            case "shared": shared.Red = 0; shared.Blue = 1; break;
            case "tint": world.Add(objects[2], new Tint(Vector3.UnitX)); break;
            case "clear": world.Remove<Tint>(objects[2]); break;
            case "stale":
                world.Add(objects[3], new Tint(Vector3.UnitX));
                if (!assets.TryResolve(foliage, out _) || !db.Registry.ReleaseResource(b))
                    throw new InvalidOperationException("Missing original foliage");
                var replacement = (FoliageMaterial)db.Create("gallery.foliage", b);
                replacement.Blue = 1;
                if (!assets.TryResolve(assets.Acquire<FoliageMaterial>(b), out var current) ||
                    !ReferenceEquals(replacement, current) || assets.TryResolve(foliage, out _))
                    throw new InvalidOperationException("Wrong replacement");
                break;
        }
        var matches = new List<string>();
        var surfaces = SurfaceList.Collect(world, assets, (kind, key) => matches.Add($"{kind}:{key}"));
        SurfacePass.Record(frame, surfaces);
        string row = string.Join("|", state, string.Join(",", creation), objects[1].Slot, string.Join(",", matches),
            string.Join(",", surfaces.Draws.Select(item => item.Key)), string.Join(",", surfaces.Outlines),
            string.Join(",", surfaces.Errors), FormattableString.Invariant($"{shared.Red},{shared.Green},{shared.Blue}"));
        File.AppendAllText("ecs.txt", row + "\n");
        return true;
    }

    public void Dispose()
    {
        world.Dispose();
        assets.Dispose();
        db.Registry.ReleaseResource(a);
        db.Registry.ReleaseResource(b);
    }
}
