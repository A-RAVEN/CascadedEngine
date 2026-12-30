using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Threading;
using System.Threading.Tasks;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Editor;

/// <summary>
/// 编辑器通用非代码/非 Shader 资源自动重导入与热重载管线（ASSET-07）：
/// - 常驻双根 FileSystemWatcher（CAResources/ 源素材 + CAAssets/ 运行时资产）；
/// - 后台防抖合并、SHA-256 增量缓存（落工程本地 .cascaded/ 或无头临时目录旁，只读 SDK 零写入）；
/// - 原子写盘、失败 100% 保活旧产物、2s TTL 自写屏蔽表防回环、遵循 I2 哈希校验镜像删除；
/// - 主线程安全帧边界发布（Play 期间严格延后，停止 Play 后自动生效），零直接触碰 GPU/ImGui/AssetDatabase 线程违规。
/// </summary>
internal sealed class EditorAssetReimporter : IDisposable
{
    private sealed class CacheFile
    {
        [JsonPropertyName("schemaVersion")]
        public int SchemaVersion { get; set; } = 1;

        [JsonPropertyName("entries")]
        public Dictionary<string, CacheEntry> Entries { get; set; } = new(StringComparer.OrdinalIgnoreCase);
    }

    private sealed class CacheEntry
    {
        [JsonPropertyName("importerId")]
        public string ImporterId { get; set; } = string.Empty;

        [JsonPropertyName("productRel")]
        public string ProductRel { get; set; } = string.Empty;

        [JsonPropertyName("sourceSha256")]
        public string SourceSha256 { get; set; } = string.Empty;

        [JsonPropertyName("metaSha256")]
        public string MetaSha256 { get; set; } = string.Empty;

        [JsonPropertyName("productSha256")]
        public string ProductSha256 { get; set; } = string.Empty;
    }

    private sealed record PendingMirrorDelete(string SourceRel, string ProductRel, string ExpectedProductSha256);
    private sealed record SelfWriteStamp(string ExpectedHash, long ExpiresTickMs);

    private static readonly HashSet<string> IgnoredSourceExts = new(StringComparer.OrdinalIgnoreCase)
    {
        ".cs", ".slang", ".hslang", ".tmp",
    };

    private static readonly HashSet<string> IgnoredAssetExts = new(StringComparer.OrdinalIgnoreCase)
    {
        ".shlib", ".tmp", ".meta",
    };

    private static readonly JsonSerializerOptions CacheJsonOptions = new()
    {
        WriteIndented = true,
        PropertyNameCaseInsensitive = true,
    };

    private readonly string m_sourceRoot;
    private readonly string m_assetRoot;
    private readonly string m_cachePath;
    private readonly int m_debounceMs;
    private readonly CancellationTokenSource m_cts = new();
    private readonly object m_queueLock = new();
    private readonly object m_cacheLock = new();

    private readonly HashSet<string> m_pendingSourceChanges = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> m_pendingSourceDeletes = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> m_pendingAssetChanges = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> m_pendingAssetDeletes = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, SelfWriteStamp> m_selfWrites = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, long> m_selfDeletes = new(StringComparer.OrdinalIgnoreCase);

    private readonly object m_readyLock = new();
    private readonly HashSet<string> m_readyChangedAssets = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> m_readyDeletedAssets = new(StringComparer.OrdinalIgnoreCase);
    private readonly List<PendingMirrorDelete> m_readyMirrorDeletes = new();
    private readonly ConcurrentQueue<string> m_pendingLogs = new();

    private Dictionary<string, CacheEntry> m_cache = new(StringComparer.OrdinalIgnoreCase);
    private FileSystemWatcher m_sourceWatcher;
    private FileSystemWatcher m_assetWatcher;
    private Task m_workerTask;

    private long m_dueTickMs = long.MaxValue;
    private int m_browserDirty;
    private int m_fullRescanRequested;
    private long m_reimportCount;
    private long m_skippedCount;
    private long m_errorCount;
    private volatile string m_lastError = "-";
    private volatile bool m_active;
    private volatile bool m_disposed;

    internal bool Active => m_active && !m_disposed;
    internal long ReimportCount => Interlocked.Read(ref m_reimportCount);
    internal long SkippedCount => Interlocked.Read(ref m_skippedCount);
    internal long ErrorCount => Interlocked.Read(ref m_errorCount);
    internal string LastError => m_lastError;
    internal string CachePath => m_cachePath;
    internal bool HasPendingWork
    {
        get
        {
            if (m_workerTask is { IsCompleted: false }) return true;
            if (Interlocked.Read(ref m_dueTickMs) != long.MaxValue) return true;
            lock (m_readyLock)
                return m_readyChangedAssets.Count > 0 || m_readyDeletedAssets.Count > 0 || m_readyMirrorDeletes.Count > 0;
        }
    }

