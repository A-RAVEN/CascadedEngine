using Cascaded.Ecs;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace EcsGame;

public sealed class Game : IGameScript, IProjectModules
{
    private const string MovingEntityId = "24cac8a7-301a-4b40-9317-a52120fc5556";

    public void RegisterModules(GameModules modules)
    {
        modules.Add<World>(() => new World());
        modules.Add<MovementSystem, World>(world => new MovementSystem(world));
        modules.Add<PlayMovement, World, MovementSystem>((world, movement) => new PlayMovement(world, movement));
    }

    public void OnEngineReady() { }
    public void OnStart() { }

    public void OnUpdate(GameUpdateContext update)
    {
        if (update.Play == null || !update.Modules.TryGet<PlayMovement>(out var simulation) ||
            SceneRuntime.Active is not Scene scene) return;
        simulation.Update(scene, (float)update.DeltaSeconds);
    }

    private sealed class PlayMovement(World world, MovementSystem movement)
    {
        private SceneProjection? projection;

        public void Update(Scene scene, float deltaSeconds)
        {
            if (projection == null)
            {
                projection = new SceneProjection(world, scene);
                if (projection.TryGetEntity(MovingEntityId, out var entity))
                    world.Add(entity, new Velocity(2, 0, 0));
            }

            if (projection.Scene != scene) return;
            movement.Step(deltaSeconds);
            projection.Apply();
        }
    }
}
