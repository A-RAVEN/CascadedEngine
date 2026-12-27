using System;
using System.Collections.Generic;
using System.Numerics;
using System.Linq;
using Cascaded.Ecs;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Handle = Cascaded.Ecs.Entity;

namespace Cascaded.Samples.Mesh3D;

[SceneComponent("mesh.tint")]
public struct Tint
{
    public Vector3 Color = Vector3.One;
    public Tint() { }
}

internal readonly record struct Pose(Matrix4x4 Model);
internal readonly record struct Geometry(int Index, Vector3 Color);

// The index points into this call's detached snapshot. No scene or viewport object survives the query.
internal sealed partial class MeshView : IDisposable
{
    private readonly Dictionary<string, Handle> entities = new(StringComparer.Ordinal);
    private readonly HashSet<string> seen = new(StringComparer.Ordinal);
    private readonly List<string> removed = new();
    internal World World { get; } = new();
    private int? document;

    internal bool TryFind(string id, out Handle entity) => entities.TryGetValue(id, out entity);

    private void Put<T>(Handle entity, T value) where T : unmanaged
    {
        if (!World.TryGet<T>(entity, out var existing)) World.Add(entity, value);
        else if (!EqualityComparer<T>.Default.Equals(existing, value)) World.Set(entity, value);
    }

    internal void Sync(Scene scene, int generation)
    {
        ObjectDisposedException.ThrowIf(World.IsDisposed, this);
        if (document != generation)
        {
            foreach (var old in entities.Values) World.Destroy(old);
            entities.Clear();
            ReleaseAssets();
            document = generation;
        }
        seen.Clear();
        var hierarchy = SceneTransformHierarchy.Solve(scene);
        for (int i = 0; i < (scene?.Entities.Count ?? 0); ++i)
        {
            var source = scene.Entities[i];
            if (string.IsNullOrEmpty(source?.Id) || !seen.Add(source.Id))
                throw new SceneRenderException($"Invalid or duplicate scene identity '{source?.Id}'");
            if (!entities.TryGetValue(source.Id, out var entity))
                entities.Add(source.Id, entity = World.Create());
            var worldMatrix = hierarchy.TryGetWorldMatrix(source.Id, out var solved)
                ? solved
                : SceneView.Model(source.Transform ?? Transform.Identity());
            Put(entity, new Pose(worldMatrix));
            if (source.MeshRenderer is MeshRenderer mesh)
                Put(entity, new Geometry(i, SceneView.Vector(mesh.Color)));
            else if (World.Has<Geometry>(entity)) World.Remove<Geometry>(entity);
            SyncSurface(scene, source, entity);
            if (source.TryGetComponent<Tint>(out var tint)) Put(entity, tint);
            else if (World.Has<Tint>(entity)) World.Remove<Tint>(entity);
        }
        removed.Clear();
        foreach (string id in entities.Keys)
            if (!seen.Contains(id)) removed.Add(id);
        foreach (string id in removed)
            if (entities.Remove(id, out var stale)) { links.Remove(stale); World.Destroy(stale); }
    }

    internal IEnumerable<MeshItem> Read(Scene scene, int generation)
    {
        Sync(scene, generation);
        // The dense pools can swap rows on deletion. Preserve scene order for equal-depth draws.
        var result = new MeshItem[scene?.Entities.Count ?? 0];
        Collect(scene, result);
        return result.Where(item => item.Source != null);
    }

    public void Dispose()
    {
        ReleaseAssets();
        World.Dispose();
        entities.Clear();
        removed.Clear();
        seen.Clear();
    }
}

public sealed partial class MeshProject : IProjectModules, IProjectScenePreview, IDisposable
{
    private readonly MeshView preview = new();
    private readonly MeshView game = new();
    private PlayMeshes playing;

    partial void RegisterExtraSceneComponents(SceneComponentRegistry registry)
    {
        registry.ExclusiveReferences("材质", registry.Reference<StandardSurface, StandardMaterial>("标准"),
            registry.Reference<FoliageSurface, FoliageMaterial>("植被"));
    }

    public void PreparePreview(Scene snapshot, int documentGeneration) =>
        preview.Sync(snapshot, documentGeneration);

    partial void SelectViews(ref MeshQuery previewQuery, ref MeshQuery gameQuery)
    {
        previewQuery = preview.Read;
        gameQuery = (snapshot, generation) => playing != null
            ? playing.View.Read(snapshot, 0)
            : game.Read(snapshot, generation);
    }

    public void RegisterModules(GameModules modules) => modules.Add(() => new PlayMeshes(this));

    partial void Simulate(GameUpdateContext update)
    {
        if (update.Play == null || SceneRuntime.Active is not Scene scene) return;
        playing = update.Modules.Get<PlayMeshes>();
        playing.View.Sync(scene, 0);
    }

    internal sealed class PlayMeshes(MeshProject owner) : IDisposable
    {
        internal MeshView View { get; } = new(isolated: true);
        public void Dispose()
        {
            if (owner.playing == this) owner.playing = null;
            View.Dispose();
        }
    }

    public void Dispose()
    {
        preview.Dispose();
        game.Dispose();
    }
}
