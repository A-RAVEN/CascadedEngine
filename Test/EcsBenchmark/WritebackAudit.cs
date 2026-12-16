using System.Diagnostics;
using System.Text.Json;
using Cascaded.Ecs;
using EcsGame;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;
using SceneModel = Scripting.Managed.Scene.Scene;
using static EcsBenchmark.Acceptance;

namespace EcsBenchmark;

// Isolate work done by the world owner. Asynchronous scheduling is covered by Acceptance and the full benchmark.
internal static class WritebackAudit
{
    private const int Warmup = 5, Frames = 30;
    private const float Dt = 1f / 64;
    private readonly record struct Sample(long Total, long Simulation, long Capture, long Compute,
        long Gate, long Validate, long Write, long Projection, long Bytes);

    internal static void Run(WorkerPool pool, string variant)
    {
        if (variant is not ("scan" or "lookup" or "row" or "batch" or "adaptive"))
            throw new ArgumentException("Unknown writeback mode.");
        Check(!pool.IsCurrentWorker, "Expected the world owner.");
        foreach (int n in new[] { 0, 1025, 16384, 65536 })
        {
            if (n != 0)
            {
                Measure(pool.Count, variant, "dense", n, 1);
                Measure(pool.Count, variant, "sparse", n, 16);
            }
            Measure(pool.Count, variant, "none", n, 0);
        }
        if (variant is "row" or "batch" or "adaptive")
        {
            Measure(pool.Count, variant, "disjoint", 65536, 65536);
            Measure(pool.Count, variant, "thin", 65536, 64);
            Measure(pool.Count, variant, "border", 65536, 32);
        }
    }

    private static void Measure(int workers, string variant, string density, int n, int every)
    {
        using var world = new World();
        var scene = SceneModel.Create("writeback");
        for (int i = 0; i < n; ++i)
            scene.Entities.Add(new Scripting.Managed.Scene.Entity
            {
                Id = new Guid(i + 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0).ToString("D")
            });

        var projection = new SceneProjection(world, scene);
        var movement = ParallelMovement.For(world);
        var entities = new Entity[n];
        int matches = every == 0 ? 0 : (n + every - 1) / every;
        for (int i = 0; i < n; ++i)
        {
            Check(projection.TryGetEntity(scene.Entities[i].Id, out entities[i]), "No projection.");
            world.Set(entities[i], Initial(i));
            if (every > 0 && i % every == 0) world.Add(entities[i], Speed(i));
        }

        if (density is "disjoint" or "thin" or "border")
            for (int i = 0; i < n; ++i) world.Add(world.Create(), Speed(i));

        var samples = new Sample[Frames];
        uint checksum = 2166136261;
        SceneRuntime.Register(scene);
        try
        {
            for (int frame = 0; frame < Warmup + Frames; ++frame)
            {
                ulong revision = world.Revision;
                var sample = Step(scene.Tasks, projection, world, movement, entities, variant, out var snapshot);
                Check(world.Revision == revision + (ulong)matches && snapshot.Rows.Count == matches,
                    "Wrong write count or revision.");
                for (int j = 0; j < matches; ++j)
                    Check(snapshot.Rows[j].Entity == entities[j * every], "Snapshot order changed.");
                for (int i = 0; i < n; ++i)
                {
                    var entity = entities[i];
                    var position = world.Get<Position>(entity);
                    var initial = Initial(i);
                    bool moving = every > 0 && i % every == 0;
                    var velocity = moving ? Speed(i) : default;
                    Check(world.TryGet<Velocity>(entity, out var actual) == moving && actual == velocity,
                        "Velocity changed.");
                    var target = scene.Entities[i].Transform.Position;
                    float t = (frame + 1) * Dt;
                    Check(position == new Position(initial.X + velocity.X * t, initial.Y + velocity.Y * t,
                          initial.Z + velocity.Z * t) && position == new Position(target.x, target.y, target.z),
                          "World or projection mismatch.");
                    checksum = Mix(Mix(Mix(checksum, position.X), position.Y), position.Z);
                }
                if (frame >= Warmup) samples[frame - Warmup] = sample;
            }
        }
        finally { SceneRuntime.Unregister(); }

        long[] Series(Func<Sample, long> select) => samples.Select(select).ToArray();
        var metrics = new Dictionary<string, long[]>
        {
            ["total_ns"] = Series(s => s.Total), ["simulation_ns"] = Series(s => s.Simulation),
            ["capture_ns"] = Series(s => s.Capture), ["compute_ns"] = Series(s => s.Compute),
            ["gate_ns"] = Series(s => s.Gate), ["projection_ns"] = Series(s => s.Projection),
            ["process_bytes"] = Series(s => s.Bytes)
        };
        if (variant is "row" or "batch" or "adaptive")
            metrics.Add("commit_ns", Series(s => s.Validate + s.Write));
        else
        {
            metrics.Add("validate_ns", Series(s => s.Validate));
            metrics.Add("write_ns", Series(s => s.Write));
        }
        Console.WriteLine("EXEC_RESULT " + JsonSerializer.Serialize(new
        {
            @case = density, n, workers, variant, participants = 1, checksum = $"{matches}/{checksum:x8}",
            checks = new { verified = true, ordered = true, frames = Frames, matches },
            metrics
        }));
    }

