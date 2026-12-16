using Scripting.Managed;
using Scripting.Managed.Scene;
using static ThreadManagedBench.Program;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace ThreadManagedBench;

internal static class ContinuationChecks
{
    private static readonly TimeSpan Limit = TimeSpan.FromSeconds(5);
    private static string stage = "startup";

    internal static void Run(WorkerHost host)
    {
        using var watchdog = new Timer(_ =>
        {
            Console.Error.WriteLine($"Continuation checks timed out during {Volatile.Read(ref stage)}.");
            Environment.Exit(1);
        }, null, TimeSpan.FromSeconds(45), Timeout.InfiniteTimeSpan);

        int workers = host.Count;
        Stage("main, worker and serial continuation targets");
        Targets(host);
        Stage("rejected publication, ownership and exception containment");
        Rejection(host);
        if (workers > 0)
        {
            Stage("callback completes before publication returns");
            EarlyCompletion(host);
            Stage("in-flight callback and independent owners");
            InFlightOwners(host);
            Stage("collectible script owner retirement");
            Retirement.Check();
        }
        Stage("scene replacement");
        ReplaceScene(host);
        Stage("close after the last tick and restart");
        CloseAfterTick(host);
        Console.WriteLine($"PASS managed continuations (workers={workers})");
    }

    private static void Stage(string next)
    {
        Volatile.Write(ref stage, next);
        Console.Error.WriteLine($"stage {next}");
    }

    private static void Targets(WorkerHost host)
    {
        var owner = new ScriptWorkGroup();
        var scope = new ScriptTaskScope(new object(), owner);
        int mainThread = Environment.CurrentManagedThreadId;
        int mainCalls = 0;
        Task? first = null, second = null;
        Wait(Task.Run(() =>
        {
            first = Post(scope, true, () => Check(OnMain(host, mainThread) && ++mainCalls == 1,
                "The first main callback ran out of order or off the owner thread."));
            second = Post(scope, true, () => Check(OnMain(host, mainThread) && ++mainCalls == 2,
                "The second main callback ran out of order or off the owner thread."));
            Check(host.PumpMain(2) == -1, "An external thread was permitted to pump the main queue.");
        }));
        Check(mainCalls == 0 && !owner.Idle && host.PumpMain(0) == 0, "Main work advanced before the owner pumped.");
        Check(host.PumpMain(1) == 1 && mainCalls == 1 && !owner.Idle, "A pump exceeded its budget or lost the queued owner.");
        Check(host.PumpMain(1) == 1 && mainCalls == 2 && host.PumpMain(1) == 0, "The second main callback did not settle exactly once.");
        Wait(Task.WhenAll(first!, second!));
        Idle(owner);

        if (host.Count == 0)
        {
            Action skipped = () => throw new InvalidOperationException("A background continuation ran without workers.");
            Expect<InvalidOperationException>(() => scope.PostContinuation(false, null, skipped));
            Expect<InvalidOperationException>(() => scope.PostContinuation(false, scope.CreateSerialExecutor(), skipped));
            Idle(owner);
            return;
        }

        var lane = scope.CreateSerialExecutor();
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        int laneStep = 0;
        var held = Post(scope, false, () =>
        {
            Check(host.IsCurrentWorker && Interlocked.Increment(ref laneStep) == 1, "The serial lane started on an ineligible thread.");
            entered.Set();
            Check(release.Wait(Limit), "The serial lane was never released.");
            Check(Interlocked.Increment(ref laneStep) == 2, "A same-lane callback overlapped a held callback.");
        }, lane);
        Task next;
        try
        {
            Check(entered.Wait(Limit), "The first serial continuation did not start.");
            next = Post(scope, false, () => Check(host.IsCurrentWorker && Interlocked.Increment(ref laneStep) == 3,
                "The second serial continuation overlapped the first or ran out of order."), lane);
            if (host.Count > 1)
                Wait(Post(scope, false, () => Check(host.IsCurrentWorker, "Independent continuation used an ineligible worker.")));
            Check(!next.IsCompleted && laneStep == 1 && !owner.Idle, "Held serial work did not keep its owner alive.");
        }
        finally { release.Set(); }
        Wait(Task.WhenAll(held, next));
        Idle(owner);
    }

