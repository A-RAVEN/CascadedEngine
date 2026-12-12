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
}
