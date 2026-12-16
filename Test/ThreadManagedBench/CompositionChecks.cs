using System.Buffers;
using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Scene;
using static ThreadManagedBench.Program;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace ThreadManagedBench;

internal static class CompositionChecks
{
    private const int WarmupCount = 48;
    private const int SampleCount = 256;
    private static readonly TimeSpan Limit = TimeSpan.FromSeconds(5);
    private static readonly uint[] Input = { 0x13579bdfu, 0x2468ace1u };
    private static readonly uint Expected = Join(Transform(Input[0]), Transform(Input[1]));

    internal static void Run(WorkerHost host, string variant)
    {
        int workers = host.Count;
        Check(workers >= 2, "The held-branch correctness check needs two background workers.");
        bool composed = variant == "composition";
        using var watchdog = new Timer(_ =>
        {
            Console.Error.WriteLine($"Managed {variant} composition checks timed out.");
            Environment.Exit(1);
        }, null, TimeSpan.FromSeconds(45), Timeout.InfiniteTimeSpan);

        var checks = Verify(host, composed);
        var batch = Activate(host, "composition samples");
        for (int i = 0; i < WarmupCount; ++i) MeasureBatch(host, composed, batch);
        WaitDrained(batch.Owner);

        var times = new long[SampleCount];
        var participants = new HashSet<uint>(workers);
        int stableBranches = 0, stableCommits = 0;
        long allocatedBefore = GC.GetTotalAllocatedBytes(precise: true);
        for (int i = 0; i < times.Length; ++i)
        {
            times[i] = MeasureBatch(host, composed, batch);
            participants.Add(batch.Threads[0]);
            participants.Add(batch.Threads[1]);
            stableBranches += batch.Branches[0] + batch.Branches[1];
            stableCommits += batch.Commits;
        }
        while (!batch.Owner.Idle) Thread.Yield();
        double allocated = (GC.GetTotalAllocatedBytes(precise: true) - allocatedBefore) / (double)times.Length;
        Check(double.IsFinite(allocated) && allocated >= 0 && participants.Count > 0 && participants.Count <= workers,
            "Invalid allocation or worker participation sample.");

        SceneRuntime.Unregister();
        WaitDrained(batch.Owner);
        var remaining = WorkerHost.Pending();
        checks["owners_remaining"] = batch.Owner.Idle ? 0 : 1;
        checks["callbacks_remaining"] = remaining.Retained;
        checks["running_remaining"] = remaining.Running;
        checks["managed_operations_remaining"] = remaining.ManagedOperations;
        checks["publishing_remaining"] = WorkerHost.Publishing;
        checks["stable_branches"] = stableBranches;
        checks["stable_commits"] = stableCommits;
        Console.WriteLine("EXEC_RESULT " + JsonSerializer.Serialize(new
        {
            @case = "join", variant, workers, participants = participants.Count, n = Input.Length,
            checksum = Expected.ToString("x8", CultureInfo.InvariantCulture),
            metrics = new { total_ns = times, allocated_bytes = new[] { allocated } }, checks,
        }));
    }

    // Each invocation is a fresh operation. Neither form starts either branch during construction.
    private static Func<CancellationToken, Task<uint>> Factory(Batch batch) => async token =>
    {
        token.ThrowIfCancellationRequested();
        var left = batch.Branch(0, token);
        var right = batch.Branch(1, token);
        uint[] pair = await Task.WhenAll(left, right).ConfigureAwait(false);
        return await batch.Commit(pair[0], pair[1], token).ConfigureAwait(false);
    };

    private readonly record struct DeferredJoin(
        Func<CancellationToken, Task<uint>> First,
        Func<CancellationToken, Task<uint>> Second,
        Func<uint, uint, CancellationToken, Task<uint>> Finish)
    {
        internal async Task<uint> Start(CancellationToken token)
        {
            token.ThrowIfCancellationRequested();
            uint[] pair = await Task.WhenAll(First(token), Second(token)).ConfigureAwait(false);
            return await Finish(pair[0], pair[1], token).ConfigureAwait(false);
        }
    }

    private static DeferredJoin Compose(Batch batch) =>
        new(token => batch.Branch(0, token), token => batch.Branch(1, token), batch.Commit);

    private static Func<CancellationToken, Task<uint>> Reusable(Batch batch, bool composed) =>
        composed ? Compose(batch).Start : Factory(batch);

    private static long MeasureBatch(WorkerHost host, bool composed, Batch batch)
    {
        batch.Reset();
        long start = Stopwatch.GetTimestamp();
        var task = composed ? Compose(batch).Start(default) : Factory(batch)(default);
        uint value = Finish(host, task);
        Check(value == Expected && batch.Value == Expected && batch.Commits == 1 &&
            batch.Branches[0] == 1 && batch.Branches[1] == 1, "A timed batch did not compute and commit exactly once.");
        long ns = (long)((batch.CommitTicks - start) * (1_000_000_000d / Stopwatch.Frequency));
        Check(ns > 0, "The measured commit did not follow construction.");
        return ns;
    }

