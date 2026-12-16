using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Cascaded.Ecs;
using Scripting.Managed;
using SceneModel = Scripting.Managed.Scene.Scene;
using Input = Cascaded.Ecs.QueryRow<EcsGame.Position, EcsGame.Velocity>;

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

    internal sealed class Snapshot(ulong revision, List<Input> rows, int candidateCount)
    {
        internal ulong Revision { get; } = revision;
        internal int CandidateCount { get; } = candidateCount;
        internal IReadOnlyList<Input> Rows => rows;
        internal ReadOnlySpan<Input> AsSpan() => CollectionsMarshal.AsSpan(rows);
    }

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
        Schedule(scene, snapshot, (row, _) => MovementSystem.Integrate(row.First, row.Second, dt), token);

    internal Snapshot Capture()
    {
        int candidates = Math.Min(world.Count<Position>(), world.Count<Velocity>());
        var rows = new List<Input>(candidates);
        world.Read<Position, Velocity>((Entity entity, in Position position, in Velocity velocity) =>
            rows.Add(new Input(entity, position, velocity)));
        return new Snapshot(world.Revision, rows, candidates);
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
        batch.Scope.TryCommit(() => applied = ApplyResults(batch.Snapshot, positions, batch.Token));
        return applied ? MovementBatchStatus.Applied : MovementBatchStatus.Discarded;
    }

    // Called only by the owner inside TryCommit. Capture supplies the complete intersection.
    internal bool ApplyResults(Snapshot snapshot, Position[] positions, CancellationToken token)
    {
        if (token.IsCancellationRequested || world.IsDisposed || world.Revision != snapshot.Revision)
            return false;
        var rows = snapshot.AsSpan();
        if (positions.Length != rows.Length) throw new InvalidOperationException("Incomplete movement result.");
        // Scanning a second time costs more for nearly disjoint pools. Keep that policy in the sample.
        if (32L * rows.Length >= snapshot.CandidateCount)
            return world.TryApplyQueryResults<Position, Velocity>(snapshot.Revision, rows, positions, token);

        if ((ulong)rows.Length > ulong.MaxValue - world.Revision) return false;
        foreach (ref readonly var row in rows)
            if (!world.IsAlive(row.Entity) || !world.Has<Position>(row.Entity) || !world.Has<Velocity>(row.Entity))
                return false;
        if (token.IsCancellationRequested) return false;
        for (int i = 0; i < rows.Length; ++i)
            world.Set(rows[i].Entity, positions[i]);
        return true;
    }
}