    private static void Rejection(WorkerHost host)
    {
        var owner = new ScriptWorkGroup();
        var scope = new ScriptTaskScope(new object(), owner);
        var foreign = new ScriptTaskScope(new object(), new ScriptWorkGroup()).CreateSerialExecutor();
        int calls = 0;
        Action rejected = () => ++calls;
        Expect<ArgumentException>(() => scope.PostContinuation(false, foreign, rejected));
        Expect<ArgumentException>(() => scope.PostContinuation(true, scope.CreateSerialExecutor(), rejected));
        host.RejectNextMainPost();
        Expect<InvalidOperationException>(() => scope.PostContinuation(true, null, rejected));
        Check(calls == 0 && host.PumpMain(2) == 0 && owner.Idle && WorkerHost.Publishing == 0 &&
            WorkerHost.Pending() == (0, 0, 0), "Rejected continuation left a registration, invocation or owner reference.");

        bool main = host.Count == 0;
        var lane = main ? null : scope.CreateSerialExecutor();
        int throwingCalls = 0;
        scope.PostContinuation(main, lane, () =>
        {
            Interlocked.Increment(ref throwingCalls);
            throw new FormatException("Controlled managed continuation exception.");
        });
        var recovery = Post(scope, main, () => Check(Volatile.Read(ref throwingCalls) == 1,
            "The throwing continuation did not retire before the next callback."), lane);
        if (main) Check(host.PumpMain(2) == 2, "The main queue stopped after a managed callback fault.");
        Wait(recovery);
        Idle(owner);
        Check(calls == 0 && WorkerHost.Pending() == (0, 0, 0), "A rejected or faulting continuation left pending work.");
    }

    private static void EarlyCompletion(WorkerHost host)
    {
        var owner = new ScriptWorkGroup();
        var scope = new ScriptTaskScope(new object(), owner);
        using var completed = new ManualResetEventSlim();
        int calls = 0;
        host.BeforeNextWorkerPostReturns(() =>
        {
            Check(completed.Wait(Limit), "The accepted continuation did not run before publication returned.");
            Check(SpinWait.SpinUntil(() => WorkerHost.Pending() == (0, 0, 0), Limit),
                "The early callback did not exit before publication returned.");
            Check(WorkerHost.Publishing == 1 && !owner.Idle, "An early callback released its publishing owner too soon.");
        });
        var early = Post(scope, false, () =>
        {
            try
            {
                Check(host.IsCurrentWorker && Interlocked.Increment(ref calls) == 1, "An early callback ran twice or on the wrong thread.");
                host.RejectNextMainPost();
                Expect<InvalidOperationException>(() => scope.PostContinuation(true, null,
                    () => throw new InvalidOperationException("A rejected reentrant continuation ran.")));
            }
            finally { completed.Set(); }
        });
        host.VerifyWorkerPostHook();
        Wait(early);
        Idle(owner);
        Check(calls == 1 && WorkerHost.Publishing == 0, "Publication did not retire after its early continuation.");
    }

    private static void InFlightOwners(WorkerHost host)
    {
        var oldOwner = new ScriptWorkGroup();
        var nextOwner = new ScriptWorkGroup();
        var oldScope = new ScriptTaskScope(new object(), oldOwner);
        var nextScope = new ScriptTaskScope(new object(), nextOwner);
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        int writes = 0;
        var held = Post(oldScope, false, () =>
        {
            Check(host.IsCurrentWorker, "The held continuation did not start on a worker.");
            entered.Set();
            Check(release.Wait(Limit), "The held continuation was not released.");
            Check(oldScope.Token.IsCancellationRequested && !oldScope.TryCommit(() => ++writes),
                "The retired activation could still write from an admitted callback.");
        });
        try
        {
            Check(entered.Wait(Limit), "The held continuation did not enter.");
            oldScope.Close();
            Expect<OperationCanceledException>(() => oldScope.PostContinuation(true, null, () => ++writes));
            var next = Post(nextScope, true, () => Check(nextScope.TryCommit(() => ++writes),
                "Retiring the old owner stopped a valid scope."));
            Check(!oldOwner.Idle && !nextOwner.Idle, "The pending scopes did not retain their owners.");
            Check(host.PumpMain(1) == 1, "A held old scope blocked the new main continuation.");
            Wait(next);
            Idle(nextOwner);
            Check(!oldOwner.Idle && !held.IsCompleted, "The old owner became idle before its callback exited.");
        }
        finally { release.Set(); }
        Wait(held);
        Idle(oldOwner);
        Check(writes == 1, "The retired owner wrote to scene data.");
    }