    private static Dictionary<string, int> Verify(WorkerHost host, bool composed)
    {
        var batch = Activate(host, "composition verification");
        _ = Reusable(batch, composed);
        Check(batch.Branches.Sum() == 0 && batch.Commits == 0 && batch.Owner.Idle && host.PumpMain(1) == 0,
            "Discarding an unstarted description performed work.");
        int discardedBranches = batch.Branches.Sum(), discardedCommits = batch.Commits;

        var start = Reusable(batch, composed);
        int successes = 0;
        for (int i = 0; i < 2; ++i)
        {
            Check(Finish(host, start(default)) == Expected, "A reused description returned a different result.");
            ++successes;
        }
        WaitDrained(batch.Owner);
        Check(batch.Branches[0] == 2 && batch.Branches[1] == 2 && batch.Commits == 2,
            "The reusable description did not start and commit each invocation independently.");
        int successBranches = batch.Branches.Sum(), successCommits = batch.Commits;

        batch.Reset();
        using var canceled = new CancellationTokenSource();
        canceled.Cancel();
        var preCanceled = start(canceled.Token);
        Check(Expect<OperationCanceledException>(preCanceled).CancellationToken == canceled.Token && preCanceled.IsCanceled &&
            batch.Branches.Sum() == 0 && batch.Commits == 0 && host.PumpMain(1) == 0,
            "Starting with a canceled token ran work, committed or lost the token.");
        int canceledBeforeBranches = batch.Branches.Sum(), canceledBeforeCommits = batch.Commits;
        SceneRuntime.Unregister();
        WaitDrained(batch.Owner);

        using var failure = new HeldFailure();
        var failing = Activate(host, "composition failure", failure);
        var faulted = Reusable(failing, composed)(default);
        int heldDuringClose;
        try
        {
            Check(failure.Throwing.Wait(Limit), "The failing branch never reached its controlled exception.");
            Check(SpinWait.SpinUntil(() => WorkerHost.Pending() == (1, 1, 0) && WorkerHost.Publishing == 0, Limit),
                "The failing callback did not retire while its sibling held the resource.");
            Check(!faulted.IsCompleted && !failing.Owner.Idle, "The join or owner retired before the held sibling exited.");
            SceneRuntime.Unregister();
            Check(failing.Scope.Token.IsCancellationRequested && !failing.Scope.TryCommit(() => ++failing.Commits),
                "The closed scene still admitted a commit.");
            heldDuringClose = failure.Acquired - failure.Released;
            Check(heldDuringClose == 1 && !faulted.IsCompleted && !failing.Owner.Idle,
                "Closing released an in-flight resource or completed its join.");
        }
        finally { failure.Release.Set(); }
        var error = Expect<FormatException>(faulted);
        WaitDrained(failing.Owner);
        Check(ReferenceEquals(error, failure.Error) && faulted.IsFaulted && failing.Branches.Sum() == 2 && failing.Commits == 0 &&
            failure.Failed == 1 && failure.Canceled == 1 && failure.Acquired == 1 && failure.Released == 1 &&
            failure.ReleasedAfterClose == 1,
            "A partially failed batch lost its error, cancellation, branch or resource cleanup.");

        return new Dictionary<string, int>
        {
            ["discarded_branches"] = discardedBranches,
            ["discarded_commits"] = discardedCommits,
            ["starts"] = successes + (preCanceled.IsCanceled ? 1 : 0) + (faulted.IsFaulted ? 1 : 0),
            ["successes"] = successes,
            ["success_branches"] = successBranches,
            ["success_commits"] = successCommits,
            ["precanceled"] = preCanceled.IsCanceled ? 1 : 0,
            ["precanceled_branches"] = canceledBeforeBranches,
            ["precanceled_commits"] = canceledBeforeCommits,
            ["faulted"] = faulted.IsFaulted ? 1 : 0,
            ["failed_batch_branches"] = failing.Branches.Sum(),
            ["failed_branches"] = failure.Failed,
            ["canceled_branches"] = failure.Canceled,
            ["failed_commits"] = failing.Commits,
            ["resources_acquired"] = failure.Acquired,
            ["resources_released"] = failure.Released,
            ["held_during_close"] = heldDuringClose,
            ["release_after_close"] = failure.ReleasedAfterClose,
        };
    }