    private static uint Mix(uint hash, float value) => unchecked((hash ^ BitConverter.SingleToUInt32Bits(value)) * 16777619);
    private static Position Initial(int i) => new(i % 61 - 30, 14 - i % 29, i % 37 - 18);
    private static Velocity Speed(int i) => new(i % 13 + 1, i % 19 - 9, 7 - i % 17);
    private static long Ns(long ticks) => (long)(ticks * (1e9 / Stopwatch.Frequency));

    private static ParallelMovement.Snapshot Lookup(World world, Entity[] entities)
    {
        var rows = new List<QueryRow<Position, Velocity>>(Math.Min(world.Count<Position>(), world.Count<Velocity>()));
        foreach (var entity in entities)
            if (world.TryGet<Velocity>(entity, out var velocity))
                rows.Add(new(entity, world.Get<Position>(entity), velocity));
        return new(world.Revision, rows, Math.Min(world.Count<Position>(), world.Count<Velocity>()));
    }

    private static Sample Step(ScriptTaskScope scope, SceneProjection projection, World world,
        ParallelMovement movement, Entity[] entities, string variant, out ParallelMovement.Snapshot snapshot)
    {
        long allocated = GC.GetTotalAllocatedBytes(precise: true);
        long start = Stopwatch.GetTimestamp();
        var input = snapshot = variant == "lookup" ? Lookup(world, entities) : movement.Capture();
        long captured = Stopwatch.GetTimestamp();
        var rows = snapshot.Rows;
        var positions = new Position[rows.Count];
        for (int i = 0; i < positions.Length; ++i)
        {
            var row = rows[i];
            positions[i] = MovementSystem.Integrate(row.First, row.Second, Dt);
        }
        long computed = Stopwatch.GetTimestamp();
        ulong revision = snapshot.Revision;
        long admitted = 0, validated = 0, written = 0;
        // Mirror the per-row checks in ParallelMovement.TryCommit without adding timers to the sample.
        bool committed = scope.TryCommit(() =>
        {
            admitted = Stopwatch.GetTimestamp();
            if (variant == "adaptive")
            {
                if (movement.ApplyResults(input, positions, scope.Token))
                    validated = written = Stopwatch.GetTimestamp();
                return;
            }
            if (variant == "batch")
            {
                if (world.TryApplyQueryResults<Position, Velocity>(revision, input.AsSpan(), positions, scope.Token))
                    validated = written = Stopwatch.GetTimestamp();
                return;
            }
            if (scope.Token.IsCancellationRequested || world.IsDisposed || world.Revision != revision ||
                positions.Length != rows.Count || (ulong)rows.Count > ulong.MaxValue - revision)
                return;
            foreach (var row in rows)
                if (!world.IsAlive(row.Entity) || !world.Has<Position>(row.Entity) || !world.Has<Velocity>(row.Entity))
                    return;
            if (scope.Token.IsCancellationRequested) return;
            // Both commit variants use one interval, with no internal clock read.
            validated = variant == "row" ? admitted : Stopwatch.GetTimestamp();
            for (int i = 0; i < rows.Count; ++i)
                world.Set(rows[i].Entity, positions[i]);
            written = Stopwatch.GetTimestamp();
        });
        long applied = Stopwatch.GetTimestamp();
        projection.Apply();
        long end = Stopwatch.GetTimestamp();
        long bytes = GC.GetTotalAllocatedBytes(precise: true) - allocated;
        Check(committed && written >= validated && validated >= admitted && admitted >= computed,
            "Active writeback failed.");
        return new(Ns(end - start), Ns(applied - start), Ns(captured - start), Ns(computed - captured),
            Ns(admitted - computed + applied - written), Ns(validated - admitted), Ns(written - validated),
            Ns(end - applied), bytes);
    }
}
