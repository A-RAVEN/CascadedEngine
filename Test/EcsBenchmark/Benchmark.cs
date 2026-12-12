using System.Diagnostics;
using Cascaded.Ecs;
using EcsGame;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;
using SceneModel = Scripting.Managed.Scene.Scene;
using static EcsBenchmark.Acceptance;

namespace EcsBenchmark;

internal static class Benchmark
{
    private const int Steps = 16;
    private const int Warmups = 3;
    private const int Repeats = 11;
    private const float Dt = 1f / 64;
    private const float Tolerance = 1e-5f;
    private static readonly int[] Sizes = [1_000, 10_000, 100_000];
    private static readonly Path[] Paths = [Path.Direct, Path.Query, Path.Parallel, Path.EmptyMap];

    private enum Workload { Stable, Sparse, Churn }
    private enum Path { Direct, Query, Parallel, EmptyMap }

    private readonly record struct Row(Position Position, Velocity Velocity, bool StartsMoving, bool Changes);

    private readonly record struct Sample(double Total, double Edit, double Capture, double Execute, double Commit,
        long OwnerAllocation, long ProcessAllocation);

    internal static void Run(bool verifyOnly)
    {
        Console.WriteLine();
        if (!verifyOnly)
        {
            Console.WriteLine($"{Steps} steps at dt=1/64, {Warmups} warmups, {Repeats} measured runs. " +
                "Distribution order is min / p50 / p90 / max. Times are ms per run and allocations are bytes per run.");
            Console.WriteLine();
            Console.WriteLine("| Entities | Workload | Matches | Position/Velocity dense capacity | Path | Total | Churn | Snapshot | Map/wait | Commit | Owner bytes | Process bytes |");
            Console.WriteLine("| ---: | --- | ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |");
        }

        foreach (int size in Sizes)
        foreach (Workload workload in Enum.GetValues<Workload>())
        {
            var rows = CreateInput(size, workload);
            if (verifyOnly)
            {
                foreach (var path in Paths[..3]) _ = Measure(rows, path, out _, out _);
                continue;
            }

            var results = new Sample[Paths.Length, Repeats];
            int positionCapacity = 0;
            int velocityCapacity = 0;
            for (int repeat = -Warmups; repeat < Repeats; ++repeat)
            for (int offset = 0; offset < Paths.Length; ++offset)
            {
                int i = (offset + repeat + Warmups) % Paths.Length;
                var sample = Measure(rows, Paths[i], out positionCapacity, out velocityCapacity);
                if (repeat >= 0) results[i, repeat] = sample;
            }

            int matches = rows.Count(row => row.StartsMoving);
            for (int i = 0; i < Paths.Length; ++i)
            {
                var samples = Enumerable.Range(0, Repeats).Select(repeat => results[i, repeat]).ToArray();
                var path = Paths[i];
                string total = path == Path.EmptyMap ? "–" : TimeStats(samples.Select(x => x.Total));
                string edit = workload != Workload.Churn || path == Path.EmptyMap ? "–" : TimeStats(samples.Select(x => x.Edit));
                string capture = path == Path.Parallel ? TimeStats(samples.Select(x => x.Capture)) : "–";
                string execute = path is Path.Parallel or Path.EmptyMap ? TimeStats(samples.Select(x => x.Execute)) : "–";
                string commit = path == Path.Parallel ? TimeStats(samples.Select(x => x.Commit)) : "–";
                string owner = path == Path.EmptyMap ? "–" : AllocationStats(samples.Select(x => x.OwnerAllocation));
                string process = path == Path.EmptyMap ? "–" : AllocationStats(samples.Select(x => x.ProcessAllocation));
                Console.WriteLine($"| {size} | {workload} | {matches} | {positionCapacity}/{velocityCapacity} | {path} | " +
                    $"{total} | {edit} | {capture} | {execute} | {commit} | {owner} | {process} |");
            }
        }

        if (!verifyOnly) MeasureProjection();
        Console.WriteLine();
        Console.WriteLine($"PASS per-entity positions within {Tolerance:G} and exact velocity membership and values, all workloads and sizes.");
    }

