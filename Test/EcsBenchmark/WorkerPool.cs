using System.Runtime.InteropServices;
using Scripting.Managed;

namespace EcsBenchmark;

// Adapt the CPU-only fixture to ScriptTaskBridge's lane-zero ABI. Both IDs and native payloads are 64-bit here.
internal sealed unsafe class WorkerPool : IDisposable
{
    [StructLayout(LayoutKind.Sequential)]
    private struct WorkerApi
    {
        internal uint Version;
        internal uint Size;
        internal delegate* unmanaged<nint, uint> Capacity;
        internal delegate* unmanaged<nint, int> IsCurrentWorker;
        internal delegate* unmanaged<nint, delegate* unmanaged<nint, void>, nint, int> Post;
        internal delegate* unmanaged<nint, void> CloseAndJoin;
    }

    private static WorkerApi* api;
    private readonly nint dll;
    private nint manager;
    private nint scope;
    private bool installed;

    internal WorkerPool(string dllPath, uint workers)
    {
        dll = NativeLibrary.Load(Path.GetFullPath(dllPath));
        try
        {
            api = ((delegate* unmanaged<WorkerApi*>)Export("Workers"))();
            if (api == null || api->Version != 1 || api->Size != sizeof(WorkerApi))
                throw new InvalidOperationException("WorkerTestHost has an incompatible worker ABI.");

            manager = ((delegate* unmanaged<uint, nint>)Export("OpenPool"))(workers);
            scope = ((delegate* unmanaged<nint, nint>)Export("OpenScope"))(manager);
            if (scope == 0 || ScriptTaskBridge.Install(scope,
                (nint)(delegate* unmanaged<nint, ulong, ulong, delegate* unmanaged<ulong, void>, int>)&Post) != 0)
                throw new InvalidOperationException("Could not install the scene task bridge.");
            installed = true;
        }
        catch
        {
            Dispose();
            throw;
        }
    }

    internal int Count => ScriptTaskBridge.Capacity;

    internal bool IsCurrentWorker => api->IsCurrentWorker(scope) != 0;

    private nint Export(string name) => NativeLibrary.GetExport(dll, name);

    [UnmanagedCallersOnly]
    private static int Post(nint scope, ulong lane, ulong id, delegate* unmanaged<ulong, void> dispatch)
    {
        if (dispatch == null) return (int)api->Capacity(scope);
        if (lane != 0) return 0;
        return api->Post(scope, (delegate* unmanaged<nint, void>)(void*)dispatch, unchecked((nint)id));
    }

    public void Dispose()
    {
        if (installed)
        {
            ScriptTaskBridge.StopAdmission();
            ScriptTaskBridge.Drain();
        }
        if (scope != 0) ((delegate* unmanaged<nint, void>)Export("CloseScope"))(scope);
        if (manager != 0) ((delegate* unmanaged<nint, void>)Export("ClosePool"))(manager);
        api = null;
        NativeLibrary.Free(dll);
    }
}
