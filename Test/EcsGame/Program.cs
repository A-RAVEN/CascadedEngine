using System.Text.Json;
using Cascaded.Ecs;
using EcsGame;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;
using SceneEntity = Scripting.Managed.Scene.Entity;

const string MovingId = "24cac8a7-301a-4b40-9317-a52120fc5556";
const string StationaryId = "30c1985b-6ad1-440a-ae43-5645cfa363ee";

CheckMovement();
CheckProjection();
CheckSessions();
Console.WriteLine("ECS_GAME_TESTS PASS");

static void CheckMovement()
{
    using var world = new World();
    var mover = world.Create();
    var stationary = world.Create();
    var velocityOnly = world.Create();
    world.Add(mover, new Position(1, 0, 0));
    world.Add(mover, default(Velocity));
    world.Add(stationary, new Position(-1, 0, 0));
    world.Add(velocityOnly, new Velocity(9, 9, 9));

    var movement = new MovementSystem(world);
    var velocity = new Velocity(2, -4, 6);
    world.Set(mover, velocity);
    movement.Step(0.5f);
    Check(world.Get<Position>(mover) == new Position(2, -2, 3), "script reads batch movement from the same position component");
    Check(world.Get<Velocity>(mover) == velocity, "movement preserves velocity");
    Check(world.Get<Position>(stationary) == new Position(-1, 0, 0), "position alone does not match");
    Check(!world.Has<Position>(velocityOnly) && world.Get<Velocity>(velocityOnly) == new Velocity(9, 9, 9),
        "velocity alone does not match");

    world.Remove<Velocity>(mover);
    movement.Step(0.5f);
    Check(world.Get<Position>(mover) == new Position(2, -2, 3), "removing velocity excludes the entity from later steps");
}

static void CheckProjection()
{
    var document = LoadDocument();
    byte[] saved = SceneCodec.Encode(document);
    var copy = SceneCodec.Decode(saved, "play copy");
    Check(Find(copy, MovingId).Name == Find(copy, StationaryId).Name, "fixture entities have identical names");
    copy.Entities.Reverse();

    using var world = new World();
    var projection = new SceneProjection(world, copy);
    Check(projection.TryGetEntity(MovingId, out var mover), "moving UUID mapped");
    Check(projection.TryGetEntity(StationaryId, out var stationary), "stationary UUID mapped");
    Check(stationary.Slot < mover.Slot, "runtime created stationary before moving even though the document stored moving first");

    world.Add(mover, new Velocity(2, 0, 0));
    new MovementSystem(world).Step(0.5f);
    copy.Entities.Reverse();
    projection.Apply();
    Check(Find(copy, MovingId).Transform.Position.x == 2, "projection follows UUID after list reordering");
    Check(Find(copy, StationaryId).Transform.Position.x == -1, "the other entity with the same name stays in place");
    Check(saved.SequenceEqual(SceneCodec.Encode(document)), "the editor document still saves as its original bytes");

    var expected = SceneCodec.Decode(saved, "expected play copy");
    Find(expected, MovingId).Transform.Position = SceneValues.Vec(2, 0, 0);
    byte[] projected = SceneCodec.Encode(copy);
    Check(projected.SequenceEqual(SceneCodec.Encode(expected)), "the projected copy saves with only the position adjusted");
    using var json = JsonDocument.Parse(projected);
    Check(json.RootElement.GetProperty("formatVersion").GetInt32() == 1, "the scene format version remains 1");
    foreach (var entity in json.RootElement.GetProperty("scene").GetProperty("entities").EnumerateArray())
        Check(entity.EnumerateObject().Select(field => field.Name).SequenceEqual(new[] { "id", "name", "transform", "meshRenderer" }),
            "the scene records only the existing persistent entity fields");
}

static void CheckSessions()
{
    var script = new Game();
    var plan = new GameModules();
    script.RegisterModules(plan);
    int creations = 0;
    plan.Add<SessionWitness, World>(_ =>
    {
        ++creations;
        return new SessionWitness();
    });
    plan.Seal();

    var desktop = new GameSession();
    var idleUpdate = desktop.BeginUpdate(0.5);
    script.OnEngineReady();
    script.OnStart();
    script.OnUpdate(idleUpdate);
    Check(!idleUpdate.Modules.TryGet<World>(out _) && creations == 0, "idle updates do not create a world");

    var document = LoadDocument();
    var first = PlayRound(script, plan, document);
    Check(first.World.IsDisposed && !first.World.IsAlive(first.Entity), "the first session invalidates its old handle");
    script.OnUpdate(desktop.BeginUpdate(0.5));
    Check(creations == 1, "idle between sessions creates no world");

    var second = PlayRound(script, plan, document, first.Entity);
    Check(!ReferenceEquals(first.World, second.World) && first.Entity.Slot == second.Entity.Slot && creations == 2,
        "each session creates one world, including when slots repeat");
    Check(second.World.IsDisposed && !second.World.IsAlive(second.Entity), "the second session disposes its own world");
    Check(Find(document, MovingId).Transform.Position.x == 1, "both sessions leave the edited position intact");
    plan.Retire();
}

static (World World, Entity Entity) PlayRound(Game script, GameModules plan, Scene document, Entity? previous = null)
{
    var copy = SceneCodec.Decode(SceneCodec.Encode(document), "play copy");
    var session = new GameSession();
    SceneRuntime.Register(copy);
    try
    {
        session.StartModules(plan);
        var start = session.BeginUpdate(0) with { Play = session.Lifetime };
        var world = start.Modules.Get<World>();
        script.OnUpdate(start);
        Check(Find(copy, MovingId).Transform.Position.x == 1, "the session starts from the editor position");
        var mover = MovingEntity(world);
        if (previous is Entity previousEntity)
            Check(!world.IsAlive(previousEntity), "the new world rejects the previous handle while it is active");

        session.StartModules(plan);
        var step = session.BeginUpdate(0.5) with { Play = session.Lifetime };
        Check(ReferenceEquals(world, step.Modules.Get<World>()), "the same session keeps its original module");
        script.OnUpdate(step);
        Check(MovingEntity(world) == mover && world.Get<Position>(mover) == new Position(2, 0, 0),
            "successive updates use the same entity and execute one movement step");
        Check(Find(copy, MovingId).Transform.Position.x == 2 &&
              Find(copy, StationaryId).Transform.Position.x == -1, "only the play copy receives the movement result");
        return (world, mover);
    }
    finally
    {
        SceneRuntime.Unregister(copy);
        session.Lifetime.Finish();
    }
}

static Entity MovingEntity(World world)
{
    Entity mover = default;
    int matches = 0;
    world.Read<Position, Velocity>((Entity entity, in Position _, in Velocity velocity) =>
    {
        Check(velocity == new Velocity(2, 0, 0), "the sample assigns its configured velocity");
        mover = entity;
        ++matches;
    });
    Check(matches == 1, "the play world has one mover");
    return mover;
}

static Scene LoadDocument() => SceneCodec.Load(Path.Combine(AppContext.BaseDirectory, "Movement.scene"));
static SceneEntity Find(Scene scene, string id) => scene.Entities.Single(entity => entity.Id == id);

static void Check(bool condition, string details)
{
    if (!condition) throw new InvalidOperationException(details);
}

sealed class SessionWitness;
