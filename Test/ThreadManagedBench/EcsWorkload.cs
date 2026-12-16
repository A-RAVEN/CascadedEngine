using System.Diagnostics;
using System.Text.Json;
using Cascaded.Ecs;
using EcsGame;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;
using SceneModel = Scripting.Managed.Scene.Scene;
using static ThreadManagedBench.Program;

namespace ThreadManagedBench;

internal static class EcsWorkload
{
    private const int Warmups = 3;
    private const int Repeats = 24;
    private const float Tolerance = 1e-5f;
    private enum Path { Batch, Direct, Map, Switch }
    private readonly record struct Row(Entity Entity, Position Position, Velocity Velocity);
    private readonly record struct Sample(long Total, long Snapshot, long Compute, long Merge, long Commit);

    internal static void Run(WorkerHost host, string variant)
    {
        Path path = variant switch
        {
            "batch" => Path.Batch,
            "direct" => Path.Direct,
            "map" => Path.Map,
            "switch" => Path.Switch,
            _ => throw new ArgumentException("Unknown managed ECS workload variant.", nameof(variant)),
        };
        int workers = host.Count;
        Check(workers > 0, "The ECS workload requires a positive background worker budget.");
        uint main = GetCurrentThreadId();
        var scene = SceneModel.Create("ECS execution workload");
        SceneRuntime.Register(scene);
        try
        {
            foreach (int n in new[] { 0, 1025, 16384, 16385 })
                Measure(host, workers, main, scene.Tasks, path, variant, n, skew: n == 16385);
        }
        finally { SceneRuntime.Unregister(); }
        Check(SpinWait.SpinUntil(() => WorkerHost.Pending() == (0, 0, 0) && WorkerHost.Publishing == 0,
            TimeSpan.FromSeconds(5)), "The ECS workload retained managed operations after scene exit.");
    }

    // World access is serialized by its main-thread owner. Admission, validation and writes use the same scene gate.
    internal static bool Commit(ScriptTaskScope scope, World world, ulong revision, Entity[] entities,
        Position[] results, CancellationToken token)
    {
        bool committed = false;
        return scope.TryCommit(() =>
        {
            if (!ReferenceEquals(SceneRuntime.Active?.Activation, scope) || token.IsCancellationRequested ||
                world.IsDisposed || world.Revision != revision || results.Length != entities.Length ||
                (ulong)entities.Length > ulong.MaxValue - revision)
                return;

            int previousSlot = -1;
            foreach (Entity entity in entities)
            {
                if (entity.Slot <= previousSlot || !world.IsAlive(entity) ||
                    !world.Has<Position>(entity) || !world.Has<Velocity>(entity))
                    return;
                previousSlot = entity.Slot;
            }
            // Cancellation before this boundary discards the batch. Once claimed, finish writing the entire batch.
            if (token.IsCancellationRequested) return;
            for (int i = 0; i < entities.Length; ++i)
                world.Set(entities[i], results[i]);
            committed = true;
        }) && committed;
    }

