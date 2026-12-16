using Cascaded.Ecs;
using EcsGame;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace EcsBenchmark;

internal static class Acceptance
{
    private const float Dt = 0.5f;
    private static readonly TimeSpan Timeout = TimeSpan.FromSeconds(15);

    internal static void Run(WorkerPool pool)
    {
        Check(pool.Count >= 2, "Need two native workers to control independent blocks.");
        Check(!pool.IsCurrentWorker, "The benchmark must own the world outside the worker pool.");
        BatchChecks.Run();
        VerifySuccessfulStep();
        Reject(pool, "velocity rewrite", static (_, world, entities, _) =>
            world.Set(entities[0], new Velocity(8, 0, 0)));
        Reject(pool, "slot reuse", static (_, world, entities, _) =>
        {
            Entity stale = entities[0];
            world.Destroy(stale);
            Entity replacement = world.Create();
            world.Add(replacement, new Position(240, 10, 20));
            world.Add(replacement, new Velocity(2, 0, 0));
            Check(stale.Slot == replacement.Slot && !world.IsAlive(stale), "Slot was not reused with a new generation.");
            entities[0] = replacement;
        });
        Reject(pool, "scene end and reactivation", static (scene, _, _, _) =>
        {
            SceneRuntime.Unregister();
            SceneRuntime.Register(scene);
        });
        Reject(pool, "cancellation", static (_, _, _, source) => source.Cancel());
        Reject(pool, "single block fault", static (_, _, _, _) => { }, throwInBlock: true);
        RejectAfterCompute("cancellation after compute", static (_, cancel) => cancel.Cancel());
        RejectAfterCompute("scene end after compute", static (scene, _) =>
        {
            SceneRuntime.Unregister();
            SceneRuntime.Register(scene);
        });
        Console.WriteLine("PASS successful owner commits, rejected batch isolation and subsequent scene activations");
    }

    private static void VerifySuccessfulStep()
    {
        using var world = new World();
        Entity matching = AddRow(world, 1);
        Entity positionOnly = world.Create();
        world.Add(positionOnly, new Position(9, 10, 11));
        Entity velocityOnly = world.Create();
        world.Add(velocityOnly, new Velocity(1, 2, 3));

        var scene = SceneModel.Create("owner update");
        SceneRuntime.Register(scene);
        try
        {
            var movement = ParallelMovement.For(world);
            Check(movement.Start(scene, Dt), "The owner could not start movement.");
            Check(!ParallelMovement.For(world).Start(scene, Dt), "The owner scheduled a second pending step.");
            MovementBatchStatus status = MovementBatchStatus.Pending;
            Check(SpinWait.SpinUntil(() => (status = movement.TryCommit(scene)) != MovementBatchStatus.Pending,
                Timeout), "Movement did not complete.");
            Check(status == MovementBatchStatus.Applied && movement.TryCommit(scene) == MovementBatchStatus.Idle,
                "A completed movement batch must commit exactly once.");
            Check(world.Get<Position>(matching) == new Position(2, 0, 0), "Incorrect position for matching entity.");
            Check(world.Get<Position>(positionOnly) == new Position(9, 10, 11), "Position-only entity moved.");
            Check(!world.Has<Position>(velocityOnly), "Velocity-only entity acquired a position.");
            world.Remove<Velocity>(matching);
            world.Remove<Velocity>(velocityOnly);
            ulong revision = world.Revision;
            Check(movement.Start(scene, Dt) && movement.TryCommit(scene) == MovementBatchStatus.Applied &&
                world.Revision == revision, "Empty movement committed a write.");
        }
        finally
        {
            SceneRuntime.Unregister();
        }
    }

    private static void Reject(WorkerPool pool, string name, Action<SceneModel, World, Entity[], CancellationTokenSource> change,
        bool throwInBlock = false)
    {
        using var world = new World();
        using var started = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        using var cancel = new CancellationTokenSource();
        Entity[] entities = Enumerable.Range(0, 8 * pool.Count).Select(x => AddRow(world, x)).ToArray();
        var scene = SceneModel.Create(name);
        SceneRuntime.Register(scene);
        try
        {
            var movement = ParallelMovement.For(world);
            var snapshot = movement.Capture();
            Entity first = snapshot.Rows[0].Entity;
            var fault = new InvalidOperationException("injected worker exception");
            var task = movement.Schedule(scene, snapshot, (row, _) =>
            {
                var result = MovementSystem.Integrate(row.First, row.Second, Dt);
                if (row.Entity == first)
                {
                    Check(pool.IsCurrentWorker, "The movement map was not running on a native worker.");
                    started.Set();
                    Check(release.Wait(Timeout), "Timed out waiting for owner to release the worker.");
                    if (throwInBlock) throw fault;
                }
                return result;
            }, cancel.Token);
            Position[] positions;
            ulong revision;
            try
            {
                Check(started.Wait(Timeout) && SpinWait.SpinUntil(() =>
                    ScriptTaskBridge.Counts().Contains("retained=1 ", StringComparison.Ordinal), Timeout),
                    "Independent blocks did not finish while the first block waited.");
                Check(movement.TryCommit(scene) == MovementBatchStatus.Pending, "Committed an unfinished batch.");
                change(scene, world, entities, cancel);
                positions = entities.Select(world.Get<Position>).ToArray();
                revision = world.Revision;
            }
            finally
            {
                release.Set();
                try { task.WaitAsync(Timeout).GetAwaiter().GetResult(); }
                catch (OperationCanceledException) when (task.IsCanceled) { }
                catch (InvalidOperationException ex) when (ReferenceEquals(ex, fault)) { }
            }

            try
            {
                var status = movement.TryCommit(scene);
                Check(!throwInBlock && status == MovementBatchStatus.Discarded, $"{name} did not discard the batch.");
            }
            catch (InvalidOperationException ex) when (throwInBlock && ReferenceEquals(ex, fault)) { }

            Check(world.Revision == revision, $"{name} wrote to the world.");
            Check(positions.SequenceEqual(entities.Select(world.Get<Position>)), $"{name} changed a position.");
            Check(movement.TryCommit(scene) == MovementBatchStatus.Idle, $"{name} retained rejected work.");
            Console.WriteLine($"PASS {name}: zero writes");
        }
        finally
        {
            SceneRuntime.Unregister();
        }
        VerifySuccessfulStep();
    }

    private static void RejectAfterCompute(string name, Action<SceneModel, CancellationTokenSource> invalidate)
    {
        using var world = new World();
        using var cancel = new CancellationTokenSource();
        Entity entity = AddRow(world, 4);
        var scene = SceneModel.Create(name);
        SceneRuntime.Register(scene);
        try
        {
            var movement = ParallelMovement.For(world);
            ulong revision = world.Revision;
            movement.Schedule(scene, movement.Capture(), Dt, cancel.Token).WaitAsync(Timeout).GetAwaiter().GetResult();
            invalidate(scene, cancel);
            Check(movement.TryCommit(scene) == MovementBatchStatus.Discarded && world.Revision == revision &&
                world.Get<Position>(entity) == new Position(4, 0, 0), $"{name} applied an invalid completed result.");
            Console.WriteLine($"PASS {name}: zero writes");
        }
        finally
        {
            SceneRuntime.Unregister();
        }
    }

    private static Entity AddRow(World world, int x)
    {
        Entity entity = world.Create();
        world.Add(entity, new Position(x, 0, 0));
        world.Add(entity, new Velocity(2, 0, 0));
        return entity;
    }

    internal static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }
}
