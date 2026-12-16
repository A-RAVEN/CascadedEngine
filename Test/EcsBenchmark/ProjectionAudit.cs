using System.Diagnostics;
using System.Text.Json;
using Cascaded.Ecs;
using EcsGame;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;
using SceneEntity = Scripting.Managed.Scene.Entity;
using static EcsBenchmark.Acceptance;

namespace EcsBenchmark;

internal static class ProjectionAudit
{
    private const int Warmup = 5, Frames = 30;

    internal static void Run(WorkerPool pool, string variant)
    {
        Check(variant is "full" or "selected" && !pool.IsCurrentWorker, "Invalid projection audit mode or thread.");
        Measure(pool.Count, variant, "none", 0, 0, false);
        foreach (int size in new[] { 1025, 16384, 65536 })
        {
            Measure(pool.Count, variant, "none", size, 0, false);
            Measure(pool.Count, variant, "one", size, size, false);
            Measure(pool.Count, variant, "sparse", size, 16, false);
            Measure(pool.Count, variant, "dense", size, 1, false);
            Measure(pool.Count, variant, "reorder-sparse", size, 16, true);
            Measure(pool.Count, variant, "reorder-dense", size, 1, true);
        }
    }

    private static void Measure(int workers, string variant, string workload, int n, int stride, bool reverse)
    {
        using var world = new World();
        var scene = Scene.Create("projection audit");
        for (int i = 0; i < n; ++i)
        {
            var target = new SceneEntity
            {
                Id = new Guid(i + 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0).ToString("D")
            };
            target.Transform.Position = SceneValues.Vec(i, -i, i % 19);
            scene.Entities.Add(target);
        }
        var original = scene.Entities.ToArray();
        var projection = new SceneProjection(world, scene);
        var movement = new MovementSystem(world);
        var entities = new Entity[n];
        var owned = new List<string>();
        for (int i = 0; i < n; ++i)
        {
            Check(projection.TryGetEntity(original[i].Id, out entities[i]), "Missing imported UUID.");
            if (stride == 0 || i % stride != 0) continue;
            owned.Add(original[i].Id);
            world.Add(entities[i], new Velocity(1, -2, 3));
        }
        var ids = owned.ToArray();
        SceneProjection.Selection? selected = null;
        long setupTime = 0, setupBytes = 0;
        if (variant == "selected")
        {
            long initialBytes = GC.GetAllocatedBytesForCurrentThread();
            long setup = Stopwatch.GetTimestamp();
            selected = projection.Select(ids);
            setupTime = Stopwatch.GetTimestamp() - setup;
            setupBytes = GC.GetAllocatedBytesForCurrentThread() - initialBytes;
        }

        var simulated = new long[Frames];
        var projected = new long[Frames];
        var total = new long[Frames];
        var allocated = new long[Frames];
        uint checksum = 2166136261;
        for (int frame = 0; frame < Warmup + Frames; ++frame)
        {
            if (reverse) scene.Entities.Reverse();
            ulong revision = world.Revision;
            long baseline = GC.GetAllocatedBytesForCurrentThread();
            long start = Stopwatch.GetTimestamp();
            movement.Step(.25f);
            long moved = Stopwatch.GetTimestamp();
            if (selected == null) projection.Apply();
            else selected.Apply();
            long end = Stopwatch.GetTimestamp();
            long bytes = GC.GetAllocatedBytesForCurrentThread() - baseline;
            // Movement performs one writable query, including frames with no matching entities.
            Check(world.Revision == revision + 1, "Projection changed the world revision.");
            for (int i = 0; i < n; ++i)
            {
                float t = stride != 0 && i % stride == 0 ? (frame + 1) * .25f : 0;
                var expected = new Position(i + t, -i - 2 * t, i % 19 + 3 * t);
                var p = original[i].Transform.Position;
                Check(world.Get<Position>(entities[i]) == expected && new Position(p.x, p.y, p.z) == expected,
                    "Projected position or source identity changed.");
                checksum = Mix(Mix(Mix(checksum, p.x), p.y), p.z);
            }
            int j = frame - Warmup;
            if (j < 0) continue;
            simulated[j] = Ns(moved - start);
            projected[j] = Ns(end - moved);
            total[j] = Ns(end - start);
            allocated[j] = bytes;
        }

        Console.WriteLine("EXEC_RESULT " + JsonSerializer.Serialize(new
        {
            @case = workload, n, workers, variant, participants = 1, checksum = $"{ids.Length}/{checksum:x8}",
            checks = new { verified = true, frames = Frames, matches = ids.Length, reverse },
            metrics = new
            {
                first_select_ns = new[] { Ns(setupTime) }, first_select_bytes = new[] { setupBytes },
                total_ns = total, movement_ns = simulated, projection_ns = projected, owner_bytes = allocated
            }
        }));
    }

    private static long Ns(long ticks) => (long)(ticks * (1e9 / Stopwatch.Frequency));
    private static uint Mix(uint hash, float value) => unchecked((hash ^ BitConverter.SingleToUInt32Bits(value)) * 16777619);
}