    private static void Measure(WorkerHost host, int workers, uint main, ScriptTaskScope scope,
        Path path, string variant, int n, bool skew)
    {
        using var world = new World();
        Entity[] entities = EcsInput.Populate(world, n);
        Check(entities.Length == n, "The ECS fixture populated an incorrect number of entities.");
        var initial = new Position[n];
        var velocities = new Velocity[n];
        var reference = new Position[n];
        for (int i = 0; i < n; ++i)
        {
            Check(entities[i].Slot == i && world.IsAlive(entities[i]), "The ECS fixture is not in contiguous slot order.");
            initial[i] = world.Get<Position>(entities[i]);
            velocities[i] = world.Get<Velocity>(entities[i]);
            // Both the whole step and the skewed substeps are exact for these inputs.
            Position p = initial[i];
            Velocity v = velocities[i];
            reference[i] = new Position(p.X + v.X / 64, p.Y + v.Y / 64, p.Z + v.Z / 64);
        }

        bool workerPath = path is Path.Map or Path.Switch;
        var coverage = new int[n];
        var participants = new HashSet<uint>(workers + 1);
        var final = new Position[n];
        string checksum = EcsInput.Checksum(entities, reference);
        var samples = new Sample[Repeats];
        // Verify logical invocation counts separately so the timed batches do not perform an atomic per entity.
        for (int iteration = -Warmups - 1; iteration < Repeats; ++iteration)
        {
            for (int i = 0; i < n; ++i) world.Set(entities[i], initial[i]);
            ulong revision = world.Revision;
            var observation = new Observation(host, workers, main, workerPath, iteration == -Warmups - 1 ? coverage : null);
            var sample = AwaitWithPump(host, Execute(host, workers, main, scope, world, revision, entities, path, skew, observation));

            Check(world.Revision == revision + (ulong)n && world.Count<Position>() == n && world.Count<Velocity>() == n,
                "The committed batch changed the wrong number of components.");
            for (int i = 0; i < n; ++i)
            {
                final[i] = world.Get<Position>(entities[i]);
                Check(Near(final[i], reference[i]) && world.Get<Velocity>(entities[i]) == velocities[i],
                    "The ECS result differed from the ordered serial oracle or modified velocity.");
            }
            Check(EcsInput.Checksum(entities, final) == checksum, "The ECS checksum changed between equivalent batches.");
            Check(n == 0 ? observation.Threads.Count == 0 : observation.Threads.Count > 0, "Incorrect compute participation.");
            if (iteration >= 0)
            {
                samples[iteration] = sample;
                participants.UnionWith(observation.Threads);
            }
        }

        Check(coverage.All(static visits => visits == 1), "The verified compute pass missed or repeated an entity.");
        Check(participants.Count <= (workerPath ? workers : 1), "The ECS batch exceeded its execution budget.");
        Console.WriteLine("EXEC_RESULT " + JsonSerializer.Serialize(new
        {
            @case = skew ? "skew" : "uniform", variant, workers, participants = participants.Count, n, checksum,
            metrics = new
            {
                total_ns = samples.Select(static s => s.Total).ToArray(),
                snapshot_ns = samples.Select(static s => s.Snapshot).ToArray(),
                compute_ns = samples.Select(static s => s.Compute).ToArray(),
                merge_ns = samples.Select(static s => s.Merge).ToArray(),
                commit_ns = samples.Select(static s => s.Commit).ToArray(),
            },
            checks = new { verified = 1, covered = coverage.Sum(), written = n, unchanged_velocities = n, stable = samples.Length },
        }));
    }

    private static async Task<Sample> Execute(WorkerHost host, int workers, uint main, ScriptTaskScope scope,
        World world, ulong revision, Entity[] entities, Path path, bool skew, Observation observation)
    {
        long start = Stopwatch.GetTimestamp();
        Row[] rows = Capture(world, entities, perEntity: path == Path.Direct);
        long captured = Stopwatch.GetTimestamp();
        Position[] result;
        long computed;
        switch (path)
        {
            case Path.Map:
                result = await scope.ParallelMapAsync(rows, (row, _) => Calculate(row, skew, observation)).ConfigureAwait(false);
                computed = Stopwatch.GetTimestamp();
                await scope.SwitchToMainThread();
                break;
            case Path.Switch:
                var blocks = await SwitchBlocks(scope, rows, workers, skew, observation).ConfigureAwait(false);
                computed = Stopwatch.GetTimestamp();
                await scope.SwitchToMainThread();
                result = new Position[rows.Length];
                int offset = 0;
                foreach (Position[] block in blocks)
                {
                    block.CopyTo(result, offset);
                    offset += block.Length;
                }
                Check(offset == result.Length, "The switched blocks did not cover the full result.");
                break;
            default:
                result = CalculateRange(rows, 0, rows.Length, skew, observation);
                computed = Stopwatch.GetTimestamp();
                break;
        }

        Check(GetCurrentThreadId() == main && !host.IsCurrentWorker, "An ECS batch reached writeback away from the main thread.");
        // Merge includes the explicit main-thread handoff for the two async paths and copying switched blocks.
        long merged = Stopwatch.GetTimestamp();
        Check(Commit(scope, world, revision, entities, result, default), "A valid ECS batch was discarded.");
        long written = Stopwatch.GetTimestamp();
        return new Sample(Ns(start, written), Ns(start, captured), Ns(captured, computed), Ns(computed, merged), Ns(merged, written));
    }

