using System.Diagnostics;
using System.Reflection;
using Cascaded.Ecs;
using EcsGame;
using Scripting.Managed.Scene;
using Entity = Cascaded.Ecs.Entity;
using SceneModel = Scripting.Managed.Scene.Scene;
using static ThreadManagedBench.Program;

namespace ThreadManagedBench;

internal static class EcsInput
{
    internal static Entity[] Populate(World world, int n)
    {
        var rows = new Entity[n];
        for (int i = 0; i < n; ++i)
        {
            var entity = rows[i] = world.Create();
            Check(entity.Slot == i, "Expected a dense fresh world.");
            world.Add(entity, new Position(i % 61 - 30, 14 - i % 29, i % 37 - 18));
            world.Add(entity, new Velocity(i % 13 + 1, i % 19 - 9, 7 - i % 17));
        }
        return rows;
    }

    internal static Position Step(int index, Position p, Velocity v, bool skew)
    {
        int count = skew && index % 16 == 0 ? 128 : 1;
        float dt = 1f / (64 * count);
        for (int j = 0; j < count; ++j)
            p = new(p.X + v.X * dt, p.Y + v.Y * dt, p.Z + v.Z * dt);
        return p;
    }

    internal static string Checksum(Entity[] entities, Position[] positions)
    {
        uint hash = 2166136261;
        void Mix(uint word) => hash = unchecked((hash ^ word) * 16777619);
        for (int i = 0; i < entities.Length; ++i)
        {
            Mix((uint)entities[i].Slot);
            var p = positions[i];
            Mix(BitConverter.SingleToUInt32Bits(p.X));
            Mix(BitConverter.SingleToUInt32Bits(p.Y));
            Mix(BitConverter.SingleToUInt32Bits(p.Z));
        }
        return hash.ToString("x8");
    }

    // Test-only export. Do not expose internal generation counters through the public package.
    internal static void Export(string path)
    {
        const BindingFlags flags = BindingFlags.Instance | BindingFlags.NonPublic;
        var identity = typeof(Entity).GetProperty("WorldIdentity", flags)!;
        var generation = typeof(Entity).GetProperty("Generation", flags)!;
        using var file = new BinaryWriter(File.Create(path));
        file.Write("ECS1"u8);
        foreach (int n in new[] { 0, 1025, 16384, 16385 })
        {
            SceneRuntime.Register(SceneModel.Create($"export {n}"));
            using var world = new World();
            var entities = Populate(world, n);
            var positions = new Position[n];
            var start = Stopwatch.GetTimestamp();
            using var bytes = new MemoryStream(52 * n);
            using var rows = new BinaryWriter(bytes);
            int i = 0;
            world.Read<Position, Velocity>((Entity e, in Position p, in Velocity v) =>
            {
                Check(e == entities[i], "Unexpected snapshot order.");
                rows.Write((long)identity.GetValue(e)!);
                rows.Write(e.Slot);
                rows.Write((uint)generation.GetValue(e)!);
                rows.Write(p.X); rows.Write(p.Y); rows.Write(p.Z);
                rows.Write(v.X); rows.Write(v.Y); rows.Write(v.Z);
                // Independent one-step reference. All substeps are exactly representable.
                var expected = positions[i++] = new Position(p.X + v.X / 64, p.Y + v.Y / 64, p.Z + v.Z / 64);
                rows.Write(expected.X); rows.Write(expected.Y); rows.Write(expected.Z);
            });
            long exportNs = (long)Stopwatch.GetElapsedTime(start).TotalNanoseconds;
            Check(i == n && bytes.Length == n * 52L, "Partial ECS export.");
            file.Write(n);
            file.Write(world.Revision);
            file.Write(exportNs);
            file.Write(bytes.GetBuffer(), 0, (int)bytes.Length);
            Console.WriteLine($"n={n} revision={world.Revision} export_ns={exportNs} checksum={Checksum(entities, positions)}");
            SceneRuntime.Unregister();
        }
    }

