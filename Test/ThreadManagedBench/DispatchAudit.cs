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
        int workers = host.Count;
        int factor = variant switch
        {
            "run" or "switch" or "map" or "loop" => 0,
            "map1" or "map2" or "map4" or "map8" => variant[^1] - '0',
            _ => throw new ArgumentException("Unknown dispatch variant.")
        };
        if (factor != 0)
        {
            host.SetMapFactor(factor);
            Check(host.Count == workers * factor, "Incorrect test partition budget.");
        }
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

            if (factor != 0)
            {
                CheckFailure(scene.Tasks);
                foreach (var load in new[] { "light", "compute", "cluster", "striped" })
                    foreach (int n in new[] { 64, 256, 1024 })
                        Measure(host, scene.Tasks, variant, n, load, workers, factor);
            }
            else
                foreach (var load in new[] { "light", "compute" })
                    foreach (int n in new[] { 1, 4, 16, 64, 256 })
                        Measure(host, scene.Tasks, variant, n, load, workers, factor);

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
            "map" or "map1" or "map2" or "map4" or "map8" => scope.ParallelMapAsync(input, work, token),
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

    private static void CheckFailure(ScriptTaskScope scope)
    {
        var failure = new ApplicationException("map sentinel");
        var job = scope.ParallelMapAsync(Enumerable.Range(0, 257).ToArray(),
            (i, _) => i == 0 ? throw failure : i);
        try { job.GetAwaiter().GetResult(); }
        catch (ApplicationException ex) when (ex == failure && job.IsFaulted) { Drain(); return; }
        throw new InvalidOperationException("Map fault was lost.");
    }

    private static int VerifyBlocks(int[] input, CancellationToken[] tokens, uint[] threads, int budget)
    {
        int size = 1 + (input.Length - 1) / Math.Min(input.Length, budget);
        var blocks = new HashSet<CancellationToken>();
        for (int i = 0; i < input.Length; ++i)
        {
            int first = input[i - i % size];
            var token = tokens[input[i]];
            Check(token.CanBeCanceled && token == tokens[first] && threads[input[i]] == threads[first] &&
                (i % size != 0 || blocks.Add(token)), "Unexpected map block boundary.");
        }
        return blocks.Count;
    }

    private static void Measure(WorkerHost host, ScriptTaskScope scope, string variant, int n, string load,
        int workers, int factor)
    {
        int[] input = Enumerable.Range(0, n).ToArray();
        if (load == "striped")
        {
            // Identical values and per-value cost as cluster, one expensive item per eight inputs.
            int light = n / 8;
            for (int i = 0; i < n; ++i) input[i] = i % 8 == 0 ? i / 8 : light++;
        }
        int iterations = load == "light" ? 1 : 8192;
        bool skew = load is "cluster" or "striped";
        uint owner = GetCurrentThreadId();
        Func<int, CancellationToken, uint> work = skew
            ? (i, _) => Compute(i, i < n / 8 ? 8192 : 1)
            : (i, _) => Compute(i, iterations);
        var expected = input.Select(i => Compute(i, skew && i >= n / 8 ? 1 : iterations)).ToArray();
        var visits = new int[n];
        var threads = new uint[n];
        var tokens = new CancellationToken[n];
        var dispatch = new long[Rounds];
        var wait = new long[Rounds];
        var total = new long[Rounds];
        var ownerBytes = new long[Rounds];
        var processBytes = new long[Rounds];

        // Separate probe: the timed delegates do not make interop calls or increment diagnostic counters.
        var probe = Start(variant, scope, input, (i, ct) =>
        {
            Check(host.IsCurrentWorker, "Ineligible worker.");
            tokens[i] = ct;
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
            case "boundary" when factor != 0: tokens[0] = default; break;
            default: throw new ArgumentException("Unknown audit fault.");
        }
        Check(visits.All(v => v == 1) && threads.All(t => t != 0 && t != owner) &&
            probe.AsSpan().SequenceEqual(expected), "Dispatch probe result, affinity or coverage failed.");
        int participants = threads.Distinct().Count();
        Check(participants <= workers && (variant != "loop" || participants == 1), "Wrong participant count.");
        int blocks = factor == 0 ? 0 : VerifyBlocks(input, tokens, threads, workers * factor);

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
            @case = load, n, workers, variant, participants,
            checksum = expected.Sum(v => (long)v),
            checks = new { worker_only = true, exact = true, expired = true, canceled = true, drained = true,
                iterations, heavy_items = skew ? n / 8 : iterations == 1 ? 0 : n,
                boundaries = factor != 0, blocks, factor },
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