    private static void ReplaceScene(WorkerHost host)
    {
        var first = SceneModel.Create("continuation old activation");
        var next = SceneModel.Create("continuation new activation");
        SceneRuntime.Register(first);
        var oldScope = first.Tasks;
        var oldLane = oldScope.CreateSerialExecutor();
        int writes = 0, retired = 0;
        var finishing = Post(oldScope, true, () =>
        {
            Check(oldScope.Token.IsCancellationRequested && !oldScope.TryCommit(() => ++writes),
                "Scene replacement allowed a stale continuation to commit.");
            ++retired;
        });
        SceneRuntime.Register(next);
        Check(SceneRuntime.Active == next && next.Tasks != oldScope && oldScope.Token.IsCancellationRequested,
            "Scene replacement did not end the old activation.");
        Expect<ArgumentException>(() => next.Tasks.PostContinuation(false, oldLane, () => ++writes));
        Expect<OperationCanceledException>(() => oldScope.PostContinuation(true, null, () => ++writes));
        var live = Post(next.Tasks, true, () => Check(next.Tasks.TryCommit(() => ++writes), "The replacement scene could not commit."));
        Check(host.PumpMain(2) == 2, "Scene replacement lost an accepted continuation.");
        Wait(Task.WhenAll(finishing, live));
        Check(writes == 1 && retired == 1, "Scene replacement produced stale writes or lost cancellation recovery.");
        SceneRuntime.Unregister();
    }

    private static void CloseAfterTick(WorkerHost host)
    {
        var scene = SceneModel.Create("continuation shutdown");
        SceneRuntime.Register(scene);
        var scope = scene.Tasks;
        int owner = Environment.CurrentManagedThreadId;
        int resumes = 0, cleanup = 0;
        SceneRuntime.Tick(default);
        var finishing = Post(scope, true, () =>
        {
            try
            {
                Check(OnMain(host, owner), "Shutdown resumed a main continuation on the wrong thread.");
                ++resumes;
                scope.Token.ThrowIfCancellationRequested();
                throw new InvalidOperationException("Shutdown resumed before closing the active scope.");
            }
            catch (OperationCanceledException ex) when (ex.CancellationToken == scope.Token) { }
            finally { ++cleanup; }
        });
        Check(!finishing.IsCompleted, "The last main continuation ran before shutdown.");
        host.BeginClose();
        host.EndClose();
        Wait(finishing);
        Check(resumes == 1 && cleanup == 1 && SceneRuntime.Active == null && WorkerHost.Publishing == 0 &&
            WorkerHost.Pending() == (0, 0, 0), "Shutdown left a continuation, owner or finally block pending.");

        host.Start(continuationChecks: true);
        SceneRuntime.Register(scene);
        Check(scene.Tasks != scope, "Restart reused the closed scene scope.");
        var restarted = Post(scene.Tasks, true, () => Check(OnMain(host, owner), "Restart lost the main dispatch owner."));
        Check(host.PumpMain(1) == 1, "The reopened host did not advance a new scene continuation.");
        Wait(restarted);
        SceneRuntime.Unregister();
    }

    private static Task Post(ScriptTaskScope scope, bool main, Action resume, ScriptExecutor? lane = null)
    {
        var completed = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        scope.PostContinuation(main, lane, () =>
        {
            try
            {
                resume();
                completed.SetResult();
            }
            catch (Exception ex) { completed.SetException(ex); }
        });
        return completed.Task;
    }

    private static void Expect<T>(Action action) where T : Exception
    {
        try { action(); }
        catch (T) { return; }
        throw new InvalidOperationException($"Expected {typeof(T).Name} from continuation admission.");
    }

    private static void Idle(ScriptWorkGroup owner) =>
        Check(SpinWait.SpinUntil(() => owner.Idle, Limit), $"Continuation owner did not become idle. {ScriptTaskBridge.Counts()}");

    private static bool OnMain(WorkerHost host, int owner) => Environment.CurrentManagedThreadId == owner && !host.IsCurrentWorker;
    private static void Wait(Task task) => task.WaitAsync(Limit).GetAwaiter().GetResult();
}
