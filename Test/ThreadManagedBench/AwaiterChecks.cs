using Scripting.Managed;
using Scripting.Managed.Scene;
using static ThreadManagedBench.Program;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace ThreadManagedBench;

internal static class AwaiterChecks
{
    private static readonly TimeSpan Limit = TimeSpan.FromSeconds(5);
    private static string stage = "startup";
    private enum Target { Main, Worker, Serial }

    internal static void Run(WorkerHost host)
    {
        using var watchdog = new Timer(_ =>
        {
            Console.Error.WriteLine($"Awaiter checks timed out during {Volatile.Read(ref stage)}.");
            Environment.Exit(1);
        }, null, TimeSpan.FromSeconds(40), Timeout.InfiniteTimeSpan);

        int workers = host.Count;
        Stage("explicit switches and ordinary await boundary");
        Affinity(host);
        if (workers > 0)
        {
            Stage("serial FIFO, reentry and queued cancellation");
            Serial(host);
        }
        Stage("rejected targets, callback exception and cancellation");
        Failure(host);
        Stage("scene replacement and stopped activation");
        ReplaceScene(host);
        Stage("stop after the last tick and restart");
        StopAndRestart(host);
        Console.WriteLine($"PASS managed awaiters (workers={workers})");
    }

    private static void Stage(string next)
    {
        Volatile.Write(ref stage, next);
        Console.Error.WriteLine($"stage {next}");
    }

    private static void Affinity(WorkerHost host)
    {
        var group = new ScriptWorkGroup();
        var scope = new ScriptTaskScope(new object(), group);
        int owner = Environment.CurrentManagedThreadId;
        bool workers = host.Count > 0;
        var reachedOrdinary = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var ordinary = new TaskCompletionSource<int>(TaskCreationOptions.RunContinuationsAsynchronously);
        var resumedOrdinary = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        int committed = 0, mainVisits = 0, workerRepublished = 0;

        var flow = Compute();
        if (!workers)
        {
            Check(!reachedOrdinary.Task.IsCompleted, "A switch from main to main resumed inline.");
            PumpOne(host);
        }
        Reach(reachedOrdinary.Task, flow);
        DrainCheck(group);
        ordinary.SetResult(11);
        Reach(resumedOrdinary.Task, flow);

        PumpOne(host);
        Check(mainVisits == 1 && !flow.IsCompleted, "A second switch from main to main did not enqueue.");
        PumpOne(host);
        Wait(flow);
        Check(mainVisits == 2 && committed == 47, "The main continuation lost the computed value or ran twice.");
        DrainCheck(group);
        if (workers)
        {
            host.VerifyWorkerPostHook();
            Check(workerRepublished == 1, "A same-worker-target switch skipped queue publication.");
        }

        async Task Compute()
        {
            if (workers)
            {
                await scope.SwitchToWorker();
                Check(host.IsCurrentWorker && Environment.CurrentManagedThreadId != owner, "Worker switch used an ineligible thread.");
            }
            else
            {
                await scope.SwitchToMainThread();
                Check(IsMain(host, owner), "Main switch lost its owner without background workers.");
            }
            int value = 6 * 6;
            reachedOrdinary.SetResult();
            value += await ordinary.Task.ConfigureAwait(false);
            Check(!host.IsCurrentWorker && Environment.CurrentManagedThreadId != owner,
                "An ordinary await did not leave the engine thread before the explicit switch.");
            resumedOrdinary.SetResult();
            if (workers)
            {
                await scope.SwitchToWorker();
                Check(host.IsCurrentWorker, "Explicit worker switch after an ordinary await lost affinity.");
                host.BeforeNextWorkerPostReturns(() => Interlocked.Increment(ref workerRepublished));
                await scope.SwitchToWorker();
                Check(host.IsCurrentWorker, "A repeated worker switch lost affinity.");
            }
            await scope.SwitchToMainThread();
            Check(IsMain(host, owner) && scope.TryCommit(() => committed = value), "The main switch did not permit the live commit.");
            ++mainVisits;
            await scope.SwitchToMainThread();
            Check(IsMain(host, owner), "A repeated main switch lost affinity.");
            ++mainVisits;
        }
    }

