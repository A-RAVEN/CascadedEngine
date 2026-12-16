using System.Diagnostics;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;
using static ThreadManagedBench.Program;

namespace ThreadManagedBench;

internal static class DispatchAudit
{
    private const int Warmup = 5, Rounds = 40;

    internal static void Run(WorkerHost host, string variant)
    {
        Check(variant is "run" or "switch" or "map" or "loop", "Unknown dispatch variant.");
        using var watchdog = new Timer(_ =>
        {
            Console.Error.WriteLine("Timed out during dispatch audit.");
            Environment.Exit(1);
        }, null, TimeSpan.FromSeconds(45), Timeout.InfiniteTimeSpan);
        var retired = SceneModel.Create("dispatch-retired");
        SceneRuntime.Register(retired);
        var previous = retired.Tasks;
        SceneRuntime.Unregister();
        var scene = SceneModel.Create("dispatch");
        SceneRuntime.Register(scene);
        try
        {
            int calls = 0;
            uint Unexpected(int i, CancellationToken _) { Interlocked.Increment(ref calls); return (uint)i; }
            using var canceled = new CancellationTokenSource();
            canceled.Cancel();
            Reject(previous, default, false);
            Reject(scene.Tasks, canceled.Token, false);
            Check(!previous.TryCommit(() => ++calls), "Retired scope admitted a write.");
            if (host.Count == 0) Reject(scene.Tasks, default, true);
            Drain();
            Check(calls == 0, "Rejected work entered a callback.");
            if (host.Count == 0)
            {
                Console.WriteLine($"PASS zero workers, canceled and retired scope: {variant}");
                return;
            }

            foreach (int iterations in new[] { 1, 8192 })
                foreach (int n in new[] { 1, 4, 16, 64, 256 })
                    Measure(host, scene.Tasks, variant, n, iterations);

            void Reject(ScriptTaskScope scope, CancellationToken token, bool zero)
            {
                var task = Start(variant, scope, [0, 1], Unexpected, token);
                try { task.GetAwaiter().GetResult(); }
                catch (OperationCanceledException) when (!zero && task.IsCanceled) { return; }
                catch (InvalidOperationException) when (zero && task.IsFaulted) { return; }
                throw new InvalidOperationException("Expected failed or canceled background work.");
            }
        }
        finally
        {
            SceneRuntime.Unregister();
            Drain();
        }
    }

    private static Task<uint[]> Start(string variant, ScriptTaskScope scope, int[] input,
        Func<int, CancellationToken, uint> work, CancellationToken token)
        => variant switch
        {
            "map" => scope.ParallelMapAsync(input, work, token),
            "loop" => Loop(scope, input, work, token),
            "run" => RunItems(scope, input, work, token),
            "switch" => SwitchItems(scope, input, work, token),
            _ => throw new ArgumentException(nameof(variant))
        };

    // Keep closure creation local to the method under measurement.
    private static Task<uint[]> Loop(ScriptTaskScope scope, int[] input,
        Func<int, CancellationToken, uint> work, CancellationToken token) =>
        scope.RunAsync(ct =>
        {
            var output = new uint[input.Length];
            foreach (int i in input) output[i] = work(i, ct);
            return output;
        }, token: token);

    private static Task<uint[]> RunItems(ScriptTaskScope scope, int[] input,
        Func<int, CancellationToken, uint> work, CancellationToken token)
    {
        var tasks = new Task<uint>[input.Length];
        foreach (int i in input) tasks[i] = scope.RunAsync(ct => work(i, ct), token: token);
        return Task.WhenAll(tasks);
    }

    private static Task<uint[]> SwitchItems(ScriptTaskScope scope, int[] input,
        Func<int, CancellationToken, uint> work, CancellationToken token)
    {
        var tasks = new Task<uint>[input.Length];
        foreach (int i in input) tasks[i] = Switch(i);
        return Task.WhenAll(tasks);

        async Task<uint> Switch(int i)
        {
            await scope.SwitchToWorker(token);
            return work(i, token);
        }
    }

