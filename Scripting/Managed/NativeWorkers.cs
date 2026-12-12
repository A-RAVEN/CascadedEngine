using System;
using System.Collections.Generic;

namespace Scripting.Managed;

public interface IWorkerConsumer
{
    void InitializeWorkers(NativeWorkers workers);
}

// A version owns the last-resort cleanup for modules created through its capability.
public sealed unsafe class NativeWorkers
{
    private static nint manager, table;
    private static delegate* unmanaged<nint, nint> createScope;
    private static delegate* unmanaged<nint, void> destroyScope;
    private readonly Dictionary<nint, IDisposable> modules = new();
    private bool retired;

    internal NativeWorkers() { }

    internal static void Install(nint owner, nint api, nint create, nint destroy)
    {
        manager = owner;
        table = api;
        createScope = (delegate* unmanaged<nint, nint>)create;
        destroyScope = (delegate* unmanaged<nint, void>)destroy;
    }

    // The module must join all users of the borrowed scope before releasing it.
    public T CreateModule<T>(Func<NativeWorkerScope, T> factory) where T : class, IDisposable
    {
        ArgumentNullException.ThrowIfNull(factory);
        lock (modules)
        {
            ObjectDisposedException.ThrowIf(retired, this);
            if (manager == 0 || table == 0 || createScope == null || destroyScope == null)
                throw new InvalidOperationException("Native worker service unavailable");
            nint handle = createScope(manager);
            if (handle == 0) throw new InvalidOperationException("Cannot create worker scope. Check background worker capacity.");
            var scope = new NativeWorkerScope(this, table, handle);
            try
            {
                var module = factory(scope) ?? throw new InvalidOperationException("Missing native module");
                modules.Add(handle, module);
                return module;
            }
            catch
            {
                scope.Dispose();
                throw;
            }
        }
    }

    internal void Release(nint handle)
    {
        lock (modules)
        {
            destroyScope(handle);
            modules.Remove(handle);
        }
    }

    internal void Retire()
    {
        IDisposable[] owners;
        lock (modules)
        {
            retired = true;
            owners = new List<IDisposable>(modules.Values).ToArray();
        }
        for (int i = owners.Length - 1; i >= 0; --i) owners[i].Dispose();
    }
}

public sealed class NativeWorkerScope : IDisposable
{
    private readonly NativeWorkers owner;
    public nint Api { get; }
    public nint Handle { get; private set; }

    internal NativeWorkerScope(NativeWorkers owner, nint api, nint handle)
    {
        this.owner = owner;
        Api = api;
        Handle = handle;
    }

    public void Dispose()
    {
        lock (this)
        {
            if (Handle == 0) return;
            owner.Release(Handle);
            Handle = 0;
        }
    }
}

// Only editor play updates expose this capability. A retained, finished session rejects additions.
public sealed class PlayLifetime
{
    private readonly List<IDisposable> owners = new();
    private bool finished;

    internal PlayLifetime() { }

    public bool TryRegister(IDisposable owner)
    {
        ArgumentNullException.ThrowIfNull(owner);
        lock (owners)
        {
            if (finished) return false;
            owners.Add(owner);
            return true;
        }
    }

    internal void Finish()
    {
        lock (owners)
        {
            if (finished) return;
            finished = true;
        }
        for (int i = owners.Count - 1; i >= 0; --i)
        {
            try { owners[i].Dispose(); }
            catch (Exception e) { Host.LogFromEditor($"Play cleanup failed: {e.Message}"); }
        }
        owners.Clear();
    }
}
