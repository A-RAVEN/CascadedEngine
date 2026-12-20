using System;
using System.Collections.Generic;
using System.Threading;
using Scripting.Generated.Bindings.CsScript;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets;

/// <summary>Runtime identity within one AssetScope. Never serialize these values.</summary>
public readonly struct AssetHandle<T> where T : ResourceBase
{
    internal readonly long Owner;
    internal readonly int Index;
    internal AssetHandle(long owner, int index) => (Owner, Index) = (owner, index);
}

public sealed partial class AssetDatabase
{
    /// <summary>Borrow registered game data from this registry on its serial owner.</summary>
    public AssetScope OpenScope() => new(m_registry);
}

/// <summary>Single-owner view of a script version. Does not own resources or load files.</summary>
public sealed class AssetScope : IDisposable
{
    private static long lastOwner;
    private readonly long owner;
    private readonly long version;
    private IResourceRegistry registry;
    private readonly Dictionary<string, int> byPath = new(StringComparer.Ordinal);
    private readonly List<(GameResourceReload.Entry Entry, ulong Registration)> entries = new();

    internal AssetScope(IResourceRegistry registry)
    {
        version = GameAssembly.AssetAccessInstance;
        if (version == 0 || GameResourceReload.Current is { Ready: false })
            throw new InvalidOperationException("No prepared game asset version.");
        this.registry = registry;
        long previous;
        do
        {
            previous = Volatile.Read(ref lastOwner);
            owner = checked(previous + 1);
        } while (Interlocked.CompareExchange(ref lastOwner, owner, previous) != previous);
    }

    private bool Active => registry != null && version == GameAssembly.AssetAccessInstance &&
        GameResourceReload.Current is not { Ready: false };

    // A native borrower or the reload rollback log can keep a detached proxy alive.
    private ulong Registration(GameResourceReload.Entry entry, out GameResourceSlot slot) =>
        entry.Slot.TryGetTarget(out slot)
            ? registry.ResourceRegistration(slot.Path, IResourceBindings.GetBorrowHandle(slot))
            : 0;

    public AssetHandle<T> Acquire<T>(string path) where T : ResourceBase
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        ObjectDisposedException.ThrowIf(registry == null, this);
        if (!Active) throw new InvalidOperationException($"Inactive asset scope for '{path}'.");
        ulong id;
        if (!GameResourceReload.Entries.TryGetValue(registry, out var registrations) ||
            !registrations.TryGetValue(path, out var entry) || (id = Registration(entry, out var slot)) == 0)
            throw new KeyNotFoundException($"No registered game asset at '{path}'.");
        if (slot.Current.GetType() != typeof(T))
            throw new InvalidOperationException($"Asset '{path}' is '{entry.Type}', expected {typeof(T).FullName}.");

        if (!byPath.TryGetValue(path, out int index) || entries[index].Registration != id)
        {
            index = entries.Count;
            entries.Add((entry, id));
            byPath[path] = index;
        }
        return new AssetHandle<T>(owner, index);
    }

    /// <summary>Borrow the currently visible object. Resolve again after edits or reload.</summary>
    public bool TryResolve<T>(AssetHandle<T> handle, out T value) where T : ResourceBase
    {
        value = null;
        if (handle.Owner != owner || !Active || (uint)handle.Index >= (uint)entries.Count) return false;
        var (entry, id) = entries[handle.Index];
        if (Registration(entry, out var slot) != id ||
            slot.Current is not T current || current.GetType() != typeof(T)) return false;
        value = current;
        return true;
    }

    /// <summary>Explicit detached copy of the current value, including unsaved edits. No new registration.</summary>
    public T Copy<T>(AssetHandle<T> handle) where T : ResourceBase
    {
        if (!TryResolve(handle, out var value)) throw new InvalidOperationException("Inactive asset handle.");
        return (T)GeneratedAssetCodec.Decode(value.Serialize(), typeof(T).Name);
    }

    public void Dispose()
    {
        registry = null;
        byPath.Clear();
        entries.Clear();
    }
}