    private static void Measure(WorkerHost host, ScriptTaskScope scope, string variant, int n, int iterations)
    {
        int[] input = Enumerable.Range(0, n).ToArray();
        uint owner = GetCurrentThreadId();
        Func<int, CancellationToken, uint> work = (i, _) => Compute(i, iterations);
        var expected = input.Select(i => Compute(i, iterations)).ToArray();
        var visits = new int[n];
        var threads = new uint[n];
        var dispatch = new long[Rounds];
        var wait = new long[Rounds];
        var total = new long[Rounds];
        var ownerBytes = new long[Rounds];
        var processBytes = new long[Rounds];

        // Separate probe: the timed delegates do not make interop calls or increment diagnostic counters.
        var probe = Start(variant, scope, input, (i, ct) =>
        {
            Check(host.IsCurrentWorker, "Ineligible worker.");
            threads[i] = GetCurrentThreadId();
            Interlocked.Increment(ref visits[i]);
            return work(i, ct);
        }, default).GetAwaiter().GetResult();
        Drain();
        switch (Environment.GetEnvironmentVariable("CA_DISPATCH_FAULT"))
        {
            case null: break;
            case "duplicate": visits[0]++; break;
            case "missing": visits[0]--; break;
            case "affinity": threads[0] = owner; break;
            case "result": probe[0] ^= 1; break;
            default: throw new ArgumentException("Unknown audit fault.");
        }
        Check(visits.All(v => v == 1) && threads.All(t => t != 0 && t != owner) &&
            probe.AsSpan().SequenceEqual(expected), "Dispatch probe result, affinity or coverage failed.");
        int participants = threads.Distinct().Count();
        Check(participants <= host.Count && (variant != "loop" || participants == 1), "Wrong participant count.");

        for (int round = -Warmup; round < Rounds; ++round)
        {
            long before = GC.GetTotalAllocatedBytes(precise: true);
            long caller = GC.GetAllocatedBytesForCurrentThread();
            long start = Stopwatch.GetTimestamp();
            var task = Start(variant, scope, input, work, default);
            long sent = Stopwatch.GetTimestamp();
            var result = task.GetAwaiter().GetResult();
            long end = Stopwatch.GetTimestamp();
            long callerDelta = GC.GetAllocatedBytesForCurrentThread() - caller;
            long allDelta = GC.GetTotalAllocatedBytes(precise: true) - before;
            Check(result.AsSpan().SequenceEqual(expected), "Incorrect timed result.");
            Drain();
            if (round < 0) continue;
            dispatch[round] = Ns(sent - start);
            wait[round] = Ns(end - sent);
            total[round] = Ns(end - start);
            ownerBytes[round] = callerDelta;
            processBytes[round] = allDelta;
        }
        Console.WriteLine("EXEC_RESULT " + JsonSerializer.Serialize(new
        {
            @case = iterations == 1 ? "light" : "compute", n, workers = host.Count, variant, participants,
            checksum = expected.Sum(v => (long)v),
            checks = new { worker_only = true, exact = true, expired = true, canceled = true, drained = true, iterations },
            metrics = new { dispatch_ns = dispatch, wait_ns = wait, total_ns = total,
                owner_bytes = ownerBytes, process_bytes = processBytes }
        }));
    }

    private static void Drain() => Check(SpinWait.SpinUntil(() =>
        WorkerHost.Pending() == (0, 0, 0) && WorkerHost.Publishing == 0, TimeSpan.FromSeconds(5)),
        "Bridge did not drain.");

    private static uint Compute(int index, int iterations)
    {
        uint value = (uint)index + 1;
        for (int i = 0; i < iterations; ++i)
            value = unchecked((value ^ (value >> 13)) * 0x85ebca6bU + 0x9e3779b9U);
        return value;
    }

    private static long Ns(long ticks) => (long)(ticks * (1e9 / Stopwatch.Frequency));
}
