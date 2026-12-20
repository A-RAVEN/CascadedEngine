using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using Scripting.Generated.Bindings.CsScript;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets;

// Native callbacks target these host types. A live native resource therefore
// retains one replaceable payload rather than a factory or delegate in an old ALC.
internal sealed class GameResourceSlot : ResourceBase
{
    internal static readonly ConditionalWeakTable<GameResourceSlot, string> Types = new();
    internal string Path;
    internal volatile ResourceBase Payload;
    internal AssetDatabase.AssetDocument Editor;
    internal long Revision;
    internal GameResourceSlot(string id, ResourceBase value)
    {
        Payload = value;
        Types.Add(this, id);
    }
    internal ResourceBase Current => GameResourceReload.Current?.Prepared.GetValueOrDefault(this) ?? Payload;
    public override byte[] Serialize() => Current.Serialize();
}

internal sealed class GameResourceFactory(string id) : AssetFactoryBase
{
    // A native-only Create has no managed consumer for the factory FIFO.
    [ThreadStatic] private static string requested;
    internal static ResourceBase CreateRegistered(IResourceRegistry registry, string type, string path)
    {
        var previous = requested;
        requested = type;
        try
        {
            registry.CreateResource(type, path);
            return Dequeue(type);
        }
        finally { requested = previous; }
    }

    public override string GetResourceType() => id;
    public override ResourceBase Create()
    {
        var prepared = TakePrepared(id);
        var slot = new GameResourceSlot(id, prepared ?? GeneratedAssetCodec.Find(id).CreateValue());
        if (requested == id) Enqueue(slot);
        return slot;
    }
}

internal sealed class GameResourceReload : IDisposable
{
    internal sealed record Entry(string Type, WeakReference<GameResourceSlot> Slot);
    internal static readonly ConditionalWeakTable<IResourceRegistry, Dictionary<string, Entry>> Entries = new();
    [ThreadStatic] internal static GameResourceReload Current;
    internal readonly Dictionary<GameResourceSlot, ResourceBase> Prepared = new();
    internal bool Ready { get; private set; }
    private readonly Stack<Action> undo = new();
    private readonly IResourceRegistry registry;
    private readonly ResourceBase[] pending;
    private bool committed;

    private GameResourceReload(IResourceRegistry registry)
    {
        this.registry = registry;
        pending = AssetFactoryBase.PendingSnapshot();
        registry.BeginScriptReload();
    }

    internal static GameResourceReload Begin()
    {
        if (Current != null) throw new InvalidOperationException("资源切换正在进行");
        return Current = new(Host.GameAssets().Registry);
    }

    internal void Record(Action action) => undo.Push(action);

    internal void Prepare(Dictionary<string, GeneratedAssetCodec> previous, Dictionary<string, GeneratedAssetCodec> next)
    {
        AssetDatabase.ValidateFactories(registry, next.Keys);
        foreach (var pair in AssetDatabase.OpenDocuments)
            if (pair.Value == registry) pair.Key.ValidateForReload();
        foreach (var (slot, id) in GameResourceSlot.Types)
        {
            if (!previous.ContainsKey(id) || !AssetDatabase.IsRegistered(slot)) continue;
            var path = slot.Path ?? id;
            if (!next.ContainsKey(id)) throw new AssetFormatException(path, $"缺少资源类型 {id}");
            var live = slot.Payload.Serialize();
            slot.Editor?.CheckPreview(live);
            var bytes = slot.Editor?.ReloadValue ?? live;
            Prepared.Add(slot, GeneratedAssetCodec.Decode(bytes, path));
        }
        foreach (var id in previous.Keys)
            if (!next.ContainsKey(id)) AssetDatabase.RemoveGameFactories(id, this);
        Ready = true;
    }

    internal void Commit()
    {
        // OnStart has already run against the candidate values. It cannot take over a live preview.
        foreach (var (slot, payload) in Prepared) slot.Editor?.CheckPrepared(slot, payload.Serialize());
        registry.EndScriptReload(true);
        foreach (var (slot, payload) in Prepared)
        {
            slot.Payload = payload;
            slot.Editor?.OnPublished(slot);
        }
        committed = true;
        undo.Clear();
    }

    public void Dispose()
    {
        Current = null;
        if (committed) return;
        registry.EndScriptReload(false);
        AssetFactoryBase.RestorePending(pending);
        while (undo.TryPop(out var action)) action();
    }
}
