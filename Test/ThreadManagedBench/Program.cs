using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace ThreadManagedBench;

internal static class Program
{
    private static readonly TimeSpan Limit = TimeSpan.FromSeconds(15);
    private enum Method { Direct, Run, Serial, Map }
    private enum Load { Empty, Light, Skew }
    private readonly record struct Sample(long ElapsedNs, long CallerBytes, long ProcessBytes, int Gen0, int Gen1, int Gen2);

    [DllImport("kernel32.dll")]
    internal static extern uint GetCurrentThreadId();

    private static int Main(string[] args)
    {
        string mode = args.Length > 2 ? args[2] : "";
        if (args.Length < 2 || !uint.TryParse(args[1], out uint requested) || requested > 64 ||
            (mode is "export-ecs" or "resource-serial" or "resource-switch" or "resource-packed" or "dispatch" ? args.Length != 4 : args.Length > 3) ||
            mode is not ("" or "missing" or "duplicate" or "affinity" or "continuation" or "awaiters"
                or "factory" or "composition" or "batch" or "direct" or "map" or "switch" or "export-ecs" or "reject-ecs"
                or "resource-serial" or "resource-switch" or "resource-packed" or "dispatch"))
        {
            Console.Error.WriteLine("Usage: ThreadManagedBench <WorkerTestHost.dll> <workers> [missing|duplicate|affinity|continuation|awaiters|factory|composition|batch|direct|map|switch|export-ecs <file>|reject-ecs|resource-serial <dll>|resource-switch <dll>|resource-packed <dll>|dispatch run|switch|map|loop|map1|map2|map4|map8]");
            return 2;
        }

        try
        {
            using var host = new WorkerHost(args[0], requested);
            bool continuation = args.Length == 3 && args[2] == "continuation";
            bool awaiters = args.Length == 3 && args[2] == "awaiters";
            host.Start(continuationChecks: continuation || awaiters);
            Check(host.Count == requested && !host.IsCurrentWorker, "Unexpected worker capacity or owner thread.");
            if (mode == "dispatch") { DispatchAudit.Run(host, args[3]); return 0; }
            if (mode == "export-ecs") { EcsInput.Export(args[3]); return 0; }
            if (mode is "resource-serial" or "resource-switch" or "resource-packed") { ResourceWorkload.Run(host, mode, args[3]); return 0; }
            if (mode == "reject-ecs") { EcsInput.Reject(host); return 0; }
            if (mode is "batch" or "direct" or "map" or "switch") { EcsWorkload.Run(host, mode); return 0; }
            if (continuation)
            {
                ContinuationChecks.Run(host);
                return 0;
            }
            if (awaiters)
            {
                AwaiterChecks.Run(host);
                return 0;
            }
            if (args.Length == 3 && args[2] is "factory" or "composition")
            {
                CompositionChecks.Run(host, args[2]);
                return 0;
            }
            SceneRuntime.Register(SceneModel.Create("thread throughput"));
            var scope = SceneRuntime.Active.Tasks;
            int workers = host.Count;
            var sizes = new SortedSet<int> { 1, Math.Max(1, workers - 1), Math.Max(1, workers), 31, 1024 };
            foreach (var load in Enum.GetValues<Load>())
            foreach (int n in sizes)
            foreach (var method in Enum.GetValues<Method>())
            {
                if (workers == 0 && method != Method.Direct) continue;
                var faultMethod = workers == 0 ? Method.Direct : Method.Run;
                Measure(host, scope, method, load, n, workers, args.Length == 3 && method == faultMethod ? args[2] : null);
            }

            host.BeginClose();
            host.EndClose();
            if (workers != 0)
                for (int round = -3; round < 12; ++round)
                    MeasureClose(host, workers, round);
            return 0;
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine(ex);
            return 1;
        }
    }

