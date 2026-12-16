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
CheckSelectiveProjection();
CheckSelectionArguments();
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

static void CheckSelectiveProjection()
{
    var document = LoadDocument();
    byte[] saved = SceneCodec.Encode(document);
    var copy = SceneCodec.Decode(saved, "selective play copy");
    var moving = Find(copy, MovingId);
    var stationary = Find(copy, StationaryId);
    var sibling = copy.AddEntity(moving.Name);
    using var world = new World();
    var projection = new SceneProjection(world, copy);
    Check(projection.TryGetEntity(MovingId, out var mover), "the selected mover is mapped");
    Check(projection.TryGetEntity(StationaryId, out var still), "the unselected entity is mapped");
    Check(projection.TryGetEntity(sibling.Id, out var other), "the selected sibling is mapped");

    string[] ids = [MovingId, sibling.Id];
    var selection = projection.Select(ids);
    ids[0] = StationaryId;
    ids[1] = StationaryId;
    var stationaryEdit = new Position(81, 82, 83);
    stationary.Transform.Position = SceneValues.Vec(stationaryEdit.X, stationaryEdit.Y, stationaryEdit.Z);
    world.Set(still, new Position(-10, -20, -30));
    world.Set(mover, new Position(4, 5, 6));
    var newest = new Position(7, 8, 9);
    world.Set(mover, newest);
    world.Set(other, new Position(10, 11, 12));
    moving.Transform.Position = SceneValues.Vec(99, 98, 97);
    moving.Transform.Rotation = SceneValues.Vec(1, 2, 3);
    moving.Transform.Scale = SceneValues.Vec(2, 3, 4);
    var originalMesh = moving.MeshRenderer;

    ApplySelection();
    CheckPosition(moving.Transform, newest, "a reused selection sees the latest committed position");
    CheckPosition(stationary.Transform, stationaryEdit, "the selection copied the caller's IDs and kept an unselected edit");
    CheckPosition(sibling.Transform, new Position(10, 11, 12), "the other copied ID remained selected");
    Check(moving.Transform.Rotation.Equals(SceneValues.Vec(1, 2, 3)) && moving.Transform.Scale.Equals(SceneValues.Vec(2, 3, 4)) &&
        ReferenceEquals(moving.MeshRenderer, originalMesh), "selection writes only position");

    var detachedTransform = moving.Transform;
    moving.Transform = Transform.Identity();
    var afterTransform = new Position(13, 14, 15);
    world.Set(mover, afterTransform);
    ApplySelection();
    CheckPosition(detachedTransform, newest, "an old transform is never updated after replacement");
    CheckPosition(moving.Transform, afterTransform, "the current transform is resolved even when its list index is unchanged");

    var replacement = new SceneEntity { Id = MovingId, Name = moving.Name, Transform = Transform.Identity() };
    copy.Entities[copy.Entities.IndexOf(moving)] = replacement;
    var afterReplacement = new Position(16, 17, 18);
    world.Set(mover, afterReplacement);
    ApplySelection();
    CheckPosition(replacement.Transform, afterReplacement, "replacing the entity at the same index preserves UUID selection");
    CheckPosition(moving.Transform, afterTransform, "the detached scene entity does not receive new positions");
    copy.Entities.Reverse();
    var afterListChange = new Position(17, 18, 19);
    world.Set(mover, afterListChange);
    ApplySelection();
    CheckPosition(replacement.Transform, afterListChange, "selection follows its UUID after an in-place reorder");

    var detachedSibling = sibling;
    sibling = new SceneEntity { Id = detachedSibling.Id, Name = detachedSibling.Name, Transform = Transform.Identity() };
    copy.Entities = [stationary, sibling, replacement];
    world.Set(other, new Position(23, 24, 25));
    ApplySelection();
    CheckPosition(sibling.Transform, new Position(23, 24, 25), "selection reads the current scene list after it is replaced");
    CheckPosition(detachedSibling.Transform, new Position(10, 11, 12), "the old scene list and its objects are left unchanged");

    replacement.Id = Guid.NewGuid().ToString("D");
    var afterRename = new Position(19, 20, 21);
    world.Set(mover, afterRename);
    world.Set(other, new Position(25, 26, 27));
    ApplySelection();
    CheckPosition(replacement.Transform, afterListChange, "changing a target's UUID invalidates its cached slot");
    CheckPosition(sibling.Transform, new Position(25, 26, 27), "a changed UUID does not block another selected entity");
    var current = new SceneEntity { Id = MovingId, Name = replacement.Name, Transform = Transform.Identity() };
    copy.Entities.Insert(0, current);
    ApplySelection();
    CheckPosition(current.Transform, afterRename, "a current entity with the original UUID can resume projection");
    CheckPosition(replacement.Transform, afterListChange, "the renamed object stays detached from the selected UUID");

    copy.Entities.Remove(current);
    var afterRemoval = new Position(22, 23, 24);
    world.Set(mover, afterRemoval);
    ApplySelection();
    CheckPosition(current.Transform, afterRename, "removing the selected target does not write to the old object");
    copy.Entities.Add(current);
    ApplySelection();
    CheckPosition(current.Transform, afterRemoval, "a removed UUID is found again after reinsertion");

    var beforeNull = current.Transform;
    current.Transform = null!;
    world.Set(mover, new Position(28, 29, 30));
    world.Set(other, new Position(31, 32, 33));
    ApplySelection();
    Check(current.Transform == null, "a null transform is skipped");
    CheckPosition(beforeNull, afterRemoval, "a null current transform does not write the old one");
    CheckPosition(sibling.Transform, new Position(31, 32, 33), "a null transform does not block the valid sibling");
    current.Transform = beforeNull;

    world.Remove<Position>(mover);
    ApplySelection();
    CheckPosition(current.Transform, afterRemoval, "a missing position leaves the selected transform unchanged");
    var restored = new Position(37, 38, 39);
    world.Add(mover, restored);
    ApplySelection();
    CheckPosition(current.Transform, restored, "restoring Position enables the existing selection again");

    world.Destroy(mover);
    ApplySelection();
    CheckPosition(current.Transform, restored, "a destroyed ECS entity is skipped");
    var reused = world.Create();
    world.Add(reused, new Position(40, 41, 42));
    Check(reused.Slot == mover.Slot && reused != mover, "the fixture reused the ECS slot with a new generation");
    world.Set(other, new Position(43, 44, 45));
    ApplySelection();
    CheckPosition(current.Transform, restored, "a reused ECS slot cannot write through a stale selection");
    CheckPosition(sibling.Transform, new Position(43, 44, 45), "a stale generation does not block a valid sibling");

    world.Dispose();
    sibling.Transform.Position = SceneValues.Vec(51, 52, 53);
    ApplySelection();
    CheckPosition(sibling.Transform, new Position(51, 52, 53), "applying a selection after disposal leaves the scene unchanged");
    CheckPosition(stationary.Transform, stationaryEdit, "the unselected scene edit survives every apply");
    Check(saved.SequenceEqual(SceneCodec.Encode(document)), "selective projection leaves the source document unchanged");

    void ApplySelection()
    {
        ulong revision = world.Revision;
        selection.Apply();
        Check(world.Revision == revision, "selective projection does not mutate the ECS world");
    }
}

