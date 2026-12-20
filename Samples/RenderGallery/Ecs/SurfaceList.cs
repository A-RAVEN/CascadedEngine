using System.Collections.Generic;
using System.Numerics;
using Cascaded.Ecs;
using Scripting.Managed.Assets;
using Standard = Scripting.Managed.Assets.AssetHandle<Gallery.StandardMaterial>;
using Foliage = Scripting.Managed.Assets.AssetHandle<Gallery.FoliageMaterial>;

namespace Gallery;

[AssetType("gallery.standard")]
public sealed partial class StandardMaterial { public float Red, Green, Blue; }

[AssetType("gallery.foliage")]
public sealed partial class FoliageMaterial { public float Red, Green, Blue; }

internal readonly record struct Pose(float X, float Y);
internal readonly record struct Geometry(int Key);
internal readonly record struct FlatColor(Vector3 Color);
internal readonly record struct Tint(Vector3 Color);
internal readonly record struct Hidden;
internal readonly record struct Outline;

internal readonly record struct SurfaceDraw(int Key, Pose Position, Vector3 Color);

internal sealed class SurfaceList
{
    internal readonly List<SurfaceDraw> Draws = new();
    internal readonly List<int> Outlines = new();
    internal readonly List<string> Errors = new();

    // The two asset types intentionally have identical fields. The project assigns their meaning.
    internal static SurfaceList Collect(World world, AssetScope assets, System.Action<string, int> onMatch = null)
    {
        var result = new SurfaceList();
        void Add(Entity entity, Pose pose, int key, Vector3 color)
        {
            if (world.TryGet<Tint>(entity, out var tint)) color = tint.Color;
            result.Draws.Add(new(key, pose, color));
        }

        world.Read<Pose, Geometry, Standard>((Entity e, in Pose pose, in Geometry mesh, in Standard handle) =>
        {
            onMatch?.Invoke("standard", mesh.Key);
            if (world.Has<Hidden>(e)) return;
            if (world.Has<Foliage>(e) || world.Has<FlatColor>(e))
                result.Errors.Add($"conflict:{mesh.Key}");
            else if (!assets.TryResolve(handle, out var value))
                result.Errors.Add($"stale-standard:{mesh.Key}");
            else
                Add(e, pose, mesh.Key, new(value.Red, value.Green, value.Blue));
        });
        world.Read<Pose, Geometry, Foliage>((Entity e, in Pose pose, in Geometry mesh, in Foliage handle) =>
        {
            onMatch?.Invoke("foliage", mesh.Key);
            if (world.Has<Hidden>(e) || world.Has<Standard>(e)) return;
            if (world.Has<FlatColor>(e))
                result.Errors.Add($"conflict:{mesh.Key}");
            else if (!assets.TryResolve(handle, out var value))
                result.Errors.Add($"stale-foliage:{mesh.Key}");
            else
                Add(e, pose, mesh.Key, new(value.Blue, value.Red, value.Green));
        });
        world.Read<Pose, Geometry, FlatColor>((Entity e, in Pose pose, in Geometry mesh, in FlatColor flat) =>
        {
            onMatch?.Invoke("inline", mesh.Key);
            if (!world.Has<Hidden>(e) && !world.Has<Standard>(e) && !world.Has<Foliage>(e))
                Add(e, pose, mesh.Key, flat.Color);
        });
        world.Read<Pose, Geometry, Outline>((Entity e, in Pose _, in Geometry mesh, in Outline tag) =>
        {
            if (!world.Has<Hidden>(e)) result.Outlines.Add(mesh.Key);
        });
        return result;
    }
}