    private static void Serial(WorkerHost host)
    {
        var group = new ScriptWorkGroup();
        var scope = new ScriptTaskScope(new object(), group);
        var executor = scope.CreateSerialExecutor();
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        using var canceledSource = new CancellationTokenSource();
        int within = 0, completed = 0, canceledFinally = 0;
        int[] order = new int[4];

        var first = First();
        Task second, third, canceled;
        try
        {
            Check(entered.Wait(Limit), "The first serial awaiter did not resume.");
            second = Visit(2);
            canceled = CancelQueued();
            third = Visit(3);
            Check(!second.IsCompleted && !third.IsCompleted && !canceled.IsCompleted && !group.Idle,
                "A queued serial wait completed while a synchronous segment held the lane.");
            canceledSource.Cancel();
        }
        finally { release.Set(); }
        Wait(Task.WhenAll(first, second, third));
        Check(Expect<OperationCanceledException>(canceled).CancellationToken == canceledSource.Token &&
            canceled.IsCanceled && canceledFinally == 1, "Queued serial cancellation did not settle with one finally.");
        DrainCheck(group);
        Check(order.AsSpan().SequenceEqual(new[] { 1, 2, 3, 4 }), "A reentrant same-lane switch bypassed already queued awaiters.");

        async Task First()
        {
            await scope.SwitchTo(executor);
            Record(1, () =>
            {
                entered.Set();
                Check(release.Wait(Limit), "The serial lane was not released.");
            });
            await scope.SwitchTo(executor);
            Record(4);
        }

        async Task Visit(int value)
        {
            await scope.SwitchTo(executor);
            Record(value);
        }

        async Task CancelQueued()
        {
            try
            {
                await scope.SwitchTo(executor, canceledSource.Token);
                throw new InvalidOperationException("The canceled serial awaiter executed its success segment.");
            }
            finally { Interlocked.Increment(ref canceledFinally); }
        }

        void Record(int value, Action? hold = null)
        {
            Check(host.IsCurrentWorker && Interlocked.Increment(ref within) == 1,
                "Serial segments overlapped or executed outside the engine workers.");
            try
            {
                int i = Interlocked.Increment(ref completed) - 1;
                Check((uint)i < order.Length, "A serial segment resumed twice.");
                order[i] = value;
                hold?.Invoke();
            }
            finally { Interlocked.Decrement(ref within); }
        }
    }

    private static void Failure(WorkerHost host)
    {
        var group = new ScriptWorkGroup();
        var scope = new ScriptTaskScope(new object(), group);
        var lane = scope.CreateSerialExecutor();
        var foreign = new ScriptTaskScope(new object()).CreateSerialExecutor();
        using var preCanceled = new CancellationTokenSource();
        using var queuedCancellation = new CancellationTokenSource();
        int success = 0, cleanup = 0, attempts = 0;

        host.RejectNextMainPost();
        Expect<InvalidOperationException>(Attempt(Target.Main));
        Expect<ArgumentException>(Attempt(Target.Serial, executor: foreign));
        if (host.Count == 0)
        {
            Expect<InvalidOperationException>(Attempt(Target.Worker));
            Expect<InvalidOperationException>(Attempt(Target.Serial));
        }
        preCanceled.Cancel();
        foreach (var target in Enum.GetValues<Target>())
        {
            var attempt = Attempt(target, preCanceled.Token);
            Check(Expect<OperationCanceledException>(attempt).CancellationToken == preCanceled.Token && attempt.IsCanceled,
                "A pre-canceled switch lost its cancellation token.");
        }
        Check(host.PumpMain(2) == 0 && group.Idle, "A rejected or pre-canceled switch queued work or retained its owner.");
        var queued = Attempt(Target.Main, queuedCancellation.Token);
        Check(!queued.IsCompleted && !group.Idle, "The main switch was not pending before cancellation.");
        queuedCancellation.Cancel();
        PumpOne(host);
        Check(Expect<OperationCanceledException>(queued).CancellationToken == queuedCancellation.Token && queued.IsCanceled,
            "Queued main switch did not report its cancellation token.");
        Check(success == 0 && cleanup == attempts, "An unsuccessful switch entered its success segment or lost finally.");

        var reason = new FormatException("Controlled exception after execution switch.");
        var faulted = ThrowAfterSwitch();
        PumpOne(host);
        Check(ReferenceEquals(Expect<FormatException>(faulted), reason) && faulted.IsFaulted,
            "The async method did not preserve the exception after a successful switch.");

        var reusable = scope.SwitchToMainThread();
        int reused = 0;
        host.RejectNextMainPost();
        Expect<InvalidOperationException>(Reuse());
        var recovered = Reuse();
        PumpOne(host);
        Wait(recovered);
        Check(reused == 1, "A rejected await poisoned the next await of the same switch request.");
        DrainCheck(group);

        async Task Attempt(Target target, CancellationToken token = default, ScriptExecutor? executor = null)
        {
            ++attempts;
            try
            {
                switch (target)
                {
                    case Target.Main: await scope.SwitchToMainThread(token); break;
                    case Target.Worker: await scope.SwitchToWorker(token); break;
                    case Target.Serial: await scope.SwitchTo(executor ?? lane, token); break;
                }
                Interlocked.Increment(ref success);
            }
            finally { Interlocked.Increment(ref cleanup); }
        }

        async Task ThrowAfterSwitch()
        {
            await scope.SwitchToMainThread();
            throw reason;
        }

        async Task Reuse()
        {
            await reusable;
            ++reused;
        }
    }