    internal EditorAssetReimporter(string sourceRoot, string assetRoot, string cachePathOverride = null, int? debounceMsOverride = null)
    {
        if (string.IsNullOrWhiteSpace(sourceRoot))
            throw new ArgumentException("sourceRoot 不能为空", nameof(sourceRoot));
        if (string.IsNullOrWhiteSpace(assetRoot))
            throw new ArgumentException("assetRoot 不能为空", nameof(assetRoot));

        m_sourceRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(sourceRoot));
        m_assetRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(assetRoot));
        m_cachePath = !string.IsNullOrWhiteSpace(cachePathOverride)
            ? Path.GetFullPath(cachePathOverride)
            : ComputeDefaultCachePath(m_sourceRoot, m_assetRoot);
        m_debounceMs = debounceMsOverride ?? ReadDebounceMs();

        Directory.CreateDirectory(m_sourceRoot);
        Directory.CreateDirectory(m_assetRoot);
        LoadCache();

        try
        {
            m_sourceWatcher = CreateWatcher(m_sourceRoot, isSource: true);
            if (!string.Equals(m_assetRoot, m_sourceRoot, StringComparison.OrdinalIgnoreCase))
                m_assetWatcher = CreateWatcher(m_assetRoot, isSource: false);
            m_active = true;
        }
        catch
        {
            Dispose();
            throw;
        }
    }

    internal static string ComputeDefaultCachePath(string sourceRoot, string assetRoot)
    {
        string srcParent = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(Path.GetFullPath(sourceRoot))) ?? sourceRoot;
        string dstParent = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(Path.GetFullPath(assetRoot))) ?? assetRoot;
        bool headless = Environment.GetEnvironmentVariable("CASCADED_EDITOR_HEADLESS") == "1";
        string cacheBase = (!string.Equals(srcParent, dstParent, StringComparison.OrdinalIgnoreCase) || headless)
            ? dstParent
            : srcParent;
        return Path.Combine(cacheBase, ".cascaded", "asset-import-cache.json");
    }

    private static int ReadDebounceMs()
    {
        string raw = Environment.GetEnvironmentVariable("CASCADED_ASSET_WATCH_DEBOUNCE_MS");
        if (int.TryParse(raw, out int parsed))
            return Math.Clamp(parsed, 20, 2000);
        return 200;
    }

    private FileSystemWatcher CreateWatcher(string directory, bool isSource)
    {
        var watcher = new FileSystemWatcher(directory)
        {
            IncludeSubdirectories = true,
            InternalBufferSize = 64 * 1024,
            NotifyFilter = NotifyFilters.FileName | NotifyFilters.DirectoryName | NotifyFilters.LastWrite | NotifyFilters.Size,
        };
        if (isSource)
        {
            watcher.Created += (_, e) => OnSourceEvent(e.FullPath, isMembershipChange: true, isDelete: false);
            watcher.Changed += (_, e) => OnSourceEvent(e.FullPath, isMembershipChange: false, isDelete: false);
            watcher.Deleted += (_, e) => OnSourceEvent(e.FullPath, isMembershipChange: true, isDelete: true);
            watcher.Renamed += (_, e) =>
            {
                OnSourceEvent(e.OldFullPath, isMembershipChange: true, isDelete: true);
                OnSourceEvent(e.FullPath, isMembershipChange: true, isDelete: false);
            };
        }
        else
        {
            watcher.Created += (_, e) => OnAssetEvent(e.FullPath, isMembershipChange: true, isDelete: false);
            watcher.Changed += (_, e) => OnAssetEvent(e.FullPath, isMembershipChange: false, isDelete: false);
            watcher.Deleted += (_, e) => OnAssetEvent(e.FullPath, isMembershipChange: true, isDelete: true);
            watcher.Renamed += (_, e) =>
            {
                OnAssetEvent(e.OldFullPath, isMembershipChange: true, isDelete: true);
                OnAssetEvent(e.FullPath, isMembershipChange: true, isDelete: false);
            };
        }
        watcher.Error += (_, _) =>
        {
            Interlocked.Exchange(ref m_fullRescanRequested, 1);
            Interlocked.Exchange(ref m_browserDirty, 1);
            ScheduleDebounce();
        };
        watcher.EnableRaisingEvents = true;
        return watcher;
    }

    private static bool TryNormalizeRelative(string root, string fullPath, out string rel)
    {
        rel = null;
        if (string.IsNullOrWhiteSpace(fullPath)) return false;
        try
        {
            string normFull = Path.GetFullPath(fullPath);
            string rawRel = Path.GetRelativePath(root, normFull).Replace('\\', '/');
            if (string.IsNullOrEmpty(rawRel) || rawRel == "." || rawRel.StartsWith("../", StringComparison.Ordinal) || rawRel == "..")
                return false;
            foreach (string seg in rawRel.Split('/'))
            {
                if (seg.Equals("obj", StringComparison.OrdinalIgnoreCase) ||
                    seg.Equals("bin", StringComparison.OrdinalIgnoreCase) ||
                    seg.Equals(".cascaded", StringComparison.OrdinalIgnoreCase) ||
                    seg.Equals("CAAssets.shader-manifests", StringComparison.OrdinalIgnoreCase) ||
                    seg.EndsWith(".shlib", StringComparison.OrdinalIgnoreCase))
                    return false;
            }
            rel = rawRel;
            return true;
        }
        catch (Exception)
        {
            return false;
        }
    }

    private void OnSourceEvent(string fullPath, bool isMembershipChange, bool isDelete)
    {
        if (m_disposed) return;
        if (!TryNormalizeRelative(m_sourceRoot, fullPath, out string rel)) return;

        bool isMeta = AssetMeta.IsMetaPath(rel);
        if (isMeta)
        {
            // Editing sidecar .meta (e.g. Audio import settings) maps back to its source asset.
            string targetRel = rel[..^AssetMeta.MetaExtension.Length];
            if (string.IsNullOrEmpty(targetRel)) return;
            string targetExt = Path.GetExtension(targetRel);
            if (IgnoredSourceExts.Contains(targetExt)) return;
            lock (m_queueLock)
            {
                m_pendingSourceChanges.Add(targetRel);
            }
            ScheduleDebounce();
            return;
        }

        string ext = Path.GetExtension(rel);
        if (IgnoredSourceExts.Contains(ext)) return;

        if (isMembershipChange)
            Interlocked.Exchange(ref m_browserDirty, 1);

        lock (m_queueLock)
        {
            if (isDelete)
            {
                m_pendingSourceDeletes.Add(rel);
                m_pendingSourceChanges.Remove(rel);
            }
            else
            {
                m_pendingSourceChanges.Add(rel);
                m_pendingSourceDeletes.Remove(rel);
            }
        }
        ScheduleDebounce();
    }

    private void OnAssetEvent(string fullPath, bool isMembershipChange, bool isDelete)
    {
        if (m_disposed) return;
        if (!TryNormalizeRelative(m_assetRoot, fullPath, out string rel)) return;
        string ext = Path.GetExtension(rel);
        if (IgnoredAssetExts.Contains(ext)) return;

        if (isMembershipChange)
            Interlocked.Exchange(ref m_browserDirty, 1);

        lock (m_queueLock)
        {
            if (isDelete)
            {
                m_pendingAssetDeletes.Add(rel);
                m_pendingAssetChanges.Remove(rel);
            }
            else
            {
                m_pendingAssetChanges.Add(rel);
                m_pendingAssetDeletes.Remove(rel);
            }
        }
        ScheduleDebounce();
    }

    private void ScheduleDebounce() =>
        Interlocked.Exchange(ref m_dueTickMs, Environment.TickCount64 + m_debounceMs);

    /// <summary>主动触发一次全量源目录增量扫描（例如脚本冷启动新注册可选包导入器后）。</summary>
    internal void RequestFullRescan()
    {
        if (m_disposed) return;
        Interlocked.Exchange(ref m_fullRescanRequested, 1);
        ScheduleDebounce();
    }

    /// <summary>仅在引擎主线程安全帧边界调用。</summary>
    internal void FlushMainThread(
        bool playBusy,
        Action onBrowserDirty = null,
        Func<string, (bool SkippedDirty, string Error)> reloadGameAsset = null,
        Action<string> reloadBinaryAsset = null,
        Func<string, bool> canDeleteProductAndRelease = null)
    {
        if (m_disposed) return;

        while (m_pendingLogs.TryDequeue(out string msg))
            Host.LogFromEditor(msg);

        // Clean up finished worker task exceptions if any
        if (m_workerTask is { IsCompleted: true })
        {
            try { m_workerTask.GetAwaiter().GetResult(); }
            catch (OperationCanceledException) { }
            catch (Exception ex)
            {
                RecordError("后台资源监听任务异常", ex.Message);
            }
            m_workerTask = null;
        }

        long due = Interlocked.Read(ref m_dueTickMs);
        if (m_workerTask == null && due <= Environment.TickCount64 &&
            Interlocked.CompareExchange(ref m_dueTickMs, long.MaxValue, due) == due)
        {
            m_workerTask = Task.Run(() => ProcessPendingBatch(m_cts.Token), m_cts.Token);
        }

        if (Interlocked.Exchange(ref m_browserDirty, 0) != 0)
            onBrowserDirty?.Invoke();

        // Strictly defer all live resource mutations & mirror product deletions while Play is active!
        if (playBusy) return;

        List<PendingMirrorDelete> mirrorDeletes = null;
        List<string> changed = null;
        List<string> deleted = null;
        lock (m_readyLock)
        {
            if (m_readyMirrorDeletes.Count > 0)
            {
                mirrorDeletes = new List<PendingMirrorDelete>(m_readyMirrorDeletes);
                m_readyMirrorDeletes.Clear();
            }
            if (m_readyChangedAssets.Count > 0)
            {
                changed = m_readyChangedAssets.OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToList();
                m_readyChangedAssets.Clear();
            }
            if (m_readyDeletedAssets.Count > 0)
            {
                deleted = m_readyDeletedAssets.OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToList();
                m_readyDeletedAssets.Clear();
            }
        }

        bool anyDeletedMirror = false;
        if (mirrorDeletes != null)
        {
            bool cacheDirty = false;
            foreach (var item in mirrorDeletes)
            {
                string srcFull = Path.Combine(m_sourceRoot, item.SourceRel.Replace('/', Path.DirectorySeparatorChar));
                if (File.Exists(srcFull)) continue; // Source reappeared before Play ended!
                if (!TryResolveSafeProductPath(item.ProductRel, out _, out string prodFull, out string prodErr))
                {
                    RecordError(item.SourceRel, prodErr);
                    lock (m_cacheLock) { cacheDirty |= m_cache.Remove(item.SourceRel); }
                    continue;
                }
                if (!File.Exists(prodFull))
                {
                    lock (m_cacheLock) { cacheDirty |= m_cache.Remove(item.SourceRel); }
                    continue;
                }
                string diskHash = TryComputeSha256(prodFull, m_cts.Token);
                if (!string.Equals(diskHash, item.ExpectedProductSha256, StringComparison.OrdinalIgnoreCase))
                {
                    m_pendingLogs.Enqueue($"[资产热重载] 跳过删除 {item.ProductRel}：磁盘产物已被外部修改（遵循 I2 保护）");
                    lock (m_cacheLock) { cacheDirty |= m_cache.Remove(item.SourceRel); }
                    continue;
                }
                if (canDeleteProductAndRelease != null && !canDeleteProductAndRelease(item.ProductRel))
                    continue;

                try
                {
                    RecordSelfDelete(item.ProductRel);
                    File.Delete(prodFull);
                    lock (m_cacheLock) { cacheDirty |= m_cache.Remove(item.SourceRel); }
                    (deleted ??= new List<string>()).Add(item.ProductRel);
                    anyDeletedMirror = true;
                    m_pendingLogs.Enqueue($"[资产热重载] 已清理过期镜像产物：{item.ProductRel}（源文件 {item.SourceRel} 已删除）");
                }
                catch (Exception ex)
                {
                    RecordError(item.ProductRel, "清理镜像产物失败：" + ex.Message);
                }
            }
            if (cacheDirty) SaveCacheSafe();
        }

        if (changed != null)
        {
            foreach (string rel in changed)
            {
                string prodFull = Path.Combine(m_assetRoot, rel.Replace('/', Path.DirectorySeparatorChar));
                if (!File.Exists(prodFull)) continue;
                string ext = Path.GetExtension(rel);
                if (string.Equals(ext, ".tex", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(ext, ".mesh", StringComparison.OrdinalIgnoreCase))
                {
                    try
                    {
                        reloadBinaryAsset?.Invoke(rel);
                    }
                    catch (Exception ex)
                    {
                        RecordError(rel, ex.Message);
                    }
                }
                else if (!string.Equals(ext, ".scene", StringComparison.OrdinalIgnoreCase) &&
                         AssetTypeCapabilities.ResolveIdentityStorage(rel, prodFull, AssetTargetRoot.RuntimeAssets) == AssetIdentityStorageMode.EmbeddedHeader)
                {
                    if (reloadGameAsset != null)
                    {
                        try
                        {
                            var (skippedDirty, err) = reloadGameAsset(rel);
                            if (skippedDirty && !string.IsNullOrEmpty(err))
                                Host.LogFromEditor("[资产热重载] " + err);
                            else if (!string.IsNullOrEmpty(err))
                                RecordError(rel, err);
                        }
                        catch (Exception ex)
                        {
                            RecordError(rel, ex.Message);
                        }
                    }
                }
            }
        }

        if ((changed != null && changed.Count > 0) || (deleted != null && deleted.Count > 0))
        {
            var uniqueChanged = changed?.Distinct(StringComparer.OrdinalIgnoreCase).OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToArray() ?? Array.Empty<string>();
            var uniqueDeleted = deleted?.Distinct(StringComparer.OrdinalIgnoreCase).OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToArray() ?? Array.Empty<string>();
            AssetHotReloadHub.PublishOnMainThread(uniqueChanged, uniqueDeleted);
        }

        if (anyDeletedMirror)
            onBrowserDirty?.Invoke();

        while (m_pendingLogs.TryDequeue(out string msg))
            Host.LogFromEditor(msg);
    }

    private void ProcessPendingBatch(CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        bool fullRescan = Interlocked.Exchange(ref m_fullRescanRequested, 0) != 0;

        string[] srcChanges;
        string[] srcDeletes;
        string[] assetChanges;
        string[] assetDeletes;
        lock (m_queueLock)
        {
            PruneSelfStampsLocked();
            srcChanges = m_pendingSourceChanges.ToArray();
            srcDeletes = m_pendingSourceDeletes.ToArray();
            assetChanges = m_pendingAssetChanges.ToArray();
            assetDeletes = m_pendingAssetDeletes.ToArray();
            m_pendingSourceChanges.Clear();
            m_pendingSourceDeletes.Clear();
            m_pendingAssetChanges.Clear();
            m_pendingAssetDeletes.Clear();
        }

        var expandedSrcChanges = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (fullRescan && Directory.Exists(m_sourceRoot))
        {
            foreach (string file in EnumerateSafeFiles(m_sourceRoot))
            {
                if (TryNormalizeRelative(m_sourceRoot, file, out string rel) &&
                    !AssetMeta.IsMetaPath(rel) && !IgnoredSourceExts.Contains(Path.GetExtension(rel)))
                    expandedSrcChanges.Add(rel);
            }
        }
        foreach (string rel in srcChanges)
        {
            string full = Path.Combine(m_sourceRoot, rel.Replace('/', Path.DirectorySeparatorChar));
            if (Directory.Exists(full))
            {
                // Directory renamed/moved into CAResources: scan its files.
                foreach (string file in EnumerateSafeFiles(full))
                {
                    if (TryNormalizeRelative(m_sourceRoot, file, out string childRel) &&
                        !AssetMeta.IsMetaPath(childRel) && !IgnoredSourceExts.Contains(Path.GetExtension(childRel)))
                        expandedSrcChanges.Add(childRel);
                }
            }
            else if (File.Exists(full))
            {
                expandedSrcChanges.Add(rel);
            }
        }

        bool cacheDirty = false;
        bool needRetryLater = false;

        // 1. Handle source file/directory deletions (I2 safe hash-checked mirror cleanup).
        if (srcDeletes.Length > 0 || fullRescan)
        {
            List<(string SourceRel, CacheEntry Entry)> deletedEntries = new();
            lock (m_cacheLock)
            {
                foreach (var kv in m_cache)
                {
                    string srcRel = kv.Key;
                    bool matched = false;
                    foreach (string del in srcDeletes)
                    {
                        if (string.Equals(srcRel, del, StringComparison.OrdinalIgnoreCase) ||
                            srcRel.StartsWith(del + "/", StringComparison.OrdinalIgnoreCase))
                        {
                            matched = true;
                            break;
                        }
                    }
                    if (!matched && fullRescan)
                    {
                        string full = Path.Combine(m_sourceRoot, srcRel.Replace('/', Path.DirectorySeparatorChar));
                        if (!File.Exists(full)) matched = true;
                    }
                    if (matched)
                    {
                        string full = Path.Combine(m_sourceRoot, srcRel.Replace('/', Path.DirectorySeparatorChar));
                        if (!File.Exists(full))
                            deletedEntries.Add((srcRel, kv.Value));
                    }
                }
            }
            foreach (var (srcRel, entry) in deletedEntries)
            {
                ct.ThrowIfCancellationRequested();
                string prodFull = Path.Combine(m_assetRoot, entry.ProductRel.Replace('/', Path.DirectorySeparatorChar));
                if (!File.Exists(prodFull))
                {
                    lock (m_cacheLock) { cacheDirty |= m_cache.Remove(srcRel); }
                    continue;
                }
                string diskHash = TryComputeSha256(prodFull, ct);
                if (diskHash == null)
                {
                    needRetryLater = true;
                    lock (m_queueLock) m_pendingSourceDeletes.Add(srcRel);
                    continue;
                }
                if (string.Equals(diskHash, entry.ProductSha256, StringComparison.OrdinalIgnoreCase))
                {
                    lock (m_readyLock)
                        m_readyMirrorDeletes.Add(new PendingMirrorDelete(srcRel, entry.ProductRel, entry.ProductSha256));
                }
                else
                {
                    m_pendingLogs.Enqueue($"[资产热重载] 源文件 {srcRel} 已删除，但产物 {entry.ProductRel} 已被手工修改，予以保留");
                    lock (m_cacheLock) { cacheDirty |= m_cache.Remove(srcRel); }
                }
            }
        }

        bool singleRoot = m_assetWatcher == null;
        var effectiveAssetChanges = new HashSet<string>(assetChanges, StringComparer.OrdinalIgnoreCase);
        var effectiveAssetDeletes = new HashSet<string>(assetDeletes, StringComparer.OrdinalIgnoreCase);
        if (singleRoot)
        {
            foreach (string del in srcDeletes)
            {
                if (!AssetMeta.IsMetaPath(del) && !IgnoredAssetExts.Contains(Path.GetExtension(del)))
                    effectiveAssetDeletes.Add(del);
            }
        }

        // 2. Process source creations/modifications via dynamic reimporter lookup.
        foreach (string srcRel in expandedSrcChanges.OrderBy(p => p, StringComparer.OrdinalIgnoreCase))
        {
            ct.ThrowIfCancellationRequested();
            string ext = Path.GetExtension(srcRel);
            var reimporter = AssetTypeCapabilities.FindReimporterForExtension(ext);
            if (reimporter == null)
            {
                if (singleRoot && !IgnoredAssetExts.Contains(ext))
                    effectiveAssetChanges.Add(srcRel);
                continue;
            }

            string srcFull = Path.Combine(m_sourceRoot, srcRel.Replace('/', Path.DirectorySeparatorChar));
            if (!File.Exists(srcFull)) continue;
            if ((File.GetAttributes(srcFull) & FileAttributes.ReparsePoint) != 0) continue;

            string srcHash = TryComputeSha256(srcFull, ct);
            if (srcHash == null)
            {
                needRetryLater = true;
                lock (m_queueLock) m_pendingSourceChanges.Add(srcRel);
                continue;
            }
            string metaFull = AssetMeta.MetaPathFor(srcFull);
            string metaHash = File.Exists(metaFull) ? (TryComputeSha256(metaFull, ct) ?? string.Empty) : string.Empty;

            string rawProdRel;
            try { rawProdRel = reimporter.GetProductRelativePath(srcRel); }
            catch (Exception ex)
            {
                RecordError(srcRel, ex.Message);
                continue;
            }
            if (!TryResolveSafeProductPath(rawProdRel, out string prodRel, out string prodFull, out string pathErr))
            {
                RecordError(srcRel, pathErr);
                continue;
            }

            CacheEntry existing;
            lock (m_cacheLock) m_cache.TryGetValue(srcRel, out existing);
            if (existing != null &&
                string.Equals(existing.ImporterId, reimporter.ImporterId, StringComparison.Ordinal) &&
                string.Equals(existing.ProductRel, prodRel, StringComparison.OrdinalIgnoreCase) &&
                string.Equals(existing.SourceSha256, srcHash, StringComparison.OrdinalIgnoreCase) &&
                string.Equals(existing.MetaSha256, metaHash, StringComparison.OrdinalIgnoreCase) &&
                File.Exists(prodFull))
            {
                string existingProdHash = TryComputeSha256(prodFull, ct);
                if (string.Equals(existingProdHash, existing.ProductSha256, StringComparison.OrdinalIgnoreCase))
                {
                    Interlocked.Increment(ref m_skippedCount);
                    continue;
                }
            }

            try
            {
                var ctx = new AssetReimportContext(m_sourceRoot, m_assetRoot, srcRel, prodRel, srcFull, prodFull, metaFull);
                reimporter.Import(ctx, ct);
                string prodHash = TryComputeSha256(prodFull, ct) ?? string.Empty;
                RecordSelfWrite(prodRel, prodHash);
                lock (m_cacheLock)
                {
                    m_cache[srcRel] = new CacheEntry
                    {
                        ImporterId = reimporter.ImporterId,
                        ProductRel = prodRel,
                        SourceSha256 = srcHash,
                        MetaSha256 = metaHash,
                        ProductSha256 = prodHash,
                    };
                }
                cacheDirty = true;
                Interlocked.Increment(ref m_reimportCount);
                m_lastError = "-";
                lock (m_readyLock) m_readyChangedAssets.Add(prodRel);
                m_pendingLogs.Enqueue($"[资产热重载] 自动重导入成功：{srcRel} → {prodRel}（{reimporter.ImporterId}）");
            }
            catch (OperationCanceledException)
            {
                throw;
            }
            catch (Exception ex)
            {
                RecordError(srcRel, ex.Message);
            }
        }

        if (cacheDirty) SaveCacheSafe();

        // 3. Process external CAAssets/ changes & deletions (skipping self-written echoes).
        var expandedAssetChanges = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (string rel in effectiveAssetChanges)
        {
            ct.ThrowIfCancellationRequested();
            string full = Path.Combine(m_assetRoot, rel.Replace('/', Path.DirectorySeparatorChar));
            if (Directory.Exists(full))
            {
                foreach (string child in EnumerateSafeFiles(full))
                {
                    if (TryNormalizeRelative(m_assetRoot, child, out string childRel) &&
                        !IgnoredAssetExts.Contains(Path.GetExtension(childRel)))
                        expandedAssetChanges.Add(childRel);
                }
            }
            else if (File.Exists(full))
            {
                expandedAssetChanges.Add(rel);
            }
        }

        foreach (string rel in expandedAssetChanges)
        {
            ct.ThrowIfCancellationRequested();
            string full = Path.Combine(m_assetRoot, rel.Replace('/', Path.DirectorySeparatorChar));
            if (!File.Exists(full)) continue;
            string diskHash = TryComputeSha256(full, ct);
            if (diskHash == null)
            {
                needRetryLater = true;
                lock (m_queueLock)
                {
                    if (singleRoot) m_pendingSourceChanges.Add(rel);
                    else m_pendingAssetChanges.Add(rel);
                }
                continue;
            }
            if (IsSuppressedSelfWrite(rel, diskHash))
                continue;
            lock (m_readyLock) m_readyChangedAssets.Add(rel);
        }

        foreach (string rel in effectiveAssetDeletes)
        {
            ct.ThrowIfCancellationRequested();
            if (IsSuppressedSelfDelete(rel))
                continue;
            lock (m_readyLock) m_readyDeletedAssets.Add(rel);
        }

        if (needRetryLater)
            ScheduleDebounce();
    }

    private bool TryResolveSafeProductPath(string rawProductRel, out string normProductRel, out string fullProductPath, out string error)
    {
        normProductRel = null;
        fullProductPath = null;
        error = null;
        if (string.IsNullOrWhiteSpace(rawProductRel))
        {
            error = "导入器返回了空的产物相对路径";
            return false;
        }
        string trimmed = rawProductRel.Trim();
        if (Path.IsPathRooted(trimmed))
        {
            error = $"导入器产物路径不能为绝对路径：{rawProductRel}";
            return false;
        }
        string normalized = trimmed.Replace('\\', '/');
        string[] segments = normalized.Split('/');
        foreach (string seg in segments)
        {
            if (seg.Length == 0 || seg == "." || seg == ".." ||
                seg.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 ||
                seg.Equals("obj", StringComparison.OrdinalIgnoreCase) ||
                seg.Equals("bin", StringComparison.OrdinalIgnoreCase) ||
                seg.Equals(".cascaded", StringComparison.OrdinalIgnoreCase) ||
                seg.Equals("CAAssets.shader-manifests", StringComparison.OrdinalIgnoreCase))
            {
                error = $"导入器产物路径包含非法或受限段：{rawProductRel}";
                return false;
            }
        }
        string ext = Path.GetExtension(normalized);
        if (AssetMeta.IsMetaPath(normalized) || IgnoredAssetExts.Contains(ext))
        {
            error = $"导入器不允许写入受保护后缀：{rawProductRel}";
            return false;
        }
        try
        {
            string candidate = Path.GetFullPath(Path.Combine(m_assetRoot, normalized.Replace('/', Path.DirectorySeparatorChar)));
            var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
            string prefix = m_assetRoot + Path.DirectorySeparatorChar;
            if (!candidate.StartsWith(prefix, cmp))
            {
                error = $"导入器产物路径越界逃逸出 CAAssets 根目录：{rawProductRel}";
                return false;
            }
            normProductRel = normalized;
            fullProductPath = candidate;
            return true;
        }
        catch (Exception ex)
        {
            error = $"导入器产物路径无效（{rawProductRel}）：{ex.Message}";
            return false;
        }
    }

    private void RecordError(string path, string message)
    {
        Interlocked.Increment(ref m_errorCount);
        string summary = $"{path}: {message}".Replace('\r', ' ').Replace('\n', ' ');
        m_lastError = summary;
        m_pendingLogs.Enqueue($"[资产热重载] 导入/重载失败（已保活旧产物）：{summary}");
    }

    private void RecordSelfWrite(string productRel, string productHash)
    {
        lock (m_queueLock)
            m_selfWrites[productRel] = new SelfWriteStamp(productHash, Environment.TickCount64 + 2000);
    }

    private void RecordSelfDelete(string productRel)
    {
        lock (m_queueLock)
            m_selfDeletes[productRel] = Environment.TickCount64 + 2000;
    }

    private bool IsSuppressedSelfWrite(string productRel, string currentDiskHash)
    {
        lock (m_queueLock)
        {
            PruneSelfStampsLocked();
            if (!m_selfWrites.TryGetValue(productRel, out var stamp)) return false;
            return string.Equals(stamp.ExpectedHash, currentDiskHash, StringComparison.OrdinalIgnoreCase);
        }
    }

    private bool IsSuppressedSelfDelete(string productRel)
    {
        lock (m_queueLock)
        {
            PruneSelfStampsLocked();
            return m_selfDeletes.ContainsKey(productRel);
        }
    }

    private void PruneSelfStampsLocked()
    {
        long now = Environment.TickCount64;
        foreach (string key in m_selfWrites.Where(kv => kv.Value.ExpiresTickMs <= now).Select(kv => kv.Key).ToList())
            m_selfWrites.Remove(key);
        foreach (string key in m_selfDeletes.Where(kv => kv.Value <= now).Select(kv => kv.Key).ToList())
            m_selfDeletes.Remove(key);
    }

    private static IEnumerable<string> EnumerateSafeFiles(string root)
    {
        var stack = new Stack<string>();
        stack.Push(root);
        while (stack.Count > 0)
        {
            string dir = stack.Pop();
            IEnumerable<string> subs;
            try { subs = Directory.EnumerateDirectories(dir); }
            catch (Exception) { continue; }
            foreach (string sub in subs)
            {
                try
                {
                    if ((File.GetAttributes(sub) & FileAttributes.ReparsePoint) != 0) continue;
                    string name = Path.GetFileName(sub);
                    if (name.Equals("obj", StringComparison.OrdinalIgnoreCase) ||
                        name.Equals("bin", StringComparison.OrdinalIgnoreCase) ||
                        name.Equals(".cascaded", StringComparison.OrdinalIgnoreCase)) continue;
                    stack.Push(sub);
                }
                catch (Exception) { }
            }
            IEnumerable<string> files;
            try { files = Directory.EnumerateFiles(dir); }
            catch (Exception) { continue; }
            foreach (string f in files)
            {
                bool skip = false;
                try { skip = (File.GetAttributes(f) & FileAttributes.ReparsePoint) != 0; }
                catch (Exception) { skip = true; }
                if (!skip) yield return f;
            }
        }
    }

    private static string TryComputeSha256(string fullPath, CancellationToken ct)
    {
        for (int attempt = 0; attempt < 5; ++attempt)
        {
            ct.ThrowIfCancellationRequested();
            try
            {
                using var fs = new FileStream(fullPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
                byte[] hash = SHA256.HashData(fs);
                return Convert.ToHexString(hash).ToLowerInvariant();
            }
            catch (FileNotFoundException)
            {
                return null;
            }
            catch (DirectoryNotFoundException)
            {
                return null;
            }
            catch (IOException) when (attempt < 4)
            {
                Thread.Sleep(25 * (1 << attempt));
            }
            catch (UnauthorizedAccessException) when (attempt < 4)
            {
                Thread.Sleep(25 * (1 << attempt));
            }
            catch (Exception)
            {
                return null;
            }
        }
        return null;
    }

    private void LoadCache()
    {
        lock (m_cacheLock)
        {
            m_cache = new Dictionary<string, CacheEntry>(StringComparer.OrdinalIgnoreCase);
            if (!File.Exists(m_cachePath)) return;
            try
            {
                string raw = File.ReadAllText(m_cachePath);
                var doc = JsonSerializer.Deserialize<CacheFile>(raw, CacheJsonOptions);
                if (doc?.Entries != null)
                {
                    foreach (var kv in doc.Entries)
                        if (!string.IsNullOrWhiteSpace(kv.Key) && kv.Value != null)
                            m_cache[kv.Key] = kv.Value;
                }
            }
            catch (Exception)
            {
                // Corrupt cache file safely starts fresh without blocking editor.
                m_cache.Clear();
            }
        }
    }

    private void SaveCacheSafe()
    {
        try
        {
            CacheFile snapshot;
            lock (m_cacheLock)
            {
                snapshot = new CacheFile
                {
                    SchemaVersion = 1,
                    Entries = new Dictionary<string, CacheEntry>(m_cache, StringComparer.OrdinalIgnoreCase),
                };
            }
            string parent = Path.GetDirectoryName(m_cachePath);
            if (!string.IsNullOrEmpty(parent))
                Directory.CreateDirectory(parent);
            byte[] bytes = JsonSerializer.SerializeToUtf8Bytes(snapshot, CacheJsonOptions);
            AssetMeta.WriteBytesAtomic(m_cachePath, bytes);
        }
        catch (Exception ex)
        {
            m_pendingLogs.Enqueue($"[资产热重载] 写入增量缓存失败：{ex.Message}");
        }
    }

    public void Dispose()
    {
        if (m_disposed) return;
        m_disposed = true;
        m_active = false;
        try { m_sourceWatcher?.Dispose(); } catch (Exception) { }
        try { m_assetWatcher?.Dispose(); } catch (Exception) { }
        m_sourceWatcher = null;
        m_assetWatcher = null;
        try { m_cts.Cancel(); } catch (ObjectDisposedException) { }
        try { m_workerTask?.Wait(3000); } catch (Exception) { }
        m_workerTask = null;
        m_cts.Dispose();
    }
}
