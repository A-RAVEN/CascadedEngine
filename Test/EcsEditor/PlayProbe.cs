using System;
using System.IO;
using Cascaded.Ecs;
using EcsGame;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;

// GameScriptVersion orders entry points by full name. Observe the same update
// before EcsGame.Game imports the scene and after it projects the result.
public sealed class A00_EcsProbe : IGameScript, IDisposable
{
    internal const string Mover = "24cac8a7-301a-4b40-9317-a52120fc5556";
    private World active;
    private Entity previous;
    private bool hasPrevious;

    internal static void Record(string action) =>
        File.AppendAllText(Path.ChangeExtension(Environment.GetEnvironmentVariable("CASCADED_GAME_MODULE_READINGS"),
            ".ecs"), $"{FixtureVersion.Name} {action}\n");

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update)
    {
        if (update.Play == null)
        {
            if (update.Modules.TryGet<World>(out _)) throw new Exception("World leaked into idle update");
            Dispose();
            return;
        }
        var world = update.Modules.Get<World>();
        if (active == world) return;
        Dispose();
        if (hasPrevious && world.IsAlive(previous)) throw new Exception("Old handle accepted in new world");
        var mover = SceneRuntime.Active.Entities.Find(e => e.Id == Mover);
        if (mover.Transform.Position.x != 1 || world.Count<Position>() != 0)
            throw new Exception("Play did not start from the original scene and empty world");
        active = world;
        Record("start");
    }

    public void Dispose()
    {
        if (active == null) return;
        if (!active.IsDisposed) throw new Exception("World outlived play");
        previous = ZZZ_EcsProbe.LastMover;
        hasPrevious = true;
        if (active.IsAlive(previous)) throw new Exception("Retired world still accepts handle");
        active = null;
        Record("disposed");
    }
}

public sealed class ZZZ_EcsProbe : IGameScript
{
    internal static Entity LastMover;
    private World reported;
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update)
    {
        if (update.Play == null) return;
        var world = update.Modules.Get<World>();
        if (reported == world) return;
        var scene = SceneRuntime.Active;
        float x = scene.Entities.Find(e => e.Id == A00_EcsProbe.Mover).Transform.Position.x;
        if (x == 1) return;
        int matches = 0;
        world.Read<Position, Velocity>((Entity id, in Position p, in Velocity v) =>
        {
            if (p.X != x || !(x > 1) || v.X != 2) throw new Exception("Scene and movement disagree");
            LastMover = id;
            matches++;
        });
        if (matches != 1 || scene.Entities.Find(e => e.Id != A00_EcsProbe.Mover).Transform.Position.x != -1)
            throw new Exception("Wrong entity moved");
        reported = world;
        A00_EcsProbe.Record("moved");
    }
}