    private static void Measure(WorkerHost host, ScriptTaskScope scope, Method method, Load load, int n,
        int workers, string? fault)
    {
        string name = $"cs-{method.ToString().ToLowerInvariant()}-{load.ToString().ToLowerInvariant()}";
        Console.Error.WriteLine($"stage {name} n={n}");
        var input = Enumerable.Range(0, n).ToArray();
        var expected = input.Select(i => Compute(i, load)).ToArray();
        var directResult = method == Method.Direct ? new uint[n] : Array.Empty<uint>();
        int loops = method == Method.Direct && n < 64 ? 256 : 1;
        long checksum = expected.Sum(static value => (long)value);
        var lane = method == Method.Serial ? scope.CreateSerialExecutor() : null;
        Func<int, CancellationToken, uint> compute = (index, _) => Compute(index, load);
        var sample = Time();
        uint owner = GetCurrentThreadId();
        uint[] checkedThreads = Verify(host, scope, method, input, expected, compute, lane, directResult, owner, fault);

        for (int round = -3; round < 12; ++round)
        {
            if (round != -3) sample = Time();
            WriteRow(new
            {
                @case = name, n, ns = (sample.ElapsedNs + loops / 2) / loops, phase = Phase(round), checksum, workers,
                loops, elapsed_ns = sample.ElapsedNs,
                queue = method == Method.Direct ? "caller" : method == Method.Serial ? "EngineWorkers:serial" : "EngineWorkers",
                checked_main = checkedThreads.Contains(owner) ? 1 : 0,
                checked_threads = checkedThreads,
                allocated_caller_bytes = sample.CallerBytes,
                allocated_process_bytes = sample.ProcessBytes,
                gc_gen0 = sample.Gen0, gc_gen1 = sample.Gen1, gc_gen2 = sample.Gen2,
            });
        }

        Sample Time()
        {
            for (int i = 0; i < directResult.Length; ++i) directResult[i] = ~expected[i];
            int gen0 = GC.CollectionCount(0), gen1 = GC.CollectionCount(1), gen2 = GC.CollectionCount(2);
            long process = GC.GetTotalAllocatedBytes(precise: true);
            long caller = GC.GetAllocatedBytesForCurrentThread();
            uint[] actual = directResult;
            long start = Stopwatch.GetTimestamp();
            for (int i = 0; i < loops; ++i) actual = Execute(scope, method, input, compute, lane, directResult);
            long ns = Nanoseconds(start, Stopwatch.GetTimestamp());
            long callerBytes = GC.GetAllocatedBytesForCurrentThread() - caller;
            long processBytes = GC.GetTotalAllocatedBytes(precise: true) - process;
            Check(ns >= loops, "Elapsed sample was below the clock's resolution.");
            Check(actual.AsSpan().SequenceEqual(expected), $"{name} n={n} returned an incorrect result.");
            return new Sample(ns, callerBytes, processBytes, GC.CollectionCount(0) - gen0,
                GC.CollectionCount(1) - gen1, GC.CollectionCount(2) - gen2);
        }
    }

    private static uint[] Verify(WorkerHost host, ScriptTaskScope scope, Method method, int[] input,
        uint[] expected, Func<int, CancellationToken, uint> compute, ScriptExecutor? lane, uint[] directResult,
        uint owner, string? fault)
    {
        var counts = new int[input.Length];
        var ids = new uint[input.Length];
        int inSerial = 0, serialIndex = -1;
        var actual = Execute(scope, method, input, (i, ct) =>
        {
            if (i == 0 && fault == "missing") return 0;
            if (i == 0 && fault == "duplicate") Observe(i, ct);
            if (i == 0 && fault == "affinity") return Wait(Task.Run(() => Observe(i, ct)));
            return Observe(i, ct);
        }, lane, directResult);
        Check(counts.All(static count => count == 1) && actual.AsSpan().SequenceEqual(expected),
            "Incorrect coverage or result order in the verification pass.");
        return ids.Distinct().Order().ToArray();

        uint Observe(int i, CancellationToken ct)
        {
            if ((uint)i >= counts.Length) throw new InvalidOperationException($"Unexpected index {i}.");
            uint thread = GetCurrentThreadId();
            Check(method == Method.Direct ? thread == owner && !host.IsCurrentWorker :
                thread != owner && host.IsCurrentWorker, $"Unauthorized execution on thread {thread}.");
            if (method == Method.Serial)
                Check(Interlocked.Increment(ref inSerial) == 1 && Interlocked.Increment(ref serialIndex) == i,
                    "Serial lane callbacks overlapped or ran out of order.");
            try
            {
                Interlocked.Increment(ref counts[i]);
                ids[i] = thread;
                return compute(i, ct);
            }
            finally
            {
                if (method == Method.Serial) Interlocked.Decrement(ref inSerial);
            }
        }
    }