static void CheckSelectionArguments()
{
    using var world = new World();
    var scene = LoadDocument();
    var projection = new SceneProjection(world, scene);
    Check(projection.TryGetEntity(MovingId, out var mover), "the empty-selection fixture maps the mover");
    world.Set(mover, new Position(99, 0, 0));
    ulong revision = world.Revision;
    byte[] before = SceneCodec.Encode(scene);
    projection.Select([]).Apply();

    Reject(projection, [MovingId, MovingId], "duplicate UUID");
    Reject(projection, [MovingId, "709917f7-3e70-42e6-b8fb-1203704930fb"], "unknown UUID");
    Reject(projection, [MovingId, null!], "null ID");
    Reject(projection, [MovingId, ""], "empty ID");
    Reject(projection, [MovingId, " "], "whitespace ID");
    Check(world.Revision == revision && before.SequenceEqual(SceneCodec.Encode(scene)),
        "empty selection and rejected setups leave the world and scene unchanged");

    using var legacyWorld = new World();
    var legacy = Scene.Create("legacy ID");
    var legacyEntity = legacy.AddEntity("legacy entity");
    legacyEntity.Id = "short-id";
    var legacyProjection = new SceneProjection(legacyWorld, legacy);
    Check(legacyProjection.TryGetEntity(legacyEntity.Id, out var mapped), "the opaque persistent ID is mapped");
    legacyWorld.Set(mapped, new Position(1, 2, 3));
    legacyProjection.Apply();
    CheckPosition(legacyEntity.Transform, new Position(1, 2, 3), "the default projection accepts opaque persistent IDs");
    legacyWorld.Set(mapped, new Position(4, 5, 6));
    legacyProjection.Select([legacyEntity.Id]).Apply();
    CheckPosition(legacyEntity.Transform, new Position(4, 5, 6), "the selective projection accepts opaque persistent IDs");

    static void Reject(SceneProjection projection, string[] ids, string message)
    {
        try { projection.Select(ids); }
        catch (ArgumentException) { return; }
        throw new InvalidOperationException($"Selection setup accepted {message}.");
    }
}

static void CheckPosition(Transform transform, Position expected, string message) =>
    Check(transform.Position.x == expected.X && transform.Position.y == expected.Y && transform.Position.z == expected.Z, message);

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
