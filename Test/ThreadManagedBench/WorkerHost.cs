using System.Reflection;
using System.Runtime.InteropServices;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace ThreadManagedBench;

internal sealed unsafe class WorkerHost : IDisposable
{
    // Use the same CPU task steps as Host.Shutdown without loading its rendering services.
    private static readonly Type Bridge = typeof(Host).Assembly.GetType("Scripting.Managed.ScriptTaskBridge", true)!;
    private static readonly Action StopAdmission = Bind<Action>(Bridge, "StopAdmission");
    private static readonly Action StopTasks = Bind<Action>(typeof(SceneRuntime), "StopTasks");
    private static readonly Action Drain = Bind<Action>(Bridge, "Drain");
    private static readonly Func<string> Counts = Bind<Func<string>>(Bridge, "Counts");
    private static readonly Func<int> Capacity = Bind<Func<int>>(Bridge, "get_Capacity");

    private readonly nint library;
    private readonly nint pool;
    private readonly delegate* unmanaged<nint, void> closePool;
    private readonly delegate* unmanaged<nint, nint> openDispatcher;
    private readonly delegate* unmanaged<nint, void> closeDispatcher;
    private readonly delegate* unmanaged<nint, int> isCurrentWorker;
    private readonly nint post;
    private readonly nint api;
    private readonly nint createScope;
    private readonly nint destroyScope;
    private nint dispatcher;

    internal WorkerHost(string path, uint workers)
    {
        library = NativeLibrary.Load(Path.GetFullPath(path));
        try
        {
            closePool = (delegate* unmanaged<nint, void>)Export("ClosePool");
            openDispatcher = (delegate* unmanaged<nint, nint>)Export("OpenManagedDispatcher");
            closeDispatcher = (delegate* unmanaged<nint, void>)Export("CloseManagedDispatcher");
            isCurrentWorker = (delegate* unmanaged<nint, int>)Export("ManagedBenchIsCurrentWorker");
            post = Export("PostManagedTask");
            api = ((delegate* unmanaged<nint>)Export("Workers"))();
            createScope = Export("OpenScope");
            destroyScope = Export("CloseScope");
            pool = ((delegate* unmanaged<uint, nint>)Export("OpenPool"))(workers);
            Program.Check(pool != 0, "Could not open worker pool.");
        }
        catch
        {
            NativeLibrary.Free(library);
            throw;
        }
    }

    internal int Count => Capacity();
    internal bool IsCurrentWorker => isCurrentWorker(pool) != 0;
    private nint Export(string name) => NativeLibrary.GetExport(library, name);

    internal void Start()
    {
        Program.Check(dispatcher == 0, "The dispatcher is already running.");
        dispatcher = openDispatcher(pool);
        Program.Check(dispatcher != 0, "Could not open dispatcher.");
        delegate* unmanaged<nint, nint, nint, nint, nint, nint, int> install = &Host.InstallScriptTasksV2;
        if (install(dispatcher, post, pool, api, createScope, destroyScope) == 0) return;
        closeDispatcher(dispatcher);
        dispatcher = 0;
        throw new InvalidOperationException("Could not install the scene task bridge.");
    }

    internal void BeginClose()
    {
        StopAdmission();
        StopTasks();
    }

    internal void EndClose()
    {
        Drain();
        // Join native retirement too. A settled Task can still have a callback returning through the bridge.
        closeDispatcher(dispatcher);
        dispatcher = 0;
    }

    internal static (int Running, int Retained, int ManagedOperations) Pending()
    {
        var fields = Counts().Split(' ');
        return (int.Parse(fields[1].AsSpan("running=".Length)),
                int.Parse(fields[2].AsSpan("retained=".Length)),
                int.Parse(fields[3].AsSpan("groups=".Length)));
    }

    public void Dispose()
    {
        if (dispatcher != 0)
        {
            BeginClose();
            EndClose();
        }
        closePool(pool);
        NativeLibrary.Free(library);
    }

    private static T Bind<T>(Type type, string name) where T : Delegate =>
        (type.GetMethod(name, BindingFlags.Static | BindingFlags.NonPublic) ??
         throw new MissingMethodException(type.FullName, name)).CreateDelegate<T>();
}