    private static Batch Activate(WorkerHost host, string name, HeldFailure? failure = null)
    {
        var scene = SceneModel.Create(name);
        SceneRuntime.Register(scene);
        var original = scene.Tasks;
        original.Close();
        // Standalone scenes have no loaded game assembly. Install an observed owner on the same activation gate.
        var owner = new ScriptWorkGroup();
        var scope = new ScriptTaskScope(original.DataGate, owner);
        scene.Activation = scope;
        return new Batch(host, scope, owner, failure);
    }

    private sealed class Batch(WorkerHost host, ScriptTaskScope scope, ScriptWorkGroup owner, HeldFailure? failure)
    {
        private readonly uint main = GetCurrentThreadId();
        internal ScriptTaskScope Scope => scope;
        internal ScriptWorkGroup Owner => owner;
        internal readonly int[] Branches = new int[Input.Length];
        internal readonly uint[] Threads = new uint[Input.Length];
        internal uint Value;
        internal int Commits;
        internal long CommitTicks;

        internal async Task<uint> Branch(int index, CancellationToken token)
        {
            await scope.SwitchToWorker(token);
            var thread = GetCurrentThreadId();
            Check(thread != main && host.IsCurrentWorker, "A compute branch resumed on an ineligible thread.");
            Interlocked.Increment(ref Branches[index]);
            Threads[index] = thread;
            failure?.BeforeCompute(index, scope.Token);
            return Transform(Input[index]);
        }

        internal async Task<uint> Commit(uint left, uint right, CancellationToken token)
        {
            await scope.SwitchToMainThread(token);
            Check(GetCurrentThreadId() == main && !host.IsCurrentWorker, "The join committed away from the owning main thread.");
            uint value = Join(left, right);
            Check(scope.TryCommit(() => { Value = value; ++Commits; }), "A successful join could not commit to the live scene.");
            CommitTicks = Stopwatch.GetTimestamp();
            return value;
        }

        internal void Reset()
        {
            Array.Clear(Branches);
            Array.Clear(Threads);
            Value = 0;
            Commits = 0;
            CommitTicks = 0;
        }
    }

    private sealed class HeldFailure : IDisposable
    {
        private readonly ManualResetEventSlim entered = new();
        internal readonly ManualResetEventSlim Throwing = new();
        internal readonly ManualResetEventSlim Release = new();
        internal readonly FormatException Error = new("Controlled branch failure.");
        internal int Acquired, Released, Failed, Canceled, ReleasedAfterClose;

        internal void BeforeCompute(int index, CancellationToken lifetime)
        {
            if (index == 0)
            {
                Check(entered.Wait(Limit), "The held branch did not acquire its resource.");
                Interlocked.Increment(ref Failed);
                Throwing.Set();
                throw Error;
            }

            uint[] buffer = ArrayPool<uint>.Shared.Rent(8);
            try
            {
                buffer[0] = Input[index];
                Interlocked.Increment(ref Acquired);
                entered.Set();
                Check(Release.Wait(Limit), "The held branch was not released.");
                Check(lifetime.IsCancellationRequested && buffer[0] == Input[index],
                    "The held branch lost its retained resource or did not observe scene cancellation.");
                Interlocked.Increment(ref Canceled);
                lifetime.ThrowIfCancellationRequested();
            }
            finally
            {
                ArrayPool<uint>.Shared.Return(buffer, clearArray: true);
                Interlocked.Increment(ref Released);
                if (lifetime.IsCancellationRequested) Interlocked.Increment(ref ReleasedAfterClose);
            }
        }

        public void Dispose()
        {
            entered.Dispose();
            Throwing.Dispose();
            Release.Dispose();
        }
    }

    private static uint Finish(WorkerHost host, Task<uint> task)
    {
        long deadline = Stopwatch.GetTimestamp() + 5 * Stopwatch.Frequency;
        int polls = 0;
        while (!task.IsCompleted)
        {
            if (host.PumpMain(1) == 0) Thread.Yield();
            if ((++polls & 63) == 0) Check(Stopwatch.GetTimestamp() < deadline, "The join did not reach its main commit.");
        }
        return task.GetAwaiter().GetResult();
    }

    private static void WaitDrained(ScriptWorkGroup owner) => Check(SpinWait.SpinUntil(() => owner.Idle &&
        WorkerHost.Publishing == 0 && WorkerHost.Pending() == (0, 0, 0), Limit), "A batch retained bridge or owner state.");

    private static T Expect<T>(Task task) where T : Exception
    {
        try { task.WaitAsync(Limit).GetAwaiter().GetResult(); }
        catch (T error) { return error; }
        throw new InvalidOperationException($"Expected {typeof(T).Name} from the joined batch.");
    }

    private static uint Join(uint left, uint right) => unchecked(left * 16777619u) ^ right;

    private static uint Transform(uint seed)
    {
        for (uint step = 0; step < 48; ++step) seed = unchecked((seed ^ (seed >> 13)) * 0x9e3779b1u + step);
        return seed;
    }
}