    private static uint[] Execute(ScriptTaskScope scope, Method method, int[] input,
        Func<int, CancellationToken, uint> work, ScriptExecutor? lane, uint[] directResult)
    {
        if (method == Method.Map) return Wait(scope.ParallelMapAsync(input, work));
        if (method == Method.Direct)
        {
            foreach (int i in input) directResult[i] = work(i, default);
            return directResult;
        }

        var pending = new Task<uint>[input.Length];
        foreach (int i in input) pending[i] = scope.RunAsync(ct => work(i, ct), lane);
        return Wait(Task.WhenAll(pending));
    }

    private static void MeasureClose(WorkerHost host, int workers, int round)
    {
        const int n = 18;
        Console.Error.WriteLine($"stage cs-close n={n} round={round}");
        host.Start();
        var scene = SceneModel.Create("thread close");
        SceneRuntime.Register(scene);
        var scope = scene.Tasks;
        var lane = scope.CreateSerialExecutor();
        var tasks = new Task<int>[n];
        var reason = new FormatException("controlled callback failure");
        tasks[0] = scope.RunAsync(_ => 7, lane);
        tasks[1] = scope.RunAsync<int>(_ => throw reason, lane);
        Check(Wait(tasks[0]) == 7, "The successful callback did not settle.");
        try { Wait(tasks[1]); }
        catch (FormatException ex) when (ReferenceEquals(reason, ex)) { }
        Check(tasks[1].IsFaulted, "The intentionally failed callback did not fault.");

        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        int staleWrites = 0, skippedCalls = 0;
        tasks[2] = scope.RunAsync(ct =>
        {
            Check(host.IsCurrentWorker, "The held callback ran outside the worker pool.");
            entered.Set();
            Check(release.Wait(Limit), "Timed out waiting for the close signal.");
            Check(!scope.TryCommit(() => ++staleWrites), "A stopped scene accepted a write.");
            ct.ThrowIfCancellationRequested();
            return -1;
        }, lane);

        long start, canceledAt;
        try
        {
            Check(entered.Wait(Limit), "The held callback did not start.");
            for (int i = 3; i < n; ++i)
                tasks[i] = scope.RunAsync(_ => Interlocked.Increment(ref skippedCalls), lane);
            Check(tasks.Skip(2).All(static task => !task.IsCompleted) && WorkerHost.Pending().Retained == n - 2,
                "Expected one held callback and the rest queued behind its serial lane.");
            start = Stopwatch.GetTimestamp();
            host.BeginClose();
            canceledAt = Stopwatch.GetTimestamp();
        }
        finally { release.Set(); }
        host.EndClose();
        long end = Stopwatch.GetTimestamp();

        var rejected = scope.RunAsync(_ => Interlocked.Increment(ref staleWrites));
        var remaining = WorkerHost.Pending();
        int succeeded = tasks.Count(static task => task.IsCompletedSuccessfully);
        int failed = tasks.Count(static task => task.IsFaulted);
        int canceled = tasks.Count(static task => task.IsCanceled);
        Check(scope.Token.IsCancellationRequested && SceneRuntime.Active == null && staleWrites == 0 &&
            skippedCalls == 0 && rejected.IsCanceled && succeeded == 1 && failed == 1 && canceled == n - 2 &&
            remaining == (0, 0, 0), "Close left unsettled tasks, retained references or stale writes.");

        WriteRow(new
        {
            @case = "cs-close", n, ns = Nanoseconds(start, end), phase = Phase(round), checksum = tasks[0].Result, workers,
            admitted = n, succeeded, failed, canceled, rejected = 1, retained = remaining.Retained,
            running = remaining.Running, managed_operations = remaining.ManagedOperations,
            stale_writes = staleWrites, cancel_ns = Nanoseconds(start, canceledAt),
        });
    }

    // Keep the index, seed and arithmetic identical to the native Throughput entry.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static uint Compute(int index, Load load)
    {
        uint x = (uint)index ^ 0x24681357u;
        uint steps = load == Load.Empty ? 0u : load == Load.Skew && index % 16 == 0 ? 2048u : 48u;
        for (uint k = 0; k < steps; ++k) x = unchecked((x ^ (x >> 13)) * 0x9e3779b1u + k);
        return x;
    }

    private static long Nanoseconds(long start, long end) =>
        (long)((end - start) * (1_000_000_000d / Stopwatch.Frequency));
    private static string Phase(int round) => round == -3 ? "cold" : round < 0 ? "warmup" : "stable";
    private static T Wait<T>(Task<T> task) => task.WaitAsync(Limit).GetAwaiter().GetResult();
    private static void WriteRow<T>(T row) => Console.WriteLine(JsonSerializer.Serialize(row));

    internal static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }
}
