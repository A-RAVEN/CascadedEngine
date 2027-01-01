using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.Loader;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Threading;
using System.Threading.Tasks;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Editor;

internal sealed record UnattendedImportSummary(
    int Imported,
    int CacheHits,
    int Skipped,
    int Pushed,
    int ManifestEntries);

/// <summary>
/// 编辑器通用非代码/非 Shader 资源自动重导入、源-产清单同步与 DDC 缓存水合管线（ASSET-07 + ASSET-06）：
/// - 支持普通双根工程与稀疏无源工程（无 CAResources/ 时绝不创建空目录，通过工程根监听等待恢复）；
/// - 启动期显式执行一次 HydrateMissingArtifacts（不静默覆盖手工修改产物，输出结构化诊断）；
/// - 有源可信 importHash 匹配时经 IArtifactCacheBackend 读穿验签跳过本地重导；本地导入后原子回写
///   可写 AssetArtifacts.json 并按需推送 DDC；
/// - 实时删除（I2）在 !Play.Busy 安全帧边界复核后清理产物、本地 L1 缓存与可写 AssetArtifacts.json 条目
///   防重启复活；防抖窗内先处理 Created 再清理 Deleted 避免目录重命名竞争；fullRescan/稀疏缺源绝不误删；
/// - 增量缓存记录 importerVersion + platform 失效；支持脚本换代取消隔离（CancelGenerationAndWait）。
/// </summary>
internal sealed class EditorAssetReimporter : IDisposable
{
    private sealed class CacheFile
    {
        [JsonPropertyName("schemaVersion")]
        public int SchemaVersion { get; set; } = 2;

        [JsonPropertyName("entries")]
        public Dictionary<string, CacheEntry> Entries { get; set; } = new(StringComparer.OrdinalIgnoreCase);
    }

    private sealed class SubProductCacheEntry
    {
        [JsonPropertyName("subAssetKey")]
        public string SubAssetKey { get; set; } = string.Empty;

        [JsonPropertyName("assetGuid")]
        public string AssetGuid { get; set; } = string.Empty;

        [JsonPropertyName("productRel")]
        public string ProductRel { get; set; } = string.Empty;

        [JsonPropertyName("productSha256")]
        public string ProductSha256 { get; set; } = string.Empty;

        [JsonPropertyName("productKind")]
        public string ProductKind { get; set; } = string.Empty;

        [JsonPropertyName("role")]
        public string Role { get; set; } = string.Empty;

        [JsonPropertyName("dependencyGuids")]
        public List<string> DependencyGuids { get; set; } = new();
    }

    private sealed class CacheEntry
    {
        [JsonPropertyName("importerId")]
        public string ImporterId { get; set; } = string.Empty;

        [JsonPropertyName("importerVersion")]
        public int ImporterVersion { get; set; } = 1;

        [JsonPropertyName("platform")]
        public string Platform { get; set; } = "any";

        [JsonPropertyName("productRel")]
        public string ProductRel { get; set; } = string.Empty;

        [JsonPropertyName("sourceSha256")]
        public string SourceSha256 { get; set; } = string.Empty;

        [JsonPropertyName("metaSha256")]
        public string MetaSha256 { get; set; } = string.Empty;

        [JsonPropertyName("productSha256")]
        public string ProductSha256 { get; set; } = string.Empty;

        [JsonPropertyName("importSettingsHash")]
        public string ImportSettingsHash { get; set; } = string.Empty;

        [JsonPropertyName("externalSourceHashes")]
        public Dictionary<string, string> ExternalSourceHashes { get; set; }

        [JsonPropertyName("subProducts")]
        public List<SubProductCacheEntry> SubProducts { get; set; }
    }

    private sealed record PendingMirrorDelete(string SourceRel, string ProductRel, string ExpectedProductSha256, bool IsDiffCleanup = false);
    private sealed record PendingSyncRequest(string ProductRel, bool Force);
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

    private readonly string m_projectRoot;
    private readonly string m_sourceRoot;
    private readonly string m_assetRoot;
    private readonly string m_cachePath;
    private readonly bool m_manifestWritable;
    private readonly bool m_ownsCacheBackend;
    private readonly bool m_pushToRemote;
    private readonly string m_localCacheDir;
    private readonly IArtifactCacheBackend m_cacheBackend;
    private readonly int m_debounceMs;
    private readonly CancellationTokenSource m_cts = new();
    private readonly object m_generationLock = new();
    private CancellationTokenSource m_generationCts;

    private readonly object m_queueLock = new();
    private readonly object m_cacheLock = new();
    private readonly object m_manifestLock = new();
    private readonly object m_watcherLock = new();

    private readonly HashSet<string> m_pendingSourceChanges = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> m_pendingSourceDeletes = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> m_pendingAssetChanges = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> m_pendingAssetDeletes = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, bool> m_pendingSyncRequests = new(StringComparer.OrdinalIgnoreCase);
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
    private FileSystemWatcher m_projectRootWatcher;
    private Task m_workerTask;

    private long m_dueTickMs = long.MaxValue;
    private int m_browserDirty;
    private int m_fullRescanRequested;
    private int m_startupHydrationRequested;
    private long m_reimportCount;
    private long m_skippedCount;
    private long m_errorCount;
    private long m_hydratedCount;
    private long m_cacheHitCount;
    private long m_cachePushCount;
    private volatile string m_lastError = "-";
    private volatile bool m_active;
    private volatile bool m_disposed;

    internal bool Active => m_active && !m_disposed;
    internal long ReimportCount => Interlocked.Read(ref m_reimportCount);
    internal long SkippedCount => Interlocked.Read(ref m_skippedCount);
    internal long ErrorCount => Interlocked.Read(ref m_errorCount);
    internal long HydratedCount => Interlocked.Read(ref m_hydratedCount);
    internal long CacheHitCount => Interlocked.Read(ref m_cacheHitCount);
    internal long CachePushCount => Interlocked.Read(ref m_cachePushCount);
    internal string LastError => m_lastError;
    internal string CachePath => m_cachePath;
    internal string ProjectRoot => m_projectRoot;
    internal bool ManifestWritable => m_manifestWritable;
    internal IArtifactCacheBackend CacheBackend => m_cacheBackend;
    internal bool HasPendingWork
    {
        get
        {
            if (m_workerTask is { IsCompleted: false }) return true;
            if (Interlocked.Read(ref m_dueTickMs) != long.MaxValue) return true;
            if (Volatile.Read(ref m_startupHydrationRequested) != 0) return true;
            lock (m_queueLock)
                if (m_pendingSyncRequests.Count > 0) return true;
            lock (m_readyLock)
                return m_readyChangedAssets.Count > 0 || m_readyDeletedAssets.Count > 0 || m_readyMirrorDeletes.Count > 0;
        }
    }

    internal EditorAssetReimporter(
        string sourceRoot,
        string assetRoot,
        string cachePathOverride = null,
        int? debounceMsOverride = null,
        string projectRootOverride = null,
        bool? manifestWritableOverride = null,
        IArtifactCacheBackend cacheBackendOverride = null,
        bool? pushToCacheOverride = null)
    {
        if (string.IsNullOrWhiteSpace(assetRoot))
            throw new ArgumentException("assetRoot 不能为空", nameof(assetRoot));

        m_assetRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(assetRoot));
        m_sourceRoot = !string.IsNullOrWhiteSpace(sourceRoot)
            ? Path.TrimEndingDirectorySeparator(Path.GetFullPath(sourceRoot))
            : string.Empty;
        m_projectRoot = ResolveProjectRoot(projectRootOverride, m_sourceRoot, m_assetRoot);
        m_cachePath = !string.IsNullOrWhiteSpace(cachePathOverride)
            ? Path.GetFullPath(cachePathOverride)
            : ComputeDefaultCachePath(m_sourceRoot, m_assetRoot, m_projectRoot);
        m_debounceMs = debounceMsOverride ?? ReadDebounceMs();
        m_manifestWritable = manifestWritableOverride ?? DetermineDefaultManifestWritable(m_projectRoot, m_assetRoot);
        m_generationCts = CancellationTokenSource.CreateLinkedTokenSource(m_cts.Token);

        // 绝不在无源稀疏工程中擅自创建空的 CAResources/ 目录（ASSET-06 D4）。
        Directory.CreateDirectory(m_assetRoot);
        LoadCache();

        if (cacheBackendOverride != null)
        {
            m_cacheBackend = cacheBackendOverride;
            m_ownsCacheBackend = false;
            m_pushToRemote = pushToCacheOverride ?? !cacheBackendOverride.IsReadOnly;
        }
        else if (!string.IsNullOrEmpty(m_projectRoot) && Directory.Exists(m_projectRoot))
        {
            if (ArtifactCacheConfig.TryLoad(m_projectRoot, out var cfg, out string cfgCode, out string cfgErr))
            {
                m_localCacheDir = cfg.LocalDir;
                m_pushToRemote = pushToCacheOverride ?? cfg.Push;
                m_cacheBackend = BuildRuntimeCacheBackend(cfg, m_pushToRemote);
                m_ownsCacheBackend = m_cacheBackend != null;
            }
            else
            {
                RecordError("artifactCache", $"{cfgCode}: {cfgErr}");
            }
        }

