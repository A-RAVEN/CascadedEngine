using System.Runtime.CompilerServices;
using Cascaded.Ecs;
using Scripting.Managed;
using SceneModel = Scripting.Managed.Scene.Scene;

[assembly: InternalsVisibleTo("EcsBenchmark")]

namespace EcsGame;

public enum MovementBatchStatus
{
    Idle,
    Pending,
    Applied,
    Discarded
}

/// <summary>The world's owner schedules and commits at most one movement step at a time.</summary>
public sealed class ParallelMovement
{
    private static readonly ConditionalWeakTable<World, ParallelMovement> Instances = new();

    internal readonly record struct Input(Entity Entity, Position Position, Velocity Velocity);
    internal sealed record Snapshot(ulong Revision, IReadOnlyList<Input> Rows);

    private sealed record PendingBatch(SceneModel Scene, ScriptTaskScope Scope, Snapshot Snapshot,
        Task<Position[]> Computation, CancellationToken Token);

    private readonly World world;
    private PendingBatch? pending;

    private ParallelMovement(World world) => this.world = world;

    public static ParallelMovement For(World world) => Instances.GetValue(world, static key => new(key));

    /// <summary>Schedules a movement step for an active scene. A previous step may still need polling.</summary>
    public bool Start(SceneModel scene, float dt, CancellationToken token = default)
    {
        if (pending != null) return false;
        Schedule(scene, Capture(), dt, token);
        return true;
    }

    internal Task<Position[]> Schedule(SceneModel scene, Snapshot snapshot, float dt, CancellationToken token = default) =>
        Schedule(scene, snapshot, (row, _) => MovementSystem.Integrate(row.Position, row.Velocity, dt), token);

    internal Snapshot Capture()
    {
        var rows = new List<Input>(Math.Min(world.Count<Position>(), world.Count<Velocity>()));
        world.Read<Position, Velocity>((Entity entity, in Position position, in Velocity velocity) =>
            rows.Add(new Input(entity, position, velocity)));
        return new Snapshot(world.Revision, rows);
    }

    internal Task<Position[]> Schedule(SceneModel scene, Snapshot snapshot,
        Func<Input, CancellationToken, Position> map, CancellationToken token = default)
    {
        if (pending != null) throw new InvalidOperationException("Finish the previous movement step first.");
        var scope = scene.Tasks;
        var computation = scope.ParallelMapAsync(snapshot.Rows, map, token);
        pending = new PendingBatch(scene, scope, snapshot, computation, token);
        return computation;
    }

    /// <summary>Polls from a later owner update. Worker faults are propagated to that owner.</summary>
    public MovementBatchStatus TryCommit(SceneModel scene)
    {
        var batch = pending;
        if (batch == null) return MovementBatchStatus.Idle;
        if (!batch.Computation.IsCompleted) return MovementBatchStatus.Pending;

        pending = null;
        if (batch.Computation.IsCanceled) return MovementBatchStatus.Discarded;
        Position[] positions = batch.Computation.GetAwaiter().GetResult();
        if (!ReferenceEquals(batch.Scene, scene)) return MovementBatchStatus.Discarded;

        bool applied = false;
        batch.Scope.TryCommit(() =>
        {
            if (batch.Token.IsCancellationRequested || world.IsDisposed || world.Revision != batch.Snapshot.Revision)
                return;

            var rows = batch.Snapshot.Rows;
            if (positions.Length != rows.Count) throw new InvalidOperationException("Incomplete movement result.");
            if ((ulong)rows.Count > ulong.MaxValue - world.Revision) return;
            // The scope returns one position per input in input order. Validate all handles before writing.
            foreach (var row in rows)
                if (!world.IsAlive(row.Entity) || !world.Has<Position>(row.Entity) || !world.Has<Velocity>(row.Entity))
                    return;

            if (batch.Token.IsCancellationRequested) return;
            for (int i = 0; i < rows.Count; ++i)
                world.Set(rows[i].Entity, positions[i]);
            applied = true;
        });
        return applied ? MovementBatchStatus.Applied : MovementBatchStatus.Discarded;
    }
}
