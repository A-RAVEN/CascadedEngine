using System;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using Scripting.Generated.Bindings.ResourceManagement;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using Handle = Cascaded.Ecs.Entity;

namespace Cascaded.Samples.Mesh3D;

internal sealed partial class MeshView
{
    private readonly List<string> hits = new();
    private static string current;
    private AssetHandle<StandardMaterial> original;
    private AssetScope observed;
    private AssetHandle<StandardMaterial> lastIvory;
    private bool detached;

    private void Inspect(Scene scene)
    {
        if (scene?.Name == "Empty")
        {
            var item = scene.Entities[0];
            if (!item.TryGetComponent<StandardSurface>(out var record) || !record.Material.IsEmpty)
                throw new Exception("null record lost");
        }
        if (scene?.Name == "Version")
        {
            var item = scene.Entities[0].Components.Single();
            if (item.Id != "mesh.standard" || item.Version != 2 || item.Data.GetProperty("Material").GetString() != "Models/Gold.mat")
                throw new Exception("opaque record lost");
        }
        if (Environment.GetEnvironmentVariable("CA_MAT_STALE") == "1")
        {
            if (assets == null || assets.TryResolve(lastIvory, out _)) throw new Exception("old Ivory still live");
            detached = true;
        }
    }

    private void Hit<T>(Handle entity, AssetHandle<T> handle, Scene scene, Geometry geometry) where T : ResourceBase
    {
        var source = scene.Entities[geometry.Index];
        if (!TryFind(source.Id, out var found) || found != entity) throw new Exception("mismatched material query");
        var key = (links[entity].Standard ?? links[entity].Foliage).Data.GetProperty("Material").GetString();
        if (!assets.Acquire<T>(key).Equals(handle)) throw new Exception("different material registration");
        hits.Add($"{source.Id}:{typeof(T).Name}:{key}");
        if (key == "Models/Ivory.mat")
        {
            var ivory = assets.Acquire<StandardMaterial>(key);
            if (detached)
            {
                if (assets.TryResolve(lastIvory, out _) || lastIvory.Equals(ivory)) throw new Exception("revived Ivory");
                Probe.Log("repaired " + Ticket);
                detached = false;
            }
            lastIvory = ivory;
        }
        if (key == "Models/Gold.mat")
        {
            original = assets.Acquire<StandardMaterial>(key);
            observed = assets;
        }
    }

    private void EndQuery()
    {
        current = Ticket + "|" + string.Join(";", hits);
        hits.Clear();
    }

    internal static void Drawn(ViewportPurpose purpose, string draws)
    {
        bool play = purpose == ViewportPurpose.Game;
        Environment.SetEnvironmentVariable(play ? "CA_GAME_HITS" : "CA_MAT_HITS", current);
        long revision = AssetDatabase.Current.ContentRevision("Models/Gold.mat");
        if (Environment.GetEnvironmentVariable("CA_MAT_STALE") == "1") Probe.Log($"stale\t{current}\t{draws}");
        Probe.Log($"frame\t{ViewVersion.Name}\t{purpose}\t{revision}\t{current}\t{draws}");
    }

    internal void CheckOldHandle()
    {
        if (observed == null) return;
        if (observed.TryResolve(original, out _)) throw new Exception("retired handle survived");
        Probe.Log("expired " + Ticket);
    }

    internal void PlayMaterial(Scene copy)
    {
        if (!TryFind(copy.Entities[0].Id, out var first) || !TryFind(copy.Entities[1].Id, out var second))
            throw new Exception("missing playable surfaces");
        var left = World.Get<AssetHandle<StandardMaterial>>(first);
        var right = World.Get<AssetHandle<StandardMaterial>>(second);
        var value = Resolve(left);
        if (!left.Equals(right) || !ReferenceEquals(value, Resolve(right)) ||
            !assets.TryResolve(left, out var live) || ReferenceEquals(value, live) || live.Albedo != new Vector4(1,0,1,1))
            throw new Exception("play asset crossed the edit boundary");
        if (Environment.GetEnvironmentVariable("CA_MAT_MUTATE") == "1")
            value.Albedo = new(0,1,1,1);
        if (Resolve(right).Albedo != value.Albedo || live.Albedo != new Vector4(1,0,1,1))
            throw new Exception("play write escaped");
        Environment.SetEnvironmentVariable("CA_VIEW_SESSION", Ticket);
    }
}