    private static void ReplaceScene(WorkerHost host)
    {
        var old = SceneModel.Create("awaiter old scene");
        var replacement = SceneModel.Create("awaiter replacement scene");
        SceneRuntime.Register(old);
        var oldScope = old.Tasks;
        var oldLane = oldScope.CreateSerialExecutor();
        int cleaned = 0, stale = 0, writes = 0;
        var pending = AwaitOld();
        Check(!pending.IsCompleted, "The old activation was not suspended before replacement.");
        SceneRuntime.Register(replacement);
        Check(oldScope.Token.IsCancellationRequested && !oldScope.TryCommit(() => ++stale),
            "The replaced scope could still commit.");
        var rejected = AwaitOld();
        Expect<OperationCanceledException>(rejected);
        var nextScope = replacement.Tasks;
        Expect<ArgumentException>(SwitchWithOldExecutor());
        var current = CommitOnMain(host, nextScope, () => ++writes);
        PumpOne(host);
        PumpOne(host);
        Expect<OperationCanceledException>(pending);
        Wait(current);
        Check(SceneRuntime.Active == replacement && pending.IsCanceled && rejected.IsCanceled && cleaned == 2 && stale == 0 && writes == 1,
            "Replacement lost a finally, started stale work or blocked the new activation.");
        SceneRuntime.Unregister();
        DrainCheck();

        async Task AwaitOld()
        {
            try
            {
                await oldScope.SwitchToMainThread();
                ++stale;
            }
            finally { ++cleaned; }
        }

        async Task SwitchWithOldExecutor()
        {
            await nextScope.SwitchTo(oldLane);
            ++stale;
        }
    }

    private static void StopAndRestart(WorkerHost host)
    {
        var scene = SceneModel.Create("awaiter shutdown");
        SceneRuntime.Register(scene);
        var closedScope = scene.Tasks;
        int cleaned = 0, successes = 0;
        SceneRuntime.Tick(default);
        var pending = AfterLastTick();
        Check(!pending.IsCompleted, "The last main switch did not suspend.");
        host.BeginClose();
        host.EndClose();
        Expect<OperationCanceledException>(pending);
        Check(pending.IsCanceled && closedScope.Token.IsCancellationRequested && successes == 0 && cleaned == 1 &&
            SceneRuntime.Active == null, "Stopping the host failed to cancel and clean up the accepted main switch.");
        DrainCheck();

        host.Start(continuationChecks: true);
        SceneRuntime.Register(scene);
        Check(scene.Tasks != closedScope, "The restarted scene reused the closed task scope.");
        int committed = 0;
        var next = CommitOnMain(host, scene.Tasks, () => ++committed);
        PumpOne(host);
        Wait(next);
        Check(committed == 1, "The next activation did not resume and commit once.");
        host.BeginClose();
        host.EndClose();
        DrainCheck();

        async Task AfterLastTick()
        {
            try
            {
                await closedScope.SwitchToMainThread();
                ++successes;
            }
            finally { ++cleaned; }
        }
    }

    private static async Task CommitOnMain(WorkerHost host, ScriptTaskScope scope, Action commit)
    {
        int owner = Environment.CurrentManagedThreadId;
        await scope.SwitchToMainThread();
        Check(IsMain(host, owner) && scope.TryCommit(commit), "A live activation could not commit after switching to main.");
    }

    private static void PumpOne(WorkerHost host) => Check(SpinWait.SpinUntil(() => host.PumpMain(1) == 1, Limit),
        $"The owner could not advance a main awaiter. {ScriptTaskBridge.Counts()}");

    private static void DrainCheck(ScriptWorkGroup? group = null) => Check(SpinWait.SpinUntil(() =>
        (group == null || group.Idle) && WorkerHost.Publishing == 0 && WorkerHost.Pending() == (0, 0, 0), Limit),
        $"A completed awaiter retained bridge or owner state. {ScriptTaskBridge.Counts()}");

    private static void Reach(Task milestone, Task flow)
    {
        Wait(Task.WhenAny(milestone, flow));
        if (flow.IsCompleted) Wait(flow);
        Check(milestone.IsCompletedSuccessfully, "The async sequence did not reach its expected boundary.");
    }

    private static T Expect<T>(Task task) where T : Exception
    {
        try { Wait(task); }
        catch (T failure) { return failure; }
        throw new InvalidOperationException($"Expected {typeof(T).Name} from awaited switch.");
    }

    private static bool IsMain(WorkerHost host, int owner) => Environment.CurrentManagedThreadId == owner && !host.IsCurrentWorker;
    private static void Wait(Task task) => task.WaitAsync(Limit).GetAwaiter().GetResult();
}