    private static Row[] CreateInput(int size, Workload workload)
    {
        var random = new Random(0xE5C);
        var order = Enumerable.Range(0, size).ToArray();
        random.Shuffle(order);
        int matching = workload switch { Workload.Sparse => size / 100, Workload.Churn => size / 2, _ => size };
        var rows = new Row[size];
        for (int i = 0; i < size; ++i)
        {
            bool changes = workload == Workload.Churn && i % (size / 2) < size / 10;
            rows[order[i]] = new Row(new Position(random.Next(-31, 32), random.Next(-31, 32), random.Next(-31, 32)),
                new Velocity(random.Next(-31, 32), random.Next(-31, 32), random.Next(-31, 32)), i < matching, changes);
        }
        return rows;
    }

    private static Sample Measure(Row[] rows, Path path, out int positionsCapacity, out int velocitiesCapacity)
    {
        using var world = new World();
        var entities = new Entity[rows.Length];
        var changes = new List<int>();
        for (int i = 0; i < rows.Length; ++i)
        {
            Entity entity = entities[i] = world.Create();
            ref readonly var row = ref rows[i];
            world.Add(entity, row.Position);
            if (row.StartsMoving) world.Add(entity, row.Velocity);
            if (row.Changes) changes.Add(i);
        }

        var serial = new MovementSystem(world);
        var parallel = ParallelMovement.For(world);
        var scene = SceneModel.Create("benchmark");
        SceneRuntime.Register(scene);
        try
        {
            double edit = 0, capture = 0, execute = 0, commit = 0;
            long startProcess = GC.GetTotalAllocatedBytes(precise: true);
            long startOwner = GC.GetAllocatedBytesForCurrentThread();
            long start = Stopwatch.GetTimestamp();
            for (int step = 0; step < Steps; ++step)
            {
                if (changes.Count != 0)
                {
                    long phase = Stopwatch.GetTimestamp();
                    bool flip = (step & 1) == 0;
                    // Remove first so the working set remains bounded at the initial match count.
                    foreach (int i in changes)
                        if (rows[i].StartsMoving == flip) world.Remove<Velocity>(entities[i]);
                    foreach (int i in changes)
                        if (rows[i].StartsMoving != flip) world.Add(entities[i], rows[i].Velocity);
                    edit += MillisecondsSince(phase);
                }

                if (path == Path.Direct)
                {
                    foreach (Entity entity in entities)
                        if (world.TryGet<Velocity>(entity, out var velocity))
                            world.Set(entity, MovementSystem.Integrate(world.Get<Position>(entity), velocity, Dt));
                }
                else if (path == Path.Query)
                {
                    serial.Step(Dt);
                }
                else
                {
                    long phase = Stopwatch.GetTimestamp();
                    var snapshot = parallel.Capture();
                    capture += MillisecondsSince(phase);
                    phase = Stopwatch.GetTimestamp();
                    var task = path == Path.EmptyMap
                        ? scene.Tasks.ParallelMapAsync(snapshot.Rows, static (row, _) => row.Position)
                        : parallel.Schedule(scene, snapshot, Dt);
                    // This CPU-only harness waits on its own thread. Owner updates poll TryCommit instead.
                    _ = task.GetAwaiter().GetResult();
                    execute += MillisecondsSince(phase);
                    if (path == Path.EmptyMap) continue;
                    phase = Stopwatch.GetTimestamp();
                    if (parallel.TryCommit(scene) != MovementBatchStatus.Applied)
                        throw new InvalidOperationException("Benchmark movement batch was discarded.");
                    commit += MillisecondsSince(phase);
                }
            }
            double total = MillisecondsSince(start);
            long ownerAllocation = GC.GetAllocatedBytesForCurrentThread() - startOwner;
            long processAllocation = GC.GetTotalAllocatedBytes(precise: true) - startProcess;
            positionsCapacity = world.Capacity<Position>();
            velocitiesCapacity = world.Capacity<Velocity>();
            if (path != Path.EmptyMap) Verify(rows, world, entities, path);
            return new Sample(total, edit, capture, execute, commit, ownerAllocation, processAllocation);
        }
        finally
        {
            SceneRuntime.Unregister();
        }
    }