    private static Row[] Capture(World world, Entity[] entities, bool perEntity)
    {
        var rows = new Row[entities.Length];
        if (perEntity)
        {
            for (int i = 0; i < rows.Length; ++i)
            {
                Entity e = entities[i];
                rows[i] = new Row(e, world.Get<Position>(e), world.Get<Velocity>(e));
            }
        }
        else
        {
            int captured = 0;
            world.Read<Position, Velocity>((Entity e, in Position p, in Velocity v) =>
            {
                int i = e.Slot;
                Check((uint)i < rows.Length && entities[i] == e && rows[i].Entity == default,
                    "The read-only query returned an unexpected or repeated entity.");
                rows[i] = new Row(e, p, v);
                ++captured;
            });
            Check(captured == rows.Length, "The read-only query missed a matching entity.");
        }
        return rows;
    }

    private static Task<Position[][]> SwitchBlocks(ScriptTaskScope scope, Row[] rows, int workers,
        bool skew, Observation observation)
    {
        if (rows.Length == 0) return Task.FromResult(Array.Empty<Position[]>());
        int grain = 1 + (rows.Length - 1) / workers;
        int count = 1 + (rows.Length - 1) / grain;
        var tasks = new Task<Position[]>[count];
        for (int block = 0; block < count; ++block)
        {
            int begin = block * grain;
            int end = Math.Min(begin + grain, rows.Length);
            tasks[block] = SwitchBlock(begin, end);
        }
        return Task.WhenAll(tasks);

        async Task<Position[]> SwitchBlock(int begin, int end)
        {
            await scope.SwitchToWorker();
            return CalculateRange(rows, begin, end, skew, observation);
        }
    }

    private static Position[] CalculateRange(Row[] rows, int begin, int end, bool skew, Observation observation)
    {
        var result = new Position[end - begin];
        for (int i = begin; i < end; ++i)
            result[i - begin] = Calculate(rows[i], skew, observation);
        return result;
    }

    private static Position Calculate(Row row, bool skew, Observation observation)
    {
        int i = row.Entity.Slot;
        observation.Record(i);
        return EcsInput.Step(i, row.Position, row.Velocity, skew);
    }

    private sealed class Observation(WorkerHost host, int workers, uint main, bool workerPath, int[]? coverage)
    {
        private static long sequence;
        [ThreadStatic] private static long recorded;
        private readonly long id = Interlocked.Increment(ref sequence);
        internal readonly HashSet<uint> Threads = new(workers + 1);

        internal void Record(int index)
        {
            if (recorded != id)
            {
                uint thread = GetCurrentThreadId();
                Check(workerPath ? thread != main && host.IsCurrentWorker : thread == main && !host.IsCurrentWorker,
                    "An ECS compute step used an ineligible thread.");
                lock (Threads) Threads.Add(thread);
                recorded = id;
            }
            if (coverage != null) Interlocked.Increment(ref coverage[index]);
        }
    }

    private static T AwaitWithPump<T>(WorkerHost host, Task<T> task)
    {
        long deadline = Stopwatch.GetTimestamp() + 5 * Stopwatch.Frequency;
        int polls = 0;
        while (!task.IsCompleted)
        {
            if (host.PumpMain(1) == 0) Thread.Yield();
            if ((++polls & 63) == 0) Check(Stopwatch.GetTimestamp() < deadline, "The ECS batch did not reach main-thread writeback.");
        }
        return task.GetAwaiter().GetResult();
    }

    private static long Ns(long start, long end) => (long)((end - start) * (1_000_000_000d / Stopwatch.Frequency));

    private static bool Near(Position actual, Position expected) =>
        MathF.Abs(actual.X - expected.X) <= Tolerance && MathF.Abs(actual.Y - expected.Y) <= Tolerance &&
        MathF.Abs(actual.Z - expected.Z) <= Tolerance;
}
