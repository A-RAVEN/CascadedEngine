using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;

namespace Scripting.Managed.Assets;

public sealed record AssetReimportContext(
    string SourceRoot,
    string AssetRoot,
    string RelativeSourcePath,
    string RelativeProductPath,
    string SourceFullPath,
    string ProductFullPath,
    string MetaFullPath);

/// <summary>1:N 多产物导入的单个子产物描述（ANIM-01 D4）。</summary>
public sealed record ImportedSubProduct(
    string SubAssetKey,
    string RelativeProductPath,
    string ProductKind,
    string Role,
    IReadOnlyList<string> DependencyGuids,
    string ProductSha256,
    long ProductSizeBytes);

/// <summary>1:N 多产物导入上下文。</summary>
public sealed record MultiProductReimportContext(
    string ProjectRoot,
    string SourceRoot,
    string AssetRoot,
    string RelativeSourcePath,
    string SourceFullPath,
    string MetaFullPath,
    AssetArtifactManifest CurrentManifest,
    IReadOnlyDictionary<string, string> ExistingSubAssetGuids);

/// <summary>1:N 多产物导入结果。</summary>
public sealed record MultiProductImportResult(
    IReadOnlyList<ImportedSubProduct> Products,
    IReadOnlyDictionary<string, string> ExternalSourceHashes,
    string ImportSettingsHash,
    IReadOnlyList<string> Diagnostics = null);

public interface ISourceAssetReimporter
{
    string ImporterId { get; }
    IReadOnlyList<string> SourceExtensions { get; }
    string ProductExtension { get; }
    /// <summary>1:N 多产物导入器额外声明的合法产物后缀（默认空，保持 1:1 零破坏）。</summary>
    IReadOnlyList<string> AdditionalProductExtensions => Array.Empty<string>();
    /// <summary>
    /// 导入器实现版本（ASSET-06，零破坏默认成员）：版本变化时本地增量缓存立即失效并重算 <c>importHash</c>。
    /// </summary>
    int ImporterVersion => 1;
    /// <summary>
    /// 产物所属目标平台键（ASSET-06，零破坏默认成员；DDC 缓存键维度之一，默认 <c>"any"</c>）。
    /// </summary>
    string TargetPlatform => "any";
    /// <summary>
    /// 导入产物是否为确定性可共享缓存（ASSET-06，零破坏默认成员）：非确定性导入器显式返回 <c>false</c>，
    /// 仅走本地导入，不推送也不读取共享 DDC。
    /// </summary>
    bool IsDeterministicForSharedCache => true;
    string GetProductRelativePath(string relativeSourcePath);
    /// <summary>在后台工作线程执行：必须先写临时文件验证再原子替换 ProductFullPath，失败不得损坏旧产物。</summary>
    void Import(AssetReimportContext context, CancellationToken ct);
}

/// <summary>1:N 多产物自动重导入器扩展契约（ANIM-01 D1/D4）。</summary>
public interface IMultiProductSourceReimporter : ISourceAssetReimporter
{
    MultiProductImportResult ImportMulti(MultiProductReimportContext context, CancellationToken ct);
}

public sealed record AssetReloadEvent(
    IReadOnlyList<string> ChangedAssetPaths,
    IReadOnlyList<string> DeletedAssetPaths,
    long Generation);

/// <summary>
/// 主线程安全帧边界资产热重载事件总线。
/// 订阅自动关联当前 GameAssembly.AssetAccessInstance，在脚本换代或宿主关闭时自动清理，防止 ALC 委托泄漏。
/// </summary>
public static class AssetHotReloadHub
{
    private sealed class Subscription : IDisposable
    {
        internal readonly long Id;
        internal readonly long OwnerInstance;
        internal readonly Action<AssetReloadEvent> Handler;
        private int m_disposed;

        internal Subscription(long id, long ownerInstance, Action<AssetReloadEvent> handler)
        {
            Id = id;
            OwnerInstance = ownerInstance;
            Handler = handler;
        }

        public void Dispose()
        {
            if (Interlocked.Exchange(ref m_disposed, 1) != 0) return;
            lock (Gate) Subscribers.Remove(Id);
        }
    }

    private static readonly object Gate = new();
    private static readonly Dictionary<long, Subscription> Subscribers = new();
    private static long s_nextId;
    private static long s_generation;

    public static long Generation => Interlocked.Read(ref s_generation);

    public static IDisposable Subscribe(Action<AssetReloadEvent> handler) =>
        SubscribeForOwner(handler, GameAssembly.AssetAccessInstance);

    internal static IDisposable SubscribeForOwner(Action<AssetReloadEvent> handler, long ownerInstance)
    {
        ArgumentNullException.ThrowIfNull(handler);
        long id = Interlocked.Increment(ref s_nextId);
        var sub = new Subscription(id, ownerInstance, handler);
        lock (Gate) Subscribers[id] = sub;
        return sub;
    }

    internal static long PublishOnMainThread(IReadOnlyList<string> changedPaths, IReadOnlyList<string> deletedPaths)
    {
        long gen = Interlocked.Increment(ref s_generation);
        var ev = new AssetReloadEvent(
            changedPaths ?? Array.Empty<string>(),
            deletedPaths ?? Array.Empty<string>(),
            gen);
        PublishOnMainThread(ev);
        return gen;
    }

    internal static void PublishOnMainThread(AssetReloadEvent ev)
    {
        ArgumentNullException.ThrowIfNull(ev);
        Subscription[] snapshot;
        lock (Gate) snapshot = Subscribers.Values.ToArray();
        foreach (var sub in snapshot)
        {
            try
            {
                sub.Handler(ev);
            }
            catch (Exception ex)
            {
                Host.LogFromEditor($"[资产热重载] 订阅者异常已隔离：{ex.GetType().Name}: {ex.Message}");
            }
        }
    }

    internal static void ClearForOwner(long ownerInstance)
    {
        if (ownerInstance <= 0) return;
        lock (Gate)
        {
            foreach (long id in Subscribers.Where(kv => kv.Value.OwnerInstance == ownerInstance).Select(kv => kv.Key).ToList())
                Subscribers.Remove(id);
        }
    }

    internal static void ClearAll()
    {
        lock (Gate) Subscribers.Clear();
    }
}