    private static void Verify(Row[] rows, World world, Entity[] entities, Path path)
    {
        int expectedMatches = 0;
        for (int i = 0; i < rows.Length; ++i)
        {
            ref readonly var row = ref rows[i];
            int matches = row.Changes ? Steps / 2 : row.StartsMoving ? Steps : 0;
            float elapsed = matches * Dt;
            Entity entity = entities[i];
            var position = world.Get<Position>(entity);
            if (!(MathF.Abs(position.X - (row.Position.X + row.Velocity.X * elapsed)) <= Tolerance &&
                MathF.Abs(position.Y - (row.Position.Y + row.Velocity.Y * elapsed)) <= Tolerance &&
                MathF.Abs(position.Z - (row.Position.Z + row.Velocity.Z * elapsed)) <= Tolerance))
                throw new InvalidOperationException($"{path} produced an incorrect position for input row {i}.");
            bool moving = world.TryGet<Velocity>(entity, out var velocity);
            if (moving != row.StartsMoving || (moving && velocity != row.Velocity))
                throw new InvalidOperationException($"{path} changed the velocity of input row {i}.");
            if (row.StartsMoving) ++expectedMatches;
        }
        int actualMatches = 0;
        world.Read<Position, Velocity>((Entity _, in Position _, in Velocity _) => ++actualMatches);
        Check(actualMatches == expectedMatches, "Incorrect final intersection size.");
    }

    private static void MeasureProjection()
    {
        Console.WriteLine();
        Console.WriteLine("| Entities | Scene projection (ms) | Owner bytes | Process bytes |");
        Console.WriteLine("| ---: | ---: | ---: | ---: |");
        foreach (int size in Sizes)
        {
            using var world = new World();
            var scene = SceneModel.Create("projection");
            for (int i = 0; i < size; ++i)
                scene.Entities.Add(new Scripting.Managed.Scene.Entity { Id = new Guid(i, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0).ToString("D") });

            var projection = new SceneProjection(world, scene);
            foreach (var sceneEntity in scene.Entities)
            {
                Check(projection.TryGetEntity(sceneEntity.Id, out Entity entity), "Scene projection did not import an entity.");
                world.Set(entity, new Position(10, 20, 30));
            }

            var samples = new Sample[Repeats];
            for (int repeat = -Warmups; repeat < Repeats; ++repeat)
            {
                long process = GC.GetTotalAllocatedBytes(precise: true);
                long owner = GC.GetAllocatedBytesForCurrentThread();
                long start = Stopwatch.GetTimestamp();
                for (int step = 0; step < Steps; ++step) projection.Apply();
                var time = MillisecondsSince(start);
                owner = GC.GetAllocatedBytesForCurrentThread() - owner;
                process = GC.GetTotalAllocatedBytes(precise: true) - process;
                if (repeat >= 0) samples[repeat] = new Sample(time, 0, 0, 0, 0, owner, process);
            }
            foreach (var sceneEntity in scene.Entities)
            {
                var position = sceneEntity.Transform.Position;
                Check(position.x == 10 && position.y == 20 && position.z == 30, "Incorrect projected position.");
            }
            Console.WriteLine($"| {size} | {TimeStats(samples.Select(x => x.Total))} | " +
                $"{AllocationStats(samples.Select(x => x.OwnerAllocation))} | {AllocationStats(samples.Select(x => x.ProcessAllocation))} |");
        }
    }

    private static double MillisecondsSince(long start) => Stopwatch.GetElapsedTime(start).TotalMilliseconds;

    private static string TimeStats(IEnumerable<double> values) => Distribution(values, value => $"{value:F3}");

    private static string AllocationStats(IEnumerable<long> values) => Distribution(values, value => $"{value:N0}");

    private static string Distribution<T>(IEnumerable<T> values, Func<T, string> display)
    {
        var sorted = values.Order().ToArray();
        return string.Join(" / ", new[] { 1d / sorted.Length, 0.5, 0.9, 1 }
            .Select(quantile => display(sorted[(int)Math.Ceiling(quantile * sorted.Length) - 1])));
    }
}
