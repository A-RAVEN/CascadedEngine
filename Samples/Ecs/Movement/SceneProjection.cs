using Cascaded.Ecs;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;

namespace EcsGame;

/// <summary>Imports initial positions from one play copy and projects simulation positions back into it.</summary>
public sealed class SceneProjection
{
    private readonly World world;
    private readonly Dictionary<string, Entity> byId = new(StringComparer.Ordinal);

    public Scene Scene { get; }

    public SceneProjection(World world, Scene scene)
    {
        ArgumentNullException.ThrowIfNull(world);
        ArgumentNullException.ThrowIfNull(scene);
        this.world = world;
        Scene = scene;

        var ids = new HashSet<string>(StringComparer.Ordinal);
        foreach (var source in scene.Entities)
        {
            if (source?.Transform == null || string.IsNullOrEmpty(source.Id))
                throw new ArgumentException("Each scene entity needs a persistent ID and transform.", nameof(scene));
            if (!ids.Add(source.Id))
                throw new ArgumentException($"Duplicate scene entity ID '{source.Id}'.", nameof(scene));
        }

        foreach (var source in scene.Entities)
        {
            var entity = world.Create();
            var position = source.Transform.Position;
            world.Add(entity, new Position(position.x, position.y, position.z));
            byId.Add(source.Id, entity);
        }
    }

    public bool TryGetEntity(string? sceneId, out Entity entity)
    {
        if (sceneId != null && byId.TryGetValue(sceneId, out entity) && world.IsAlive(entity)) return true;
        entity = default;
        return false;
    }

    public void Apply()
    {
        foreach (var target in Scene.Entities)
        {
            if (target?.Transform == null || !TryGetEntity(target.Id, out var entity) ||
                !world.TryGet<Position>(entity, out var position)) continue;
            target.Transform.Position = SceneValues.Vec(position.X, position.Y, position.Z);
        }
    }

    /// <summary>
    /// Choose the persistent IDs whose positions the simulation owns. Reuse the
    /// selection after each commit and build a new one when ownership changes.
    /// </summary>
    public Selection Select(ReadOnlySpan<string> sceneIds) => new(this, sceneIds);

    public sealed class Selection
    {
        private readonly SceneProjection source;
        private readonly Dictionary<string, int> bySceneId;
        private readonly Entry[] entries;

        private struct Entry(string id, Entity entity)
        {
            internal readonly string Id = id;
            internal readonly Entity Entity = entity;
            internal int Index = -1;
        }

        internal Selection(SceneProjection source, ReadOnlySpan<string> ids)
        {
            this.source = source;
            bySceneId = new(ids.Length, StringComparer.Ordinal);
            entries = new Entry[ids.Length];
            for (int i = 0; i < ids.Length; ++i)
            {
                var id = ids[i];
                if (string.IsNullOrEmpty(id) || !source.TryGetEntity(id, out var entity) || !bySceneId.TryAdd(id, i))
                    throw new ArgumentException("Expected distinct IDs of imported live entities.", nameof(ids));
                entries[i] = new(id, entity);
            }
            if (entries.Length != 0) Reindex();
        }

        private void Reindex()
        {
            foreach (ref var entry in entries.AsSpan()) entry.Index = -1;
            var targets = source.Scene.Entities;
            for (int i = 0; i < targets.Count; ++i)
                if (targets[i]?.Id is string id && bySceneId.TryGetValue(id, out int slot))
                    entries[slot].Index = i;
        }

        /// <summary>Project current positions on the world owner. Unselected transforms stay untouched.</summary>
        public void Apply()
        {
            var world = source.world;
            if (world.IsDisposed) return;
            var targets = source.Scene.Entities;
            bool refreshed = false;
            foreach (ref readonly var entry in entries.AsSpan())
            {
                if (!world.IsAlive(entry.Entity) || !world.TryGet<Position>(entry.Entity, out var position)) continue;
                // Scripts can replace the list, an entity, or just its transform.
                // An index is only a hint. Never retain a target from a previous frame.
                if (!refreshed && ((uint)entry.Index >= (uint)targets.Count || targets[entry.Index]?.Id != entry.Id))
                {
                    Reindex();
                    refreshed = true;
                }
                if (entry.Index < 0 || targets[entry.Index].Transform is not { } transform) continue;
                transform.Position = SceneValues.Vec(position.X, position.Y, position.Z);
            }
        }
    }
}