        try
        {
            bool singleRoot = !string.IsNullOrEmpty(m_sourceRoot) &&
                string.Equals(m_assetRoot, m_sourceRoot, StringComparison.OrdinalIgnoreCase);

            if (!string.IsNullOrEmpty(m_sourceRoot) && Directory.Exists(m_sourceRoot))
            {
                m_sourceWatcher = CreateWatcher(m_sourceRoot, isSource: true);
            }
            else if (!string.IsNullOrEmpty(m_projectRoot) && Directory.Exists(m_projectRoot) && !singleRoot)
            {
                m_projectRootWatcher = CreateProjectRootWatcher(m_projectRoot);
            }

            if (!singleRoot || m_sourceWatcher == null)
            {
                m_assetWatcher = CreateWatcher(m_assetRoot, isSource: false);
            }

            m_active = true;

            // ASSET-06 D4：构造并激活后，显式调度一次启动期缺失产物自动水合（不依赖脚本换代）。
            if (!string.IsNullOrEmpty(m_projectRoot) && AssetArtifactManifest.Exists(m_projectRoot))
            {
                RequestStartupHydration();
            }
        }
        catch
        {
            Dispose();
            throw;
        }
    }

    private static string ResolveProjectRoot(string explicitProjectRoot, string sourceRoot, string assetRoot)
    {
        if (!string.IsNullOrWhiteSpace(explicitProjectRoot))
            return Path.TrimEndingDirectorySeparator(Path.GetFullPath(explicitProjectRoot));

        string envProject = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT");
        if (!string.IsNullOrWhiteSpace(envProject) && Directory.Exists(envProject))
            return Path.TrimEndingDirectorySeparator(Path.GetFullPath(envProject));

        if (!string.IsNullOrEmpty(sourceRoot))
        {
            string srcParent = Path.GetDirectoryName(sourceRoot);
            if (!string.IsNullOrEmpty(srcParent))
                return Path.TrimEndingDirectorySeparator(srcParent);
        }

        string dstParent = Path.GetDirectoryName(assetRoot);
        return string.IsNullOrEmpty(dstParent) ? assetRoot : Path.TrimEndingDirectorySeparator(dstParent);
    }

    private static bool DetermineDefaultManifestWritable(string projectRoot, string assetRoot)
    {
        string explicitFlag = Environment.GetEnvironmentVariable("CASCADED_ASSET_WRITE_MANIFEST");
        if (explicitFlag == "1") return true;
        if (explicitFlag == "0") return false;
        if (Environment.GetEnvironmentVariable("CASCADED_EDITOR_HEADLESS") == "1")
            return false;
        if (string.IsNullOrEmpty(projectRoot)) return false;
        string expectedAssets = Path.Combine(projectRoot, AssetArtifactManifest.AssetRootName);
        return string.Equals(
            Path.TrimEndingDirectorySeparator(assetRoot),
            Path.TrimEndingDirectorySeparator(expectedAssets),
            StringComparison.OrdinalIgnoreCase);
    }

    private static IArtifactCacheBackend BuildRuntimeCacheBackend(ArtifactCacheConfig cfg, bool allowRemotePush)
    {
        if (cfg == null || string.IsNullOrEmpty(cfg.LocalDir)) return null;
        IArtifactCacheBackend l1 = new FileSystemArtifactCache(cfg.LocalDir, cfg.ReadOnly, "l1");
        if (cfg.Disabled || !cfg.HasRemote) return l1;

        bool remoteReadOnly = cfg.ReadOnly || !allowRemotePush;
        IArtifactCacheBackend l2 = null;
        if (!string.IsNullOrEmpty(cfg.RemoteDir))
            l2 = new FileSystemArtifactCache(cfg.RemoteDir, remoteReadOnly, "shared");
        if (!string.IsNullOrEmpty(cfg.RemoteUrl))
        {
            var http = new HttpArtifactCache(cfg.RemoteUrl, cfg.AuthTokenEnvVar, remoteReadOnly, backendId: "http");
            l2 = l2 == null ? http : new CompositeArtifactCache(l2, http, "l2");
        }
        return l2 == null ? l1 : new CompositeArtifactCache(l1, l2);
    }

    internal static string ComputeDefaultCachePath(string sourceRoot, string assetRoot, string projectRoot = null)
    {
        string srcParent = !string.IsNullOrEmpty(sourceRoot)
            ? (Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(Path.GetFullPath(sourceRoot))) ?? sourceRoot)
            : (projectRoot ?? string.Empty);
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

    private FileSystemWatcher CreateProjectRootWatcher(string projectRoot)
    {
        var watcher = new FileSystemWatcher(projectRoot)
        {
            IncludeSubdirectories = false,
            NotifyFilter = NotifyFilters.DirectoryName,
        };
        void CheckRestored(string fullPath)
        {
            if (m_disposed || string.IsNullOrEmpty(m_sourceRoot)) return;
            if (!string.Equals(Path.TrimEndingDirectorySeparator(fullPath), m_sourceRoot, StringComparison.OrdinalIgnoreCase))
                return;
            if (!Directory.Exists(m_sourceRoot)) return;
            lock (m_watcherLock)
            {
                if (m_disposed || m_sourceWatcher != null) return;
                try
                {
                    m_sourceWatcher = CreateWatcher(m_sourceRoot, isSource: true);
                    m_pendingLogs.Enqueue("[资产热重载] 检测到 CAResources/ 已恢复，已补挂源目录监听");
                    Interlocked.Exchange(ref m_browserDirty, 1);
                    RequestFullRescan();
                }
                catch (Exception ex)
                {
                    RecordError("CAResources", "补挂源目录监听失败：" + ex.Message);
                }
            }
        }
        watcher.Created += (_, e) => CheckRestored(e.FullPath);
        watcher.Renamed += (_, e) => CheckRestored(e.FullPath);
        watcher.EnableRaisingEvents = true;
        return watcher;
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
        if (string.IsNullOrWhiteSpace(root) || string.IsNullOrWhiteSpace(fullPath)) return false;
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
        if (m_disposed || string.IsNullOrEmpty(m_sourceRoot)) return;
        if (!TryNormalizeRelative(m_sourceRoot, fullPath, out string rel)) return;

        bool isMeta = AssetMeta.IsMetaPath(rel);
        if (isMeta)
        {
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

    private void ScheduleDebounce(int? overrideMs = null) =>
        Interlocked.Exchange(ref m_dueTickMs, Environment.TickCount64 + (overrideMs ?? m_debounceMs));

    /// <summary>主动触发一次全量源目录增量扫描（例如脚本冷启动新注册可选包导入器后）。</summary>
    internal void RequestFullRescan()
    {
        if (m_disposed) return;
        Interlocked.Exchange(ref m_fullRescanRequested, 1);
        ScheduleDebounce();
    }

    /// <summary>显式调度一次启动期缺失产物自动水合（ASSET-06 D4）。</summary>
    internal void RequestStartupHydration()
    {
        if (m_disposed) return;
        Interlocked.Exchange(ref m_startupHydrationRequested, 1);
        ScheduleDebounce(0);
    }

    /// <summary>将单个源资产或有源产物入队执行后台异步重新导入（PROTOCOL.md `reimport-artifact`）。</summary>
    internal void RequestReimportSource(string sourceRel)
    {
        if (m_disposed || string.IsNullOrWhiteSpace(sourceRel)) return;
        string norm = sourceRel.Trim().Replace('\\', '/');
        lock (m_cacheLock) m_cache.Remove(norm);
        lock (m_queueLock)
        {
            m_pendingSourceDeletes.Remove(norm);
            m_pendingSourceChanges.Add(norm);
        }
        ScheduleDebounce(0);
    }

    /// <summary>将单个清单产物入队执行后台异步 DDC 拉取水合（PROTOCOL.md `sync-artifact`）。</summary>
    internal void RequestSyncArtifact(string productRel, bool force = false)
    {
        if (m_disposed || string.IsNullOrWhiteSpace(productRel)) return;
        string norm = productRel.Trim().Replace('\\', '/');
        lock (m_queueLock)
        {
            if (m_pendingSyncRequests.TryGetValue(norm, out bool existingForce))
                m_pendingSyncRequests[norm] = existingForce || force;
            else
                m_pendingSyncRequests[norm] = force;
        }
        ScheduleDebounce(0);
    }

    /// <summary>
    /// 脚本换代取消隔离（ASSET-06 D4）：取消当前代际后台重导任务并等待退出，替换全新代际 CTS，
    /// 保证卸载旧 ALC 时不残留任何对旧版导入器的引用。
    /// </summary>
    internal void CancelGenerationAndWait(int timeoutMs = 3000)
    {
        if (m_disposed) return;
        CancellationTokenSource oldGen;
        lock (m_generationLock)
        {
            oldGen = m_generationCts;
            m_generationCts = CancellationTokenSource.CreateLinkedTokenSource(m_cts.Token);
        }
        try { oldGen?.Cancel(); } catch (ObjectDisposedException) { }
        Task activeTask = m_workerTask;
        if (activeTask != null && !activeTask.IsCompleted)
        {
            try { activeTask.Wait(timeoutMs); } catch (Exception) { }
        }
        try { oldGen?.Dispose(); } catch (Exception) { }
    }

    private CancellationToken CurrentGenerationToken()
    {
        lock (m_generationLock)
            return m_generationCts?.Token ?? m_cts.Token;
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
            CancellationToken genToken = CurrentGenerationToken();
            m_workerTask = Task.Run(() => ProcessPendingBatch(genToken), genToken);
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
            var manifestRemovals = new List<string>();
            foreach (var item in mirrorDeletes)
            {
                if (!item.IsDiffCleanup && !string.IsNullOrEmpty(m_sourceRoot))
                {
                    string srcFull = Path.Combine(m_sourceRoot, item.SourceRel.Replace('/', Path.DirectorySeparatorChar));
                    if (File.Exists(srcFull)) continue; // Source reappeared before Play ended!
                }
                if (!TryResolveSafeProductPath(item.ProductRel, out _, out string prodFull, out string prodErr))
                {
                    RecordError(item.SourceRel, prodErr);
                    if (!item.IsDiffCleanup) lock (m_cacheLock) { cacheDirty |= m_cache.Remove(item.SourceRel); }
                    continue;
                }
                if (!File.Exists(prodFull))
                {
                    if (!item.IsDiffCleanup) lock (m_cacheLock) { cacheDirty |= m_cache.Remove(item.SourceRel); }
                    manifestRemovals.Add(item.ProductRel);
                    continue;
                }
                string diskHash = TryComputeSha256(prodFull, m_cts.Token);
                if (!string.Equals(diskHash, item.ExpectedProductSha256, StringComparison.OrdinalIgnoreCase))
                {
                    m_pendingLogs.Enqueue($"[资产热重载] 跳过删除 {item.ProductRel}：磁盘产物已被外部修改（遵循 I2 保护）");
                    if (!item.IsDiffCleanup) lock (m_cacheLock) { cacheDirty |= m_cache.Remove(item.SourceRel); }
                    continue;
                }
                if (canDeleteProductAndRelease != null && !canDeleteProductAndRelease(item.ProductRel))
                    continue;

                try
                {
                    RecordSelfDelete(item.ProductRel);
                    File.Delete(prodFull);
                    TryRemoveEmptyImportedParentDir(prodFull);
                    if (!item.IsDiffCleanup) lock (m_cacheLock) { cacheDirty |= m_cache.Remove(item.SourceRel); }
                    manifestRemovals.Add(item.ProductRel);
                    (deleted ??= new List<string>()).Add(item.ProductRel);
                    anyDeletedMirror = true;
                    string reason = item.IsDiffCleanup
                        ? $"源文件 {item.SourceRel} 重导后不再产出该子资产"
                        : $"源文件 {item.SourceRel} 已删除";
                    m_pendingLogs.Enqueue($"[资产热重载] 已清理过期镜像产物：{item.ProductRel}（{reason}）");
                }
                catch (Exception ex)
                {
                    RecordError(item.ProductRel, "清理镜像产物失败：" + ex.Message);
                }
            }
            if (cacheDirty) SaveCacheSafe();
            if (manifestRemovals.Count > 0)
            {
                RemoveManifestEntriesAndLocalCacheSafe(manifestRemovals);
            }
        }

        if (changed != null)
        {
            foreach (string rel in changed)
            {
                string prodFull = Path.Combine(m_assetRoot, rel.Replace('/', Path.DirectorySeparatorChar));
                if (!File.Exists(prodFull)) continue;
                string ext = Path.GetExtension(rel);
                if (string.Equals(ext, ".tex", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(ext, ".mesh", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(ext, ".skel", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(ext, ".anim", StringComparison.OrdinalIgnoreCase))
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

    private void RemoveManifestEntriesAndLocalCacheSafe(IReadOnlyList<string> productPaths)
    {
        if (string.IsNullOrEmpty(m_projectRoot) || !AssetArtifactManifest.Exists(m_projectRoot))
            return;
        lock (m_manifestLock)
        {
            if (!AssetArtifactManifest.TryLoad(m_projectRoot, out var manifest, out _, out _))
                return;
            var updated = manifest;
            bool changed = false;
            foreach (string prod in productPaths)
            {
                var existing = updated.FindByProductPath(prod);
                if (existing == null) continue;
                TryDeleteLocalCacheObject(existing);
                updated = updated.RemoveByProductPath(prod);
                changed = true;
            }
            if (changed && m_manifestWritable)
            {
                try
                {
                    updated.Save(m_projectRoot);
                }
                catch (Exception ex)
                {
                    RecordError(AssetArtifactManifest.FileName, "移除已删产物清单条目失败：" + ex.Message);
                }
            }
        }
    }

    private void TryDeleteLocalCacheObject(AssetArtifactEntry entry)
    {
        if (string.IsNullOrEmpty(m_localCacheDir) || entry == null) return;
        try
        {
            var key = new ArtifactCacheKey(entry.Platform, entry.AssetGuid, entry.ImportHash);
            if (!key.IsValid()) return;
            string objPath = Path.Combine(m_localCacheDir, key.Platform, key.AssetGuid, key.ImportHash);
            if (File.Exists(objPath)) File.Delete(objPath);
        }
        catch (Exception) { }
    }

    private void ProcessPendingBatch(CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        bool startupHydration = Interlocked.Exchange(ref m_startupHydrationRequested, 0) != 0;
        bool fullRescan = Interlocked.Exchange(ref m_fullRescanRequested, 0) != 0;

        string[] srcChanges;
        string[] srcDeletes;
        string[] assetChanges;
        string[] assetDeletes;
        PendingSyncRequest[] syncRequests;
        lock (m_queueLock)
        {
            PruneSelfStampsLocked();
            srcChanges = m_pendingSourceChanges.ToArray();
            srcDeletes = m_pendingSourceDeletes.ToArray();
            assetChanges = m_pendingAssetChanges.ToArray();
            assetDeletes = m_pendingAssetDeletes.ToArray();
            syncRequests = m_pendingSyncRequests.Select(kv => new PendingSyncRequest(kv.Key, kv.Value)).ToArray();
            m_pendingSourceChanges.Clear();
            m_pendingSourceDeletes.Clear();
            m_pendingAssetChanges.Clear();
            m_pendingAssetDeletes.Clear();
            m_pendingSyncRequests.Clear();
        }

        // 0. Startup auto-hydration & explicit sync-artifact requests (never overwrite hand-edited files unless force=true).
        if (startupHydration)
        {
            HydrateManifestEntries(filterProductPath: null, force: false, ct);
        }
        foreach (var req in syncRequests)
        {
            ct.ThrowIfCancellationRequested();
            HydrateManifestEntries(filterProductPath: req.ProductRel, force: req.Force, ct);
        }

        bool hasSourceDir = !string.IsNullOrEmpty(m_sourceRoot) && Directory.Exists(m_sourceRoot);
        var expandedSrcChanges = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (fullRescan && hasSourceDir)
        {
            foreach (string file in EnumerateSafeFiles(m_sourceRoot))
            {
                if (TryNormalizeRelative(m_sourceRoot, file, out string rel) &&
                    !AssetMeta.IsMetaPath(rel) && !IgnoredSourceExts.Contains(Path.GetExtension(rel)))
                    expandedSrcChanges.Add(rel);
            }
        }
        if (hasSourceDir)
        {
            foreach (string rel in srcChanges)
            {
                string full = Path.Combine(m_sourceRoot, rel.Replace('/', Path.DirectorySeparatorChar));
                if (Directory.Exists(full))
                {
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
        }

        bool cacheDirty = false;
        bool needRetryLater = false;
        bool singleRoot = m_assetWatcher == null && hasSourceDir;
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

        // Load manifest snapshot once for this batch (for GUID reuse & DDC read-through).
        AssetArtifactManifest batchManifest = LoadManifestSnapshotSafe(out bool manifestValid);
        var manifestUpserts = new List<AssetArtifactEntry>();

        // Route external dependency changes (e.g. .bin or external textures referenced by .gltf) back to owning source(s)!
        if (hasSourceDir && expandedSrcChanges.Count > 0)
        {
            var depTriggeredSources = new List<string>();
            foreach (string changedRel in expandedSrcChanges)
            {
                if (manifestValid)
                {
                    foreach (string ownerSrc in batchManifest.FindSourcesDependingOnExternalFile(changedRel))
                        depTriggeredSources.Add(ownerSrc);
                }
                lock (m_cacheLock)
                {
                    foreach (var kv in m_cache)
                    {
                        if (kv.Value?.ExternalSourceHashes != null &&
                            kv.Value.ExternalSourceHashes.Keys.Any(k => string.Equals(k, changedRel, StringComparison.OrdinalIgnoreCase)))
                            depTriggeredSources.Add(kv.Key);
                    }
                }
            }
            foreach (string ownerSrc in depTriggeredSources)
            {
                string ownerFull = Path.Combine(m_sourceRoot, ownerSrc.Replace('/', Path.DirectorySeparatorChar));
                if (File.Exists(ownerFull)) expandedSrcChanges.Add(ownerSrc);
            }
        }

        // Snapshot source hashes of deleted entries BEFORE processing Created so directory/file renames preserve assetGuid (1:1 & 1:N)!
        var deletedGuidBySourceHash = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var deletedSubGuidsBySourceHash = new Dictionary<string, Dictionary<string, string>>(StringComparer.OrdinalIgnoreCase);
        if (srcDeletes.Length > 0 && manifestValid)
        {
            foreach (var entry in batchManifest.Entries)
            {
                foreach (string del in srcDeletes)
                {
                    if (string.Equals(entry.SourcePath, del, StringComparison.OrdinalIgnoreCase) ||
                        entry.SourcePath.StartsWith(del + "/", StringComparison.OrdinalIgnoreCase))
                    {
                        if (string.IsNullOrEmpty(entry.SubAssetKey))
                        {
                            deletedGuidBySourceHash.TryAdd(entry.SourceSha256, entry.AssetGuid);
                        }
                        else
                        {
                            if (!deletedSubGuidsBySourceHash.TryGetValue(entry.SourceSha256, out var subMap))
                            {
                                subMap = new Dictionary<string, string>(StringComparer.Ordinal);
                                deletedSubGuidsBySourceHash[entry.SourceSha256] = subMap;
                            }
                            subMap.TryAdd(entry.SubAssetKey, entry.AssetGuid);
                        }
                        break;
                    }
                }
            }
        }

        // 1. Process Created/Modified sources FIRST (ASSET-06 D4: avoids race on directory/file rename in same debounce window).
        var newlyProducedPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var updatedDependencyGuids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (hasSourceDir)
        {
            var pendingQueue = new Queue<string>(expandedSrcChanges.OrderBy(p => p, StringComparer.OrdinalIgnoreCase));
            var processedInBatch = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            while (pendingQueue.Count > 0)
            {
                string srcRel = pendingQueue.Dequeue();
                if (!processedInBatch.Add(srcRel)) continue;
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

                if (reimporter is IMultiProductSourceReimporter multiReimporter)
                {
                    ProcessMultiProductSource(
                        srcRel, srcFull, metaFull, srcHash, metaHash, multiReimporter,
                        ref batchManifest, manifestValid, deletedSubGuidsBySourceHash,
                        manifestUpserts, newlyProducedPaths, updatedDependencyGuids,
                        ref cacheDirty, ct);
                    // Enqueue downstream sources depending on any updated skeleton GUIDs in this batch.
                    foreach (string depGuid in updatedDependencyGuids)
                    {
                        foreach (string dependentSrc in batchManifest.FindSourcesDependingOnGuid(depGuid))
                        {
                            if (!processedInBatch.Contains(dependentSrc))
                            {
                                string depFull = Path.Combine(m_sourceRoot, dependentSrc.Replace('/', Path.DirectorySeparatorChar));
                                if (File.Exists(depFull)) pendingQueue.Enqueue(dependentSrc);
                            }
                        }
                    }
                    continue;
                }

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

                int importerVersion = reimporter.ImporterVersion;
                string platform = string.IsNullOrWhiteSpace(reimporter.TargetPlatform) ? "any" : reimporter.TargetPlatform;
                string importHash = AssetArtifactManifest.ComputeImportHash(
                    reimporter.ImporterId, importerVersion, platform, srcHash, metaHash);

                // Authoritative GUID determination (ASSET-06 D2): .meta vs manifest conflict => E_ARTIFACT_GUID_MISMATCH.
                var manifestByProd = manifestValid ? batchManifest.FindByProductPath(prodRel) : null;
                string assetGuid = ResolveAuthoritativeGuid(
                    srcRel, metaFull, srcHash, manifestByProd, deletedGuidBySourceHash, out string guidErr);
                if (guidErr != null)
                {
                    RecordError(srcRel, guidErr);
                    continue;
                }

                // Local incremental cache check (now includes ImporterVersion & Platform invalidation!).
                CacheEntry existing;
                lock (m_cacheLock) m_cache.TryGetValue(srcRel, out existing);
                if (existing != null &&
                    string.Equals(existing.ImporterId, reimporter.ImporterId, StringComparison.Ordinal) &&
                    existing.ImporterVersion == importerVersion &&
                    string.Equals(existing.Platform ?? "any", platform, StringComparison.Ordinal) &&
                    string.Equals(existing.ProductRel, prodRel, StringComparison.OrdinalIgnoreCase) &&
                    string.Equals(existing.SourceSha256, srcHash, StringComparison.OrdinalIgnoreCase) &&
                    string.Equals(existing.MetaSha256, metaHash, StringComparison.OrdinalIgnoreCase) &&
                    File.Exists(prodFull))
                {
                    string existingProdHash = TryComputeSha256(prodFull, ct);
                    if (string.Equals(existingProdHash, existing.ProductSha256, StringComparison.OrdinalIgnoreCase))
                    {
                        newlyProducedPaths.Add(prodRel);
                        Interlocked.Increment(ref m_skippedCount);
                        // Ensure manifest stays in sync if writable and entry was missing/stale.
                        if (m_manifestWritable && (manifestByProd == null ||
                            !string.Equals(manifestByProd.ImportHash, importHash, StringComparison.OrdinalIgnoreCase) ||
                            !string.Equals(manifestByProd.ProductSha256, existingProdHash, StringComparison.OrdinalIgnoreCase)))
                        {
                            long existingSize = new FileInfo(prodFull).Length;
                            manifestUpserts.Add(new AssetArtifactEntry(
                                assetGuid, prodRel, srcRel, reimporter.ImporterId, importerVersion, platform,
                                srcHash, metaHash, importHash, existingProdHash, existingSize));
                        }
                        continue;
                    }
                }

                // DDC read-through (ASSET-06 D3): only when deterministic + manifest has trusted entry with matching importHash!
                bool fetchedFromCache = false;
                if (reimporter.IsDeterministicForSharedCache &&
                    m_cacheBackend != null &&
                    manifestByProd != null &&
                    string.Equals(manifestByProd.ImportHash, importHash, StringComparison.OrdinalIgnoreCase) &&
                    string.Equals(manifestByProd.AssetGuid, assetGuid, StringComparison.OrdinalIgnoreCase) &&
                    AssetArtifactPaths.IsValidSha256Hex(manifestByProd.ProductSha256) &&
                    manifestByProd.ProductSizeBytes >= 0)
                {
                    var key = new ArtifactCacheKey(platform, assetGuid, importHash);
                    if (key.IsValid())
                    {
                        var fetch = m_cacheBackend.TryFetchToFile(
                            key, prodFull, manifestByProd.ProductSha256, manifestByProd.ProductSizeBytes, ct);
                        if (fetch.IsHit)
                        {
                            fetchedFromCache = true;
                            RecordSelfWrite(prodRel, manifestByProd.ProductSha256);
                            lock (m_cacheLock)
                            {
                                m_cache[srcRel] = new CacheEntry
                                {
                                    ImporterId = reimporter.ImporterId,
                                    ImporterVersion = importerVersion,
                                    Platform = platform,
                                    ProductRel = prodRel,
                                    SourceSha256 = srcHash,
                                    MetaSha256 = metaHash,
                                    ProductSha256 = manifestByProd.ProductSha256,
                                };
                            }
                            cacheDirty = true;
                            newlyProducedPaths.Add(prodRel);
                            Interlocked.Increment(ref m_cacheHitCount);
                            Interlocked.Increment(ref m_reimportCount);
                            m_lastError = "-";
                            lock (m_readyLock) m_readyChangedAssets.Add(prodRel);
                            m_pendingLogs.Enqueue($"[资产热重载] DDC 缓存命中跳过本地导入：{srcRel} → {prodRel}（backend={fetch.BackendId}）");
                        }
                        else if (fetch.Status == ArtifactCacheFetchStatus.IntegrityMismatch)
                        {
                            m_pendingLogs.Enqueue($"[资产热重载] DDC 缓存验签失败，回退本地导入 {srcRel}：{fetch.Diagnostic}");
                        }
                    }
                }

                if (fetchedFromCache) continue;

                // Local deterministic import.
                try
                {
                    var ctx = new AssetReimportContext(m_sourceRoot, m_assetRoot, srcRel, prodRel, srcFull, prodFull, metaFull);
                    reimporter.Import(ctx, ct);
                    string prodHash = TryComputeSha256(prodFull, ct) ?? string.Empty;
                    long prodSize = File.Exists(prodFull) ? new FileInfo(prodFull).Length : 0;
                    RecordSelfWrite(prodRel, prodHash);
                    lock (m_cacheLock)
                    {
                        m_cache[srcRel] = new CacheEntry
                        {
                            ImporterId = reimporter.ImporterId,
                            ImporterVersion = importerVersion,
                            Platform = platform,
                            ProductRel = prodRel,
                            SourceSha256 = srcHash,
                            MetaSha256 = metaHash,
                            ProductSha256 = prodHash,
                        };
                    }
                    cacheDirty = true;
                    newlyProducedPaths.Add(prodRel);
                    Interlocked.Increment(ref m_reimportCount);
                    m_lastError = "-";
                    lock (m_readyLock) m_readyChangedAssets.Add(prodRel);
                    m_pendingLogs.Enqueue($"[资产热重载] 自动重导入成功：{srcRel} → {prodRel}（{reimporter.ImporterId}）");

                    if (AssetArtifactPaths.IsValidSha256Hex(prodHash))
                    {
                        var newEntry = new AssetArtifactEntry(
                            assetGuid, prodRel, srcRel, reimporter.ImporterId, importerVersion, platform,
                            srcHash, metaHash, importHash, prodHash, prodSize);
                        if (m_manifestWritable)
                            manifestUpserts.Add(newEntry);

                        if (reimporter.IsDeterministicForSharedCache && m_cacheBackend != null && !m_cacheBackend.IsReadOnly)
                        {
                            var key = new ArtifactCacheKey(platform, assetGuid, importHash);
                            string putDiag = null;
                            if (key.IsValid() && m_cacheBackend.TryPutFromFile(key, prodFull, prodHash, ct, out putDiag))
                            {
                                Interlocked.Increment(ref m_cachePushCount);
                            }
                            else if (!string.IsNullOrEmpty(putDiag))
                            {
                                m_pendingLogs.Enqueue($"[资产热重载] 写入 DDC 缓存跳过/失败（不影响本地产物）：{prodRel} — {putDiag}");
                            }
                        }
                    }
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
        }

        if (manifestUpserts.Count > 0 && m_manifestWritable && !string.IsNullOrEmpty(m_projectRoot))
        {
            UpsertManifestEntriesSafe(manifestUpserts);
        }

        // 2. Process real-time source deletions AFTER Created (ASSET-06 D4):
        //    ONLY live Watcher.Deleted / Renamed events while CAResources/ exists trigger I2 mirror cleanup;
        //    fullRescan or sparse checkout missing sources NEVER delete tracked CAAssets/ products!
        if (srcDeletes.Length > 0 && hasSourceDir)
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
                var productsToCheck = new List<(string ProdRel, string ExpectedSha)>();
                if (entry.SubProducts != null && entry.SubProducts.Count > 0)
                {
                    foreach (var sp in entry.SubProducts)
                        if (!string.IsNullOrEmpty(sp.ProductRel))
                            productsToCheck.Add((sp.ProductRel, sp.ProductSha256));
                }
                else if (!string.IsNullOrEmpty(entry.ProductRel))
                {
                    productsToCheck.Add((entry.ProductRel, entry.ProductSha256));
                }

                bool allHandled = true;
                foreach (var (prodRel, expectedSha) in productsToCheck)
                {
                    if (newlyProducedPaths.Contains(prodRel))
                        continue;
                    string prodFull = Path.Combine(m_assetRoot, prodRel.Replace('/', Path.DirectorySeparatorChar));
                    if (!File.Exists(prodFull))
                    {
                        RemoveManifestEntriesAndLocalCacheSafe(new[] { prodRel });
                        continue;
                    }
                    string diskHash = TryComputeSha256(prodFull, ct);
                    if (diskHash == null)
                    {
                        needRetryLater = true;
                        allHandled = false;
                        lock (m_queueLock) m_pendingSourceDeletes.Add(srcRel);
                        continue;
                    }
                    if (string.Equals(diskHash, expectedSha, StringComparison.OrdinalIgnoreCase))
                    {
                        lock (m_readyLock)
                            m_readyMirrorDeletes.Add(new PendingMirrorDelete(srcRel, prodRel, expectedSha, IsDiffCleanup: false));
                    }
                    else
                    {
                        m_pendingLogs.Enqueue($"[资产热重载] 源文件 {srcRel} 已删除，但产物 {prodRel} 已被手工修改，予以保留");
                    }
                }
                if (allHandled)
                {
                    lock (m_cacheLock) { cacheDirty |= m_cache.Remove(srcRel); }
                }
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

    /// <summary>同步/启动水合缺失产物：仅拉取清单登记的机器导入产物，严格验签且默认保护手工修改文件。</summary>
    internal int HydrateManifestEntries(string filterProductPath, bool force, CancellationToken ct)
    {
        if (string.IsNullOrEmpty(m_projectRoot) || !AssetArtifactManifest.Exists(m_projectRoot))
            return 0;

        AssetArtifactManifest manifest = LoadManifestSnapshotSafe(out bool valid);
        if (!valid || manifest.Entries.Count == 0)
            return 0;

        if (m_cacheBackend == null)
        {
            m_pendingLogs.Enqueue("[资产水合] 产物缓存后端不可用，跳过水合");
            return 0;
        }

        int hydrated = 0;
        foreach (var entry in manifest.Entries)
        {
            ct.ThrowIfCancellationRequested();
            if (!string.IsNullOrEmpty(filterProductPath) &&
                !string.Equals(entry.ProductPath, filterProductPath, StringComparison.OrdinalIgnoreCase))
            {
                continue;
            }

            if (!TryResolveSafeProductPath(entry.ProductPath, out string prodRel, out string prodFull, out string pathErr))
            {
                RecordError(entry.ProductPath, pathErr);
                continue;
            }

            if (File.Exists(prodFull))
            {
                string existingHash = TryComputeSha256(prodFull, ct);
                if (string.Equals(existingHash, entry.ProductSha256, StringComparison.OrdinalIgnoreCase))
                {
                    if (!string.IsNullOrEmpty(filterProductPath))
                    {
                        m_pendingLogs.Enqueue($"[资产水合] {prodRel} 已在盘且哈希一致，无需重复拉取");
                    }
                    continue;
                }
                if (!force)
                {
                    m_pendingLogs.Enqueue($"[资产水合] 跳过 {prodRel}：磁盘已有手工修改产物（哈希不符，未指定 force 绝不静默覆盖）");
                    continue;
                }
            }

            var key = new ArtifactCacheKey(entry.Platform, entry.AssetGuid, entry.ImportHash);
            if (!key.IsValid())
            {
                RecordError(prodRel, "清单缓存键非法，跳过水合");
                continue;
            }

            var result = m_cacheBackend.TryFetchToFile(key, prodFull, entry.ProductSha256, entry.ProductSizeBytes, ct);
            if (result.IsHit)
            {
                RecordSelfWrite(prodRel, entry.ProductSha256);
                Interlocked.Increment(ref m_hydratedCount);
                Interlocked.Increment(ref m_cacheHitCount);
                Interlocked.Exchange(ref m_browserDirty, 1);
                lock (m_readyLock) m_readyChangedAssets.Add(prodRel);
                hydrated++;
                m_pendingLogs.Enqueue($"[资产水合] 已从 DDC 自动水合：{prodRel}（backend={result.BackendId}, bytes={result.BytesWritten}）");
            }
            else
            {
                m_pendingLogs.Enqueue($"[资产水合] 未水合 {prodRel}：status={result.Status}" +
                    (string.IsNullOrEmpty(result.Diagnostic) ? string.Empty : $"（{result.Diagnostic}）"));
            }
        }
        return hydrated;
    }

    private void ProcessMultiProductSource(
        string srcRel,
        string srcFull,
        string metaFull,
        string srcHash,
        string metaHash,
        IMultiProductSourceReimporter multiReimporter,
        ref AssetArtifactManifest batchManifest,
        bool manifestValid,
        Dictionary<string, Dictionary<string, string>> deletedSubGuidsBySourceHash,
        List<AssetArtifactEntry> manifestUpserts,
        HashSet<string> newlyProducedPaths,
        HashSet<string> updatedDependencyGuids,
        ref bool cacheDirty,
        CancellationToken ct)
    {
        int importerVersion = multiReimporter.ImporterVersion;
        string platform = string.IsNullOrWhiteSpace(multiReimporter.TargetPlatform) ? "any" : multiReimporter.TargetPlatform;

        var oldManifestEntries = manifestValid
            ? batchManifest.FindAllBySourcePath(srcRel)
            : Array.Empty<AssetArtifactEntry>();

        // 1. Check incremental cache (including external deps, importSettingsHash, all sub-products & target skeleton hashes).
        CacheEntry existing;
        lock (m_cacheLock) m_cache.TryGetValue(srcRel, out existing);
        if (existing != null &&
            existing.SubProducts != null && existing.SubProducts.Count > 0 &&
            string.Equals(existing.ImporterId, multiReimporter.ImporterId, StringComparison.Ordinal) &&
            existing.ImporterVersion == importerVersion &&
            string.Equals(existing.Platform ?? "any", platform, StringComparison.Ordinal) &&
            string.Equals(existing.SourceSha256, srcHash, StringComparison.OrdinalIgnoreCase) &&
            string.Equals(existing.MetaSha256, metaHash, StringComparison.OrdinalIgnoreCase))
        {
            bool allMatch = true;
            if (existing.ExternalSourceHashes != null)
            {
                foreach (var kv in existing.ExternalSourceHashes)
                {
                    string depFull = Path.Combine(m_sourceRoot, kv.Key.Replace('/', Path.DirectorySeparatorChar));
                    string curDepHash = File.Exists(depFull) ? TryComputeSha256(depFull, ct) : null;
                    if (!string.Equals(curDepHash, kv.Value, StringComparison.OrdinalIgnoreCase))
                    {
                        allMatch = false;
                        break;
                    }
                }
            }
            if (allMatch)
            {
                foreach (var sp in existing.SubProducts)
                {
                    string prodFull = Path.Combine(m_assetRoot, sp.ProductRel.Replace('/', Path.DirectorySeparatorChar));
                    if (!File.Exists(prodFull)) { allMatch = false; break; }
                    string curProdHash = TryComputeSha256(prodFull, ct);
                    if (!string.Equals(curProdHash, sp.ProductSha256, StringComparison.OrdinalIgnoreCase))
                    {
                        allMatch = false;
                        break;
                    }
                    if (sp.DependencyGuids != null && sp.DependencyGuids.Count > 0 && manifestValid)
                    {
                        var mEntry = batchManifest.FindByProductPath(sp.ProductRel);
                        if (mEntry == null) { allMatch = false; break; }
                        var resolvedDeps = ResolveDependencyHashes(sp.DependencyGuids, batchManifest, null);
                        string recomputed = AssetArtifactManifest.ComputeExtendedImportHash(
                            multiReimporter.ImporterId, importerVersion, platform, srcHash, metaHash,
                            sp.SubAssetKey, existing.ImportSettingsHash, existing.ExternalSourceHashes, resolvedDeps);
                        if (!string.Equals(recomputed, mEntry.ImportHash, StringComparison.OrdinalIgnoreCase))
                        {
                            allMatch = false;
                            break;
                        }
                    }
                }
            }
            if (allMatch)
            {
                foreach (var sp in existing.SubProducts)
                    newlyProducedPaths.Add(sp.ProductRel);
                Interlocked.Increment(ref m_skippedCount);
                return;
            }
        }

        // 2. Collect existing sub-asset GUIDs from .meta, manifest, and rename snapshot.
        SidecarMetaData metaData = null;
        if (File.Exists(metaFull))
        {
            if (!AssetMeta.TryReadSidecarMeta(metaFull, out metaData, out string metaErr))
            {
                RecordError(srcRel, $"读取 .meta 失败：{metaErr}");
                return;
            }
        }
        var existingSubGuids = new Dictionary<string, string>(StringComparer.Ordinal);
        if (deletedSubGuidsBySourceHash != null && deletedSubGuidsBySourceHash.TryGetValue(srcHash, out var movedSubs))
        {
            foreach (var kv in movedSubs) existingSubGuids[kv.Key] = kv.Value;
        }
        foreach (var e in oldManifestEntries)
        {
            if (!string.IsNullOrEmpty(e.SubAssetKey))
                existingSubGuids[e.SubAssetKey] = e.AssetGuid;
        }
        if (metaData != null)
        {
            foreach (var kv in metaData.SubAssets)
            {
                var manifestMatch = manifestValid ? batchManifest.FindBySourceAndSubKey(srcRel, kv.Key) : null;
                if (manifestMatch != null && !string.Equals(manifestMatch.AssetGuid, kv.Value, StringComparison.OrdinalIgnoreCase))
                {
                    RecordError(srcRel,
                        $"{AssetArtifactErrorCodes.GuidMismatch}: {srcRel}[{kv.Key}] 的 .meta GUID ({kv.Value}) 与 AssetArtifacts.json ({manifestMatch.AssetGuid}) 冲突");
                    return;
                }
                existingSubGuids[kv.Key] = kv.Value;
            }
        }

        // 3. Run multi-product compiler.
        MultiProductImportResult result;
        try
        {
            var multiCtx = new MultiProductReimportContext(
                m_projectRoot, m_sourceRoot, m_assetRoot, srcRel, srcFull, metaFull, batchManifest, existingSubGuids);
            result = multiReimporter.ImportMulti(multiCtx, ct);
        }
        catch (OperationCanceledException)
        {
            throw;
        }
        catch (Exception ex)
        {
            RecordError(srcRel, ex.Message);
            return;
        }

        if (result == null || result.Products == null || result.Products.Count == 0)
        {
            RecordError(srcRel, "多产物导入器未返回任何子产物");
            return;
        }

        // 4. Assign stable sub-asset GUIDs & persist .meta subAssets map when needed.
        var assignedGuids = new Dictionary<string, string>(StringComparer.Ordinal);
        bool metaSubAssetsChanged = metaData == null;
        var mergedMetaSubs = metaData != null
            ? new Dictionary<string, string>(metaData.SubAssets, StringComparer.Ordinal)
            : new Dictionary<string, string>(StringComparer.Ordinal);

        foreach (var prod in result.Products)
        {
            if (!TryResolveSafeProductPath(prod.RelativeProductPath, out string normProdRel, out _, out string pathErr))
            {
                RecordError(srcRel, pathErr);
                return;
            }
            string guid = existingSubGuids.TryGetValue(prod.SubAssetKey, out string prevGuid)
                ? prevGuid
                : AssetMeta.NewGuid();
            assignedGuids[prod.SubAssetKey] = guid;
            if (!mergedMetaSubs.TryGetValue(prod.SubAssetKey, out string existingMetaGuid) ||
                !string.Equals(existingMetaGuid, guid, StringComparison.OrdinalIgnoreCase))
            {
                mergedMetaSubs[prod.SubAssetKey] = guid;
                metaSubAssetsChanged = true;
            }
            RecordSelfWrite(normProdRel, prod.ProductSha256);
        }

        string finalMetaHash = metaHash;
        if (metaSubAssetsChanged && File.Exists(srcFull))
        {
            string topGuid = metaData?.Guid ?? AssetMeta.NewGuid();
            AssetMeta.WriteSidecarMeta(srcFull, topGuid, mergedMetaSubs, metaData?.ImportSettingsRawJson);
            finalMetaHash = TryComputeSha256(metaFull, ct) ?? string.Empty;
        }

        // 5. Build manifest entries & cache sub-entries.
        var newCacheSubs = new List<SubProductCacheEntry>(result.Products.Count);
        var newProductPathSet = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var newProductShaByGuid = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var prod in result.Products)
            newProductShaByGuid[assignedGuids[prod.SubAssetKey]] = prod.ProductSha256;

        foreach (var prod in result.Products)
        {
            string normProdRel = prod.RelativeProductPath.Trim().Replace('\\', '/');
            string guid = assignedGuids[prod.SubAssetKey];
            var resolvedDeps = ResolveDependencyHashes(prod.DependencyGuids, batchManifest, newProductShaByGuid);
            string importHash = AssetArtifactManifest.ComputeExtendedImportHash(
                multiReimporter.ImporterId, importerVersion, platform, srcHash, finalMetaHash,
                prod.SubAssetKey, result.ImportSettingsHash, result.ExternalSourceHashes, resolvedDeps);

            var entry = new AssetArtifactEntry(
                guid, normProdRel, srcRel, multiReimporter.ImporterId, importerVersion, platform,
                srcHash, finalMetaHash, importHash, prod.ProductSha256, prod.ProductSizeBytes,
                prod.SubAssetKey, prod.ProductKind, prod.Role, prod.DependencyGuids,
                result.ExternalSourceHashes, result.ImportSettingsHash);

            var prevByGuid = batchManifest.FindByGuid(guid);
            if (prevByGuid == null || !string.Equals(prevByGuid.ProductSha256, prod.ProductSha256, StringComparison.OrdinalIgnoreCase))
            {
                if (normProdRel.EndsWith(".skel", StringComparison.OrdinalIgnoreCase))
                    updatedDependencyGuids.Add(guid);
            }

            batchManifest = batchManifest.Upsert(entry);
            if (m_manifestWritable) manifestUpserts.Add(entry);
            newlyProducedPaths.Add(normProdRel);
            newProductPathSet.Add(normProdRel);
            lock (m_readyLock) m_readyChangedAssets.Add(normProdRel);

            newCacheSubs.Add(new SubProductCacheEntry
            {
                SubAssetKey = prod.SubAssetKey,
                AssetGuid = guid,
                ProductRel = normProdRel,
                ProductSha256 = prod.ProductSha256,
                ProductKind = prod.ProductKind,
                Role = prod.Role,
                DependencyGuids = prod.DependencyGuids != null ? new List<string>(prod.DependencyGuids) : new List<string>(),
            });
        }

        // 6. Class 2 I2 cleanup: disappearing subAssetKey diff cleanup (preserves hash/non-Play/ref guards!).
        var oldProductMap = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var oe in oldManifestEntries)
            oldProductMap[oe.ProductPath] = oe.ProductSha256;
        if (existing?.SubProducts != null)
        {
            foreach (var osp in existing.SubProducts)
                oldProductMap.TryAdd(osp.ProductRel, osp.ProductSha256);
        }
        foreach (var (oldProdRel, oldSha) in oldProductMap)
        {
            if (newProductPathSet.Contains(oldProdRel)) continue;
            lock (m_readyLock)
                m_readyMirrorDeletes.Add(new PendingMirrorDelete(srcRel, oldProdRel, oldSha, IsDiffCleanup: true));
        }

        lock (m_cacheLock)
        {
            m_cache[srcRel] = new CacheEntry
            {
                ImporterId = multiReimporter.ImporterId,
                ImporterVersion = importerVersion,
                Platform = platform,
                ProductRel = newCacheSubs[0].ProductRel,
                SourceSha256 = srcHash,
                MetaSha256 = finalMetaHash,
                ProductSha256 = newCacheSubs[0].ProductSha256,
                ImportSettingsHash = result.ImportSettingsHash ?? string.Empty,
                ExternalSourceHashes = result.ExternalSourceHashes != null
                    ? new Dictionary<string, string>(result.ExternalSourceHashes, StringComparer.Ordinal)
                    : null,
                SubProducts = newCacheSubs,
            };
        }
        cacheDirty = true;
        Interlocked.Increment(ref m_reimportCount);
        m_lastError = "-";
        Interlocked.Exchange(ref m_browserDirty, 1);
        m_pendingLogs.Enqueue($"[资产热重载] 多产物自动重导入成功：{srcRel} → {result.Products.Count} 个子产物（{multiReimporter.ImporterId}）");
    }

    private static Dictionary<string, string> ResolveDependencyHashes(
        IReadOnlyList<string> dependencyGuids,
        AssetArtifactManifest manifest,
        Dictionary<string, string> batchOverrides)
    {
        if (dependencyGuids == null || dependencyGuids.Count == 0) return null;
        var map = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (string g in dependencyGuids)
        {
            if (string.IsNullOrEmpty(g)) continue;
            if (batchOverrides != null && batchOverrides.TryGetValue(g, out string ov))
                map[g] = ov;
            else
            {
                var found = manifest?.FindByGuid(g);
                map[g] = found?.ProductSha256 ?? string.Empty;
            }
        }
        return map;
    }

    private static void RunUnattendedMultiImport(
        string fullProject,
        string sourceRoot,
        string assetRoot,
        string srcRel,
        string srcFull,
        string metaFull,
        string srcHash,
        string metaHash,
        IMultiProductSourceReimporter multiImp,
        IArtifactCacheBackend backend,
        bool effectivePush,
        ref AssetArtifactManifest updatedManifest,
        ref int imported,
        ref int skipped,
        ref int pushed)
    {
        int importerVersion = multiImp.ImporterVersion;
        string platform = string.IsNullOrWhiteSpace(multiImp.TargetPlatform) ? "any" : multiImp.TargetPlatform;
        var oldEntries = updatedManifest.FindAllBySourcePath(srcRel);

        SidecarMetaData metaData = null;
        if (File.Exists(metaFull))
        {
            if (!AssetMeta.TryReadSidecarMeta(metaFull, out metaData, out string metaErr))
                throw new AssetArtifactManifestException(AssetArtifactErrorCodes.GuidMismatch, $"读取 .meta 失败（{srcRel}.meta）：{metaErr}");
        }

        var existingSubGuids = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var e in oldEntries)
            if (!string.IsNullOrEmpty(e.SubAssetKey)) existingSubGuids[e.SubAssetKey] = e.AssetGuid;
        if (metaData != null)
        {
            foreach (var kv in metaData.SubAssets)
            {
                var m = updatedManifest.FindBySourceAndSubKey(srcRel, kv.Key);
                if (m != null && !string.Equals(m.AssetGuid, kv.Value, StringComparison.OrdinalIgnoreCase))
                    throw new AssetArtifactManifestException(AssetArtifactErrorCodes.GuidMismatch,
                        $"{srcRel}[{kv.Key}] .meta GUID ({kv.Value}) 与清单 ({m.AssetGuid}) 冲突");
                existingSubGuids[kv.Key] = kv.Value;
            }
        }

        var multiCtx = new MultiProductReimportContext(
            fullProject, sourceRoot, assetRoot, srcRel, srcFull, metaFull, updatedManifest, existingSubGuids);
        var result = multiImp.ImportMulti(multiCtx, CancellationToken.None);

        var assignedGuids = new Dictionary<string, string>(StringComparer.Ordinal);
        bool metaChanged = metaData == null;
        var mergedMetaSubs = metaData != null
            ? new Dictionary<string, string>(metaData.SubAssets, StringComparer.Ordinal)
            : new Dictionary<string, string>(StringComparer.Ordinal);

        foreach (var prod in result.Products)
        {
            string guid = existingSubGuids.TryGetValue(prod.SubAssetKey, out string prevGuid) ? prevGuid : AssetMeta.NewGuid();
            assignedGuids[prod.SubAssetKey] = guid;
            if (!mergedMetaSubs.TryGetValue(prod.SubAssetKey, out string prevMeta) ||
                !string.Equals(prevMeta, guid, StringComparison.OrdinalIgnoreCase))
            {
                mergedMetaSubs[prod.SubAssetKey] = guid;
                metaChanged = true;
            }
        }

        string finalMetaHash = metaHash;
        if (metaChanged)
        {
            AssetMeta.WriteSidecarMeta(srcFull, metaData?.Guid ?? AssetMeta.NewGuid(), mergedMetaSubs, metaData?.ImportSettingsRawJson);
            finalMetaHash = AssetArtifactManifest.ComputeFileSha256(metaFull);
        }

        var newProductPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var newShaByGuid = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var prod in result.Products)
            newShaByGuid[assignedGuids[prod.SubAssetKey]] = prod.ProductSha256;

        foreach (var prod in result.Products)
        {
            string normProdRel = prod.RelativeProductPath.Trim().Replace('\\', '/');
            string guid = assignedGuids[prod.SubAssetKey];
            var resolvedDeps = ResolveDependencyHashes(prod.DependencyGuids, updatedManifest, newShaByGuid);
            string importHash = AssetArtifactManifest.ComputeExtendedImportHash(
                multiImp.ImporterId, importerVersion, platform, srcHash, finalMetaHash,
                prod.SubAssetKey, result.ImportSettingsHash, result.ExternalSourceHashes, resolvedDeps);

            var entry = new AssetArtifactEntry(
                guid, normProdRel, srcRel, multiImp.ImporterId, importerVersion, platform,
                srcHash, finalMetaHash, importHash, prod.ProductSha256, prod.ProductSizeBytes,
                prod.SubAssetKey, prod.ProductKind, prod.Role, prod.DependencyGuids,
                result.ExternalSourceHashes, result.ImportSettingsHash);
            updatedManifest = updatedManifest.Upsert(entry);
            newProductPaths.Add(normProdRel);
            imported++;

            if (multiImp.IsDeterministicForSharedCache && backend != null && !backend.IsReadOnly)
            {
                string prodFull = AssetDatabase.AuthoringPath(assetRoot, normProdRel);
                var key = new ArtifactCacheKey(platform, guid, importHash);
                if (key.IsValid() && backend.TryPutFromFile(key, prodFull, prod.ProductSha256, CancellationToken.None, out _))
                    pushed++;
            }
        }

        // Clean up disappearing subAssetKey products (I2 hash check preserved).
        foreach (var oldEntry in oldEntries)
        {
            if (newProductPaths.Contains(oldEntry.ProductPath)) continue;
            string oldFull = AssetDatabase.AuthoringPath(assetRoot, oldEntry.ProductPath);
            if (File.Exists(oldFull))
            {
                string diskSha = AssetArtifactManifest.ComputeFileSha256(oldFull);
                if (string.Equals(diskSha, oldEntry.ProductSha256, StringComparison.OrdinalIgnoreCase))
                    File.Delete(oldFull);
            }
            updatedManifest = updatedManifest.RemoveByProductPath(oldEntry.ProductPath);
        }
    }

    private void TryRemoveEmptyImportedParentDir(string deletedFileFullPath)
    {
        try
        {
            string dir = Path.GetDirectoryName(deletedFileFullPath);
            if (string.IsNullOrEmpty(dir) || !Directory.Exists(dir)) return;
            string parentName = Path.GetFileName(Path.GetDirectoryName(dir) ?? string.Empty);
            if (!string.Equals(parentName, ".imported", StringComparison.OrdinalIgnoreCase)) return;
            if (!Directory.EnumerateFileSystemEntries(dir).Any())
                Directory.Delete(dir, recursive: false);
        }
        catch (Exception) { }
    }

    private AssetArtifactManifest LoadManifestSnapshotSafe(out bool valid)
    {
        valid = true;
        if (string.IsNullOrEmpty(m_projectRoot) || !AssetArtifactManifest.Exists(m_projectRoot))
            return AssetArtifactManifest.Empty;
        lock (m_manifestLock)
        {
            if (AssetArtifactManifest.TryLoad(m_projectRoot, out var manifest, out string code, out string msg))
                return manifest;
            valid = false;
            RecordError(AssetArtifactManifest.FileName, $"{code}: {msg}");
            return AssetArtifactManifest.Empty;
        }
    }

    private void UpsertManifestEntriesSafe(List<AssetArtifactEntry> upserts)
    {
        lock (m_manifestLock)
        {
            AssetArtifactManifest manifest = AssetArtifactManifest.Empty;
            if (AssetArtifactManifest.Exists(m_projectRoot))
            {
                if (!AssetArtifactManifest.TryLoad(m_projectRoot, out manifest, out string code, out string msg))
                {
                    RecordError(AssetArtifactManifest.FileName, $"拒绝覆盖损坏清单（{code}）：{msg}");
                    return;
                }
            }
            foreach (var entry in upserts)
            {
                // File/directory rename within the same debounce window reuses the moved source's assetGuid;
                // replace the superseded old manifest entry only when its old source file no longer exists on disk
                // (genuine duplicate GUIDs across two live sources still trigger E_DUPLICATE_GUID on Save).
                var prevByGuid = manifest.FindByGuid(entry.AssetGuid);
                if (prevByGuid != null &&
                    !string.Equals(prevByGuid.ProductPath, entry.ProductPath, StringComparison.OrdinalIgnoreCase) &&
                    !AssetArtifactManifest.SourceExists(m_projectRoot, prevByGuid))
                {
                    manifest = manifest.RemoveByProductPath(prevByGuid.ProductPath);
                }
                manifest = manifest.Upsert(entry);
            }
            try
            {
                manifest.Save(m_projectRoot);
            }
            catch (Exception ex)
            {
                RecordError(AssetArtifactManifest.FileName, "写入 AssetArtifacts.json 失败：" + ex.Message);
            }
        }
    }

    private static string ResolveAuthoritativeGuid(
        string srcRel,
        string metaFull,
        string srcHash,
        AssetArtifactEntry manifestEntry,
        Dictionary<string, string> deletedGuidBySourceHash,
        out string error)
    {
        error = null;
        bool hasMeta = File.Exists(metaFull);
        string metaGuid = null;
        if (hasMeta)
        {
            if (!AssetMeta.TryReadSidecarGuid(metaFull, out metaGuid, out string metaErr))
            {
                error = $"读取 .meta 失败（{srcRel}.meta）：{metaErr}";
                return null;
            }
        }

        if (metaGuid != null && manifestEntry != null)
        {
            if (!string.Equals(metaGuid, manifestEntry.AssetGuid, StringComparison.OrdinalIgnoreCase))
            {
                error = $"{AssetArtifactErrorCodes.GuidMismatch}: {srcRel} 的 .meta GUID ({metaGuid}) 与 AssetArtifacts.json ({manifestEntry.AssetGuid}) 冲突，已拒绝静默覆写（请运行 cascaded_project.py sync-artifacts --reconcile-guids）";
                return null;
            }
            return metaGuid;
        }
        if (metaGuid != null) return metaGuid;
        if (manifestEntry != null && AssetMeta.TryNormalizeGuid(manifestEntry.AssetGuid, out string mGuid))
            return mGuid;
        if (deletedGuidBySourceHash != null && !string.IsNullOrEmpty(srcHash) &&
            deletedGuidBySourceHash.TryGetValue(srcHash, out string movedGuid))
            return movedGuid;
        return AssetMeta.NewGuid();
    }

    /// <summary>
    /// 无人值守真实 C# 导入器管线（ASSET-06 D6：`CascadedEditor.exe --project &lt;dir&gt; --import-artifacts [--push-cache]`）：
    /// 加载内置导入器 + 工程游戏程序集及可选包中的 `ISourceAssetReimporter` 实现，全量导入 `CAResources/` 到
    /// `CAAssets/`、原子写入 `&lt;project&gt;/AssetArtifacts.json`，并按需推送到配置的 DDC。
    /// </summary>
    internal static UnattendedImportSummary RunUnattendedImport(string projectRoot, bool pushCache)
    {
        if (string.IsNullOrWhiteSpace(projectRoot) || !Directory.Exists(projectRoot))
            throw new DirectoryNotFoundException($"工程目录不存在：{projectRoot}");

        string fullProject = Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot));
        string sourceRoot = Path.Combine(fullProject, AssetArtifactManifest.ContentRootName);
        string assetRoot = Path.Combine(fullProject, AssetArtifactManifest.AssetRootName);
        if (!Directory.Exists(sourceRoot))
            throw new DirectoryNotFoundException($"--import-artifacts 需要 CAResources/ 目录：{sourceRoot}");
        Directory.CreateDirectory(assetRoot);

        // 严格校验缓存配置（含明文密钥 E_INSECURE_CACHE_CONFIG）。
        var cacheCfg = ArtifactCacheConfig.Load(fullProject);
        bool effectivePush = pushCache || cacheCfg.Push;
        if (effectivePush) cacheCfg = cacheCfg.WithPush(true);

        var tempContexts = new List<AssemblyLoadContext>();
        var tempRegisteredIds = new List<string>();
        try
        {
            DiscoverExtraReimporters(fullProject, tempContexts, tempRegisteredIds);

            using var backend = BuildRuntimeCacheBackend(cacheCfg, effectivePush);
            AssetArtifactManifest manifest = AssetArtifactManifest.Exists(fullProject)
                ? AssetArtifactManifest.Load(fullProject)
                : AssetArtifactManifest.Empty;

            int imported = 0;
            int cacheHits = 0;
            int skipped = 0;
            int pushed = 0;
            var updatedManifest = manifest;

            var allFiles = EnumerateSafeFiles(sourceRoot)
                .Select(f => (Full: f, Rel: TryNormalizeRelative(sourceRoot, f, out string r) ? r : null))
                .Where(x => x.Rel != null && !AssetMeta.IsMetaPath(x.Rel) && !IgnoredSourceExts.Contains(Path.GetExtension(x.Rel)))
                .OrderBy(x => x.Rel, AssetArtifactManifest.Utf8OrdinalComparer)
                .ToList();

            // Class 1 whole-source orphan & rename cleanup (ANIM-01 / ASSET-06):
            // Prune manifest entries whose SourcePath no longer exists in CAResources/ BEFORE importing renamed/new sources
            // (preserving the product SHA-256 hash guard so hand-edited files are never deleted).
            var existingSourceSet = new HashSet<string>(allFiles.Select(x => x.Rel), StringComparer.OrdinalIgnoreCase);
            var staleEntries = updatedManifest.Entries
                .Where(e => !string.IsNullOrEmpty(e.SourcePath) && !existingSourceSet.Contains(e.SourcePath))
                .ToList();
            foreach (var stale in staleEntries)
            {
                try
                {
                    string staleProdFull = AssetDatabase.AuthoringPath(assetRoot, stale.ProductPath);
                    if (File.Exists(staleProdFull))
                    {
                        string diskHash = AssetArtifactManifest.ComputeFileSha256(staleProdFull);
                        if (string.Equals(diskHash, stale.ProductSha256, StringComparison.OrdinalIgnoreCase))
                        {
                            File.Delete(staleProdFull);
                            string dir = Path.GetDirectoryName(staleProdFull);
                            while (!string.IsNullOrEmpty(dir) &&
                                   !string.Equals(Path.GetFullPath(dir), Path.GetFullPath(assetRoot), StringComparison.OrdinalIgnoreCase) &&
                                   dir.Contains(".imported", StringComparison.OrdinalIgnoreCase) &&
                                   Directory.Exists(dir) && !Directory.EnumerateFileSystemEntries(dir).Any())
                            {
                                Directory.Delete(dir);
                                dir = Path.GetDirectoryName(dir);
                            }
                        }
                    }
                }
                catch (Exception) { }
                updatedManifest = updatedManifest.RemoveByProductPath(stale.ProductPath);
            }

            foreach (var (srcFull, srcRel) in allFiles)
            {
                string ext = Path.GetExtension(srcRel);
                var reimporter = AssetTypeCapabilities.FindReimporterForExtension(ext);
                if (reimporter == null) continue;

                string srcHash = AssetArtifactManifest.ComputeFileSha256(srcFull);
                string metaFull = AssetMeta.MetaPathFor(srcFull);
                string metaHash = File.Exists(metaFull) ? AssetArtifactManifest.ComputeFileSha256(metaFull) : string.Empty;

                if (reimporter is IMultiProductSourceReimporter multiImp)
                {
                    RunUnattendedMultiImport(
                        fullProject, sourceRoot, assetRoot, srcRel, srcFull, metaFull, srcHash, metaHash,
                        multiImp, backend, effectivePush, ref updatedManifest, ref imported, ref skipped, ref pushed);
                    continue;
                }

                string rawProdRel = reimporter.GetProductRelativePath(srcRel);
                string prodRel = rawProdRel.Trim().Replace('\\', '/');
                string prodFull = AssetDatabase.AuthoringPath(assetRoot, prodRel);

                int importerVersion = reimporter.ImporterVersion;
                string platform = string.IsNullOrWhiteSpace(reimporter.TargetPlatform) ? "any" : reimporter.TargetPlatform;
                string importHash = AssetArtifactManifest.ComputeImportHash(
                    reimporter.ImporterId, importerVersion, platform, srcHash, metaHash);

                var existingEntry = updatedManifest.FindByProductPath(prodRel);
                string assetGuid = ResolveAuthoritativeGuid(srcRel, metaFull, srcHash, existingEntry, null, out string guidErr);
                if (guidErr != null)
                    throw new AssetArtifactManifestException(AssetArtifactErrorCodes.GuidMismatch, guidErr);

                // Skip if product on disk already matches manifest importHash & productSha256.
                if (existingEntry != null &&
                    string.Equals(existingEntry.ImportHash, importHash, StringComparison.OrdinalIgnoreCase) &&
                    string.Equals(existingEntry.AssetGuid, assetGuid, StringComparison.OrdinalIgnoreCase) &&
                    File.Exists(prodFull))
                {
                    string diskHash = AssetArtifactManifest.ComputeFileSha256(prodFull);
                    if (string.Equals(diskHash, existingEntry.ProductSha256, StringComparison.OrdinalIgnoreCase))
                    {
                        skipped++;
                        if (effectivePush && reimporter.IsDeterministicForSharedCache && backend != null && !backend.IsReadOnly)
                        {
                            var pushKey = new ArtifactCacheKey(platform, assetGuid, importHash);
                            if (pushKey.IsValid() && backend.TryPutFromFile(pushKey, prodFull, diskHash, CancellationToken.None, out _))
                                pushed++;
                        }
                        continue;
                    }
                }

                // Read-through DDC if manifest has trusted entry for this importHash.
                bool hit = false;
                if (reimporter.IsDeterministicForSharedCache && backend != null &&
                    existingEntry != null &&
                    string.Equals(existingEntry.ImportHash, importHash, StringComparison.OrdinalIgnoreCase) &&
                    string.Equals(existingEntry.AssetGuid, assetGuid, StringComparison.OrdinalIgnoreCase) &&
                    AssetArtifactPaths.IsValidSha256Hex(existingEntry.ProductSha256) &&
                    existingEntry.ProductSizeBytes >= 0)
                {
                    var key = new ArtifactCacheKey(platform, assetGuid, importHash);
                    if (key.IsValid())
                    {
                        var fetch = backend.TryFetchToFile(key, prodFull, existingEntry.ProductSha256, existingEntry.ProductSizeBytes, CancellationToken.None);
                        if (fetch.IsHit)
                        {
                            hit = true;
                            cacheHits++;
                        }
                    }
                }

                if (!hit)
                {
                    var ctx = new AssetReimportContext(sourceRoot, assetRoot, srcRel, prodRel, srcFull, prodFull, metaFull);
                    reimporter.Import(ctx, CancellationToken.None);
                    imported++;
                }

                string prodHash = AssetArtifactManifest.ComputeFileSha256(prodFull);
                long prodSize = new FileInfo(prodFull).Length;
                var entry = new AssetArtifactEntry(
                    assetGuid, prodRel, srcRel, reimporter.ImporterId, importerVersion, platform,
                    srcHash, metaHash, importHash, prodHash, prodSize);
                updatedManifest = updatedManifest.Upsert(entry);

                if (reimporter.IsDeterministicForSharedCache && backend != null && !backend.IsReadOnly)
                {
                    var key = new ArtifactCacheKey(platform, assetGuid, importHash);
                    if (key.IsValid())
                    {
                        if (!backend.TryPutFromFile(key, prodFull, prodHash, CancellationToken.None, out string putDiag))
                        {
                            if (effectivePush)
                                throw new IOException($"推送产物缓存失败（{prodRel}）：{putDiag}");
                        }
                        else
                        {
                            pushed++;
                        }
                    }
                }
            }

            updatedManifest.Save(fullProject);
            return new UnattendedImportSummary(imported, cacheHits, skipped, pushed, updatedManifest.Entries.Count);
        }
        finally
        {
            foreach (string id in tempRegisteredIds)
                AssetTypeCapabilities.UnregisterReimporter(id);
            foreach (var alc in tempContexts)
            {
                try { alc.Unload(); } catch (Exception) { }
            }
        }
    }

    private sealed class PackageProbeLoadContext : AssemblyLoadContext
    {
        private readonly AssemblyDependencyResolver m_resolver;
        internal PackageProbeLoadContext(string mainAssemblyPath) : base(isCollectible: true)
        {
            m_resolver = new AssemblyDependencyResolver(mainAssemblyPath);
        }
        protected override Assembly Load(AssemblyName assemblyName)
        {
            if (string.Equals(assemblyName.Name, typeof(ISourceAssetReimporter).Assembly.GetName().Name, StringComparison.OrdinalIgnoreCase))
                return typeof(ISourceAssetReimporter).Assembly;
            string path = m_resolver.ResolveAssemblyToPath(assemblyName);
            return path != null ? LoadFromAssemblyPath(path) : null;
        }
    }

    private static void DiscoverExtraReimporters(
        string projectRoot,
        List<AssemblyLoadContext> tempContexts,
        List<string> tempRegisteredIds)
    {
        var candidateDlls = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        // 1. Sibling Cascaded.*.dll next to loaded GameScripts.dll (if any).
        string loadedGameDll = GameAssembly.LoadedAssemblyPath;
        if (!string.IsNullOrWhiteSpace(loadedGameDll) && File.Exists(loadedGameDll))
        {
            string gameDir = Path.GetDirectoryName(loadedGameDll);
            if (!string.IsNullOrEmpty(gameDir) && Directory.Exists(gameDir))
            {
                foreach (string dll in Directory.EnumerateFiles(gameDir, "Cascaded.*.dll", SearchOption.TopDirectoryOnly))
                    candidateDlls.Add(Path.GetFullPath(dll));
            }
        }

        // 2. Optional packages declared in EditorProject.json resolved via Engine SDK (generic, zero package-specific coupling).
        string projJson = Path.Combine(projectRoot, "EditorProject.json");
        string sdkRoot = GameScriptCompiler.ResolveEngineSdkRoot();
        if (File.Exists(projJson) && !string.IsNullOrEmpty(sdkRoot))
        {
            try
            {
                using var doc = JsonDocument.Parse(File.ReadAllBytes(projJson));
                if (doc.RootElement.ValueKind == JsonValueKind.Object &&
                    doc.RootElement.TryGetProperty("packages", out var pkgs) &&
                    pkgs.ValueKind == JsonValueKind.Array)
                {
                    foreach (var pkg in pkgs.EnumerateArray())
                    {
                        if (pkg.ValueKind != JsonValueKind.String) continue;
                        string name = pkg.GetString()?.Trim();
                        if (string.IsNullOrEmpty(name)) continue;
                        string pkgDll = Path.Combine(sdkRoot, "sdk", "packages", name, $"Cascaded.{name}.dll");
                        if (File.Exists(pkgDll))
                            candidateDlls.Add(Path.GetFullPath(pkgDll));
                    }
                }
            }
            catch (Exception) { }
        }

        foreach (string dll in candidateDlls)
        {
            try
            {
                var alc = new PackageProbeLoadContext(dll);
                tempContexts.Add(alc);
                Assembly asm = alc.LoadFromAssemblyPath(dll);
                Type[] types;
                try { types = asm.GetExportedTypes(); }
                catch (ReflectionTypeLoadException rtle) { types = rtle.Types.Where(t => t != null).ToArray(); }
                foreach (Type t in types)
                {
                    if (t == null || t.IsAbstract || t.IsInterface || !typeof(ISourceAssetReimporter).IsAssignableFrom(t))
                        continue;
                    if (t.GetConstructor(Type.EmptyTypes) == null) continue;
                    if (Activator.CreateInstance(t) is ISourceAssetReimporter instance &&
                        !string.IsNullOrWhiteSpace(instance.ImporterId) &&
                        AssetTypeCapabilities.FindReimporterById(instance.ImporterId) == null)
                    {
                        AssetTypeCapabilities.RegisterReimporter(instance);
                        tempRegisteredIds.Add(instance.ImporterId);
                    }
                }
            }
            catch (Exception)
            {
                // Non-managed or incompatible DLL skipped gracefully.
            }
        }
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
            if (AssetArtifactPaths.HasReparsePointBelow(m_assetRoot, normalized))
            {
                error = $"导入器产物路径含符号链接/重解析点，拒绝写入：{rawProductRel}";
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
                    SchemaVersion = 2,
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
        lock (m_watcherLock)
        {
            try { m_sourceWatcher?.Dispose(); } catch (Exception) { }
            try { m_assetWatcher?.Dispose(); } catch (Exception) { }
            try { m_projectRootWatcher?.Dispose(); } catch (Exception) { }
            m_sourceWatcher = null;
            m_assetWatcher = null;
            m_projectRootWatcher = null;
        }
        lock (m_generationLock)
        {
            try { m_generationCts?.Cancel(); } catch (ObjectDisposedException) { }
        }
        try { m_cts.Cancel(); } catch (ObjectDisposedException) { }
        try { m_workerTask?.Wait(3000); } catch (Exception) { }
        m_workerTask = null;
        lock (m_generationLock)
        {
            try { m_generationCts?.Dispose(); } catch (Exception) { }
            m_generationCts = null;
        }
        if (m_ownsCacheBackend)
        {
            try { m_cacheBackend?.Dispose(); } catch (Exception) { }
        }
        m_cts.Dispose();
    }
}
