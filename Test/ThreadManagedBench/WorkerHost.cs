using System.Runtime.ExceptionServices;
using System.Runtime.InteropServices;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace ThreadManagedBench;

internal sealed unsafe class WorkerHost : IDisposable
{
    private static WorkerHost? continuationFixture;

    private readonly nint library;
    private readonly nint pool;
    private readonly bool ownsPool;
    private readonly delegate* unmanaged<nint, void> closePool;
    private readonly delegate* unmanaged<nint, nint> openDispatcher;
    private readonly delegate* unmanaged<nint, void> closeDispatcher;
    private readonly delegate* unmanaged<nint, int> isCurrentWorker;
    private readonly delegate* unmanaged<nint, ulong, ulong, delegate* unmanaged<ulong, void>, int> post;
    private readonly delegate* unmanaged<nint, ulong, delegate* unmanaged<ulong, void>, int> postMain;
    private readonly nint api;
    private readonly nint createScope;
    private readonly nint destroyScope;
    private nint dispatcher;
    private int rejectMain;
    private Action? beforeWorkerReturn;
    private ExceptionDispatchInfo? workerHookFailure;

    internal WorkerHost(string path, uint workers) : this(path, workers, null) { }

    internal WorkerHost(string path, nint pool) : this(path, 0, pool) { }

    private WorkerHost(string path, uint workers, nint? borrowedPool)
    {
        ownsPool = !borrowedPool.HasValue;
        library = NativeLibrary.Load(Path.GetFullPath(path));
        try
        {
            closePool = (delegate* unmanaged<nint, void>)Export("ClosePool");
            openDispatcher = (delegate* unmanaged<nint, nint>)Export("OpenManagedDispatcher");
            closeDispatcher = (delegate* unmanaged<nint, void>)Export("CloseManagedDispatcher");
            isCurrentWorker = (delegate* unmanaged<nint, int>)Export("ManagedBenchIsCurrentWorker");
            post = (delegate* unmanaged<nint, ulong, ulong, delegate* unmanaged<ulong, void>, int>)Export("PostManagedTask");
            postMain = (delegate* unmanaged<nint, ulong, delegate* unmanaged<ulong, void>, int>)Export("PostManagedMain");
            api = ((delegate* unmanaged<nint>)Export("Workers"))();
            createScope = Export("OpenScope");
            destroyScope = Export("CloseScope");
            pool = borrowedPool ?? ((delegate* unmanaged<uint, nint>)Export("OpenPool"))(workers);
            Program.Check(pool != 0, "Could not acquire worker pool.");
        }
        catch
        {
            NativeLibrary.Free(library);
            throw;
        }
    }

    internal int Count => ScriptTaskBridge.Capacity;

    internal void SetMapFactor(int factor)
    {
        var set = (delegate* unmanaged<nint, int, int>)Export("ManagedBenchSetMapFactor");
        Program.Check(set(dispatcher, factor) == 1, "Invalid map factor or busy test dispatcher.");
    }
    internal bool IsCurrentWorker => isCurrentWorker(pool) != 0;
    private nint Export(string name) => NativeLibrary.GetExport(library, name);

    internal void Start(bool continuationChecks = false)
    {
        Program.Check(dispatcher == 0, "The dispatcher is already running.");
        dispatcher = openDispatcher(pool);
        Program.Check(dispatcher != 0, "Could not open dispatcher.");
        var workerEntry = post;
        var mainEntry = postMain;
        if (continuationChecks)
        {
            continuationFixture = this;
            workerEntry = &PostWorkerWithHook;
            mainEntry = &PostMainWithHook;
        }
        delegate* unmanaged<nint, nint, nint, nint, nint, nint, nint, int> install = &Host.InstallScriptTasksV3;
        if (install(dispatcher, (nint)workerEntry, pool, api, createScope, destroyScope, (nint)mainEntry) == 0) return;
        closeDispatcher(dispatcher);
        dispatcher = 0;
        if (continuationFixture == this) continuationFixture = null;
        throw new InvalidOperationException("Could not install the scene task bridge.");
    }

    internal int PumpMain(int budget) => postMain(dispatcher, checked((ulong)budget), null);

    internal void RejectNextMainPost() => Interlocked.Exchange(ref rejectMain, 1);

    internal void BeforeNextWorkerPostReturns(Action check)
    {
        workerHookFailure = null;
        Volatile.Write(ref beforeWorkerReturn, check);
    }

    internal void VerifyWorkerPostHook()
    {
        workerHookFailure?.Throw();
        Program.Check(Volatile.Read(ref beforeWorkerReturn) == null, "The worker publication hook did not run.");
    }

    [UnmanagedCallersOnly]
    private static int PostWorkerWithHook(nint context, ulong lane, ulong id, delegate* unmanaged<ulong, void> run)
    {
        var host = continuationFixture!;
        var hook = run == null ? null : Interlocked.Exchange(ref host.beforeWorkerReturn, null);
        int accepted = host.post(context, lane, id, run);
        if (accepted == 1 && hook != null)
        {
            try { hook(); }
            catch (Exception ex) { host.workerHookFailure = ExceptionDispatchInfo.Capture(ex); }
        }
        return accepted;
    }

    [UnmanagedCallersOnly]
    private static int PostMainWithHook(nint context, ulong id, delegate* unmanaged<ulong, void> run)
    {
        var host = continuationFixture!;
        if (run != null && Interlocked.Exchange(ref host.rejectMain, 0) != 0) return 0;
        return host.postMain(context, id, run);
    }

    // Use the CPU task steps of Host.Shutdown without loading its rendering services.
    internal void BeginClose()
    {
        ScriptTaskBridge.StopAdmission();
        SceneRuntime.StopTasks();
    }

    internal void EndClose()
    {
        ScriptTaskBridge.Drain();
        // Join native retirement too. A settled Task can still have a callback returning through the bridge.
        closeDispatcher(dispatcher);
        dispatcher = 0;
        if (continuationFixture == this) continuationFixture = null;
    }

    internal static (int Running, int Retained, int ManagedOperations) Pending()
    {
        var fields = ScriptTaskBridge.Counts().Split(' ');
        return (int.Parse(fields[1].AsSpan("running=".Length)),
                int.Parse(fields[2].AsSpan("retained=".Length)),
                int.Parse(fields[3].AsSpan("groups=".Length)));
    }

    internal static int Publishing => int.Parse(ScriptTaskBridge.Counts().Split(' ')[4].AsSpan("publishing=".Length));

    public void Dispose()
    {
        if (dispatcher != 0)
        {
            BeginClose();
            EndClose();
        }
        if (ownsPool) closePool(pool);
        NativeLibrary.Free(library);
    }
}