    internal static void Reject(WorkerHost host)
    {
        var limit = TimeSpan.FromSeconds(5);
        foreach (string fault in new[] { "velocity", "reuse", "scene", "exception", "cancel" })
        {
            using var world = new World();
            using var cancel = new CancellationTokenSource();
            using var release = new ManualResetEventSlim();
            using var entered = new ManualResetEventSlim();
            SceneRuntime.Register(SceneModel.Create(fault));
            var scope = SceneRuntime.Active.Tasks;
            var entities = Populate(world, 17);
            var captured = (Entity[])entities.Clone();
            var input = entities.Select(e => (p: world.Get<Position>(e), v: world.Get<Velocity>(e))).ToArray();
            var revision = world.Revision;
            var results = new Position[input.Length];
            async Task Block(int first, int end, bool gate)
            {
                await scope.SwitchToWorker(cancel.Token);
                Check(host.IsCurrentWorker, "Unexpected ECS worker.");
                if (gate)
                {
                    entered.Set();
                    Check(release.Wait(limit), "ECS gate timeout.");
                    if (fault == "exception") throw new FormatException("injected");
                    cancel.Token.ThrowIfCancellationRequested();
                }
                for (int i = first; i < end; ++i)
                    results[i] = Step(i, input[i].p, input[i].v, false);
            }

            // At least one block must have produced a valid result before invalidation.
            var completed = Block(0, 8, false);
            if (host.Count == 1) completed.WaitAsync(limit).GetAwaiter().GetResult();
            var pending = Block(8, results.Length, true);
            try
            {
                Check(entered.Wait(limit), "ECS block did not start.");
                completed.WaitAsync(limit).GetAwaiter().GetResult();
                switch (fault)
                {
                    case "velocity":
                        world.Set(entities[^1], new Velocity(101, 0, 0));
                        break;
                    case "reuse":
                        var stale = entities[^1];
                        world.Destroy(stale);
                        var replacement = entities[^1] = world.Create();
                        Check(replacement.Slot == stale.Slot && !world.IsAlive(stale), "No slot reuse.");
                        world.Add(replacement, new Position(777, 0, 0));
                        world.Add(replacement, new Velocity(5, 0, 0));
                        break;
                    case "scene":
                        SceneRuntime.Register(SceneModel.Create("replacement"));
                        Check(scope.Token.IsCancellationRequested, "Old scope remained open.");
                        break;
                    case "cancel": cancel.Cancel(); break;
                }
            }
            finally { release.Set(); }

            var saved = entities.Select(e => world.Get<Position>(e)).ToArray();
            ulong before = world.Revision;
            bool committed = false;
            try
            {
                pending.WaitAsync(limit).GetAwaiter().GetResult();
                Check(fault is not ("exception" or "cancel"), "Missing failed batch.");
                committed = EcsWorkload.Commit(scope, world, revision, captured, results, cancel.Token);
            }
            catch (FormatException e) when (fault == "exception" && e.Message == "injected") { }
            catch (OperationCanceledException) when (fault == "cancel" && pending.IsCanceled) { }
            Check(!committed && world.Revision == before && saved.SequenceEqual(entities.Select(e => world.Get<Position>(e))),
                  $"Partial ECS write after {fault}.");

            var current = SceneRuntime.Active.Tasks;
            var fresh = entities.Select(e => (e.Slot, p: world.Get<Position>(e), v: world.Get<Velocity>(e))).ToArray();
            var retry = current.ParallelMapAsync(fresh, (entry, _) => Step(entry.Slot, entry.p, entry.v, false))
                               .WaitAsync(limit).GetAwaiter().GetResult();
            Check(EcsWorkload.Commit(current, world, before, entities, retry, default) &&
                  world.Revision == before + (ulong)entities.Length &&
                  retry.SequenceEqual(entities.Select(e => world.Get<Position>(e))), "Recovery did not commit.");
            SceneRuntime.Unregister();
            Check(SpinWait.SpinUntil(() => WorkerHost.Pending() == (0, 0, 0) && WorkerHost.Publishing == 0, limit),
                  "Stale ECS owner.");
            Console.WriteLine($"PASS {fault} writes=0 recovery={retry.Length}");
        }
    }
}
