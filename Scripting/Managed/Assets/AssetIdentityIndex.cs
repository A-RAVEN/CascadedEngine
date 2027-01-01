using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace Scripting.Managed.Assets;

public sealed record AssetDuplicateGuid(string Guid, IReadOnlyList<string> Paths);

public sealed record AssetMalformedMeta(string MetaPath, string Reason);

public enum AssetReferenceResolutionKind
{
    Empty,
    ResolvedByGuid,
    ResolvedByPathFallback,
    Conflict,
    Missing,
}

public sealed record AssetReferenceResolution(
    AssetReferenceResolutionKind Kind,
    string ResolvedPath,
    string Guid,
    string OriginalPath,
    string Diagnostic,
    IReadOnlyList<string> ConflictingPaths = null);

/// <summary>
/// 内存级、不入库的双向资源身份索引（guid ↔ 相对路径）。
/// 严格只读扫描 CAResources，绝不擅自写盘生成 .meta；支持冲突检测与孤儿 .meta 诊断。
/// </summary>
public sealed class AssetIdentityIndex
{
    public string ContentRoot { get; }
    public string ProjectRoot { get; }
    public string SourceRoot { get; }
    public string AssetRoot { get; }
    public IReadOnlyDictionary<string, string> GuidToPath { get; }
    public IReadOnlyDictionary<string, string> PathToGuid { get; }
    public IReadOnlyDictionary<string, string> GuidToSourcePath { get; }
    public IReadOnlyDictionary<string, string> GuidToProductPath { get; }
    public IReadOnlyList<AssetDuplicateGuid> DuplicateGuids { get; }
    public IReadOnlyList<string> OrphanMetas { get; }
    public IReadOnlyList<AssetMalformedMeta> MalformedMetas { get; }

    private readonly Dictionary<string, IReadOnlyList<string>> m_conflicts;

    private AssetIdentityIndex(
        string contentRoot,
        string projectRoot,
        string sourceRoot,
        string assetRoot,
        Dictionary<string, string> guidToPath,
        Dictionary<string, string> pathToGuid,
        Dictionary<string, string> guidToSourcePath,
        Dictionary<string, string> guidToProductPath,
        List<AssetDuplicateGuid> duplicates,
        List<string> orphanMetas,
        List<AssetMalformedMeta> malformedMetas)
    {
        ContentRoot = contentRoot;
        ProjectRoot = projectRoot;
        SourceRoot = sourceRoot;
        AssetRoot = assetRoot;
        GuidToPath = guidToPath;
        PathToGuid = pathToGuid;
        GuidToSourcePath = guidToSourcePath;
        GuidToProductPath = guidToProductPath;
        DuplicateGuids = duplicates;
        OrphanMetas = orphanMetas;
        MalformedMetas = malformedMetas;
        m_conflicts = duplicates.ToDictionary(d => d.Guid, d => d.Paths, StringComparer.OrdinalIgnoreCase);
    }

    internal static AssetTargetRoot? InferRootHint(string fullRoot, AssetTargetRoot? explicitHint)
    {
        if (explicitHint.HasValue) return explicitHint;
        string leaf = Path.GetFileName(fullRoot);
        if (string.Equals(leaf, "CAAssets", StringComparison.OrdinalIgnoreCase)) return AssetTargetRoot.RuntimeAssets;
        if (string.Equals(leaf, "CAResources", StringComparison.OrdinalIgnoreCase)) return AssetTargetRoot.SourceFiles;
        return null;
    }

    public static AssetIdentityIndex Build(string contentRoot, AssetTargetRoot? rootHint = null)
    {
        if (string.IsNullOrWhiteSpace(contentRoot) || !Directory.Exists(contentRoot))
            throw new DirectoryNotFoundException($"内容根不存在：{contentRoot}");
        string fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot));
        if ((File.GetAttributes(fullRoot) & FileAttributes.ReparsePoint) != 0)
            throw new IOException($"不支持链接内容根：{fullRoot}");
        AssetTargetRoot? effectiveHint = InferRootHint(fullRoot, rootHint);

        var orphanMetas = new List<string>();
        var malformedMetas = new List<AssetMalformedMeta>();

        ScanRootClaims(fullRoot, effectiveHint, out var pathClaims, out var regularFiles, orphanMetas, malformedMetas);

        var guidToSourcePath = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var guidToProductPath = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        string projectRoot = null;
        string sourceRoot = effectiveHint == AssetTargetRoot.SourceFiles ? fullRoot : null;
        string assetRoot = effectiveHint == AssetTargetRoot.RuntimeAssets ? fullRoot : null;

        // 兼容桥接：当 contentRoot 为 CAAssets/ 或 CAResources/ 且工程根含 AssetArtifacts.json 时自动加载清单。
        if (effectiveHint is AssetTargetRoot.RuntimeAssets or AssetTargetRoot.SourceFiles)
        {
            string parent = Path.GetDirectoryName(fullRoot);
            if (!string.IsNullOrWhiteSpace(parent) && AssetArtifactManifest.Exists(parent))
            {
                projectRoot = parent;
                string siblingSource = Path.Combine(parent, AssetArtifactManifest.ContentRootName);
                string siblingAssets = Path.Combine(parent, AssetArtifactManifest.AssetRootName);
                if (sourceRoot == null && Directory.Exists(siblingSource)) sourceRoot = siblingSource;
                if (assetRoot == null && Directory.Exists(siblingAssets)) assetRoot = siblingAssets;

                OverlayManifestIntoSingleRoot(
                    parent,
                    effectiveHint.Value,
                    pathClaims,
                    guidToSourcePath,
                    guidToProductPath,
                    malformedMetas,
                    out var manifestConflictGuids);

                return FinalizeIndex(
                    fullRoot,
                    projectRoot,
                    sourceRoot,
                    assetRoot,
                    effectiveHint == AssetTargetRoot.RuntimeAssets ? pathClaims : null,
                    effectiveHint == AssetTargetRoot.SourceFiles ? pathClaims : null,
                    effectiveHint == null ? pathClaims : null,
                    guidToSourcePath,
                    guidToProductPath,
                    manifestConflictGuids,
                    orphanMetas,
                    malformedMetas);
            }
        }

        foreach (var (rel, guid) in pathClaims)
        {
            if (effectiveHint == AssetTargetRoot.RuntimeAssets) guidToProductPath.TryAdd(guid, rel);
            else if (effectiveHint == AssetTargetRoot.SourceFiles) guidToSourcePath.TryAdd(guid, rel);
        }

        return FinalizeIndex(
            fullRoot,
            projectRoot,
            sourceRoot,
            assetRoot,
            effectiveHint == AssetTargetRoot.RuntimeAssets ? pathClaims : null,
            effectiveHint == AssetTargetRoot.SourceFiles ? pathClaims : null,
            effectiveHint == null ? pathClaims : null,
            guidToSourcePath,
            guidToProductPath,
            manifestConflictGuids: null,
            orphanMetas,
            malformedMetas);
    }

    /// <summary>
    /// 构建工程级双向资源身份索引（ASSET-06 D2）：合并 <c>CAResources/</c>（若存在）、<c>CAAssets/</c>（若存在）
    /// 与 <c>&lt;project&gt;/AssetArtifacts.json</c>；支持无源稀疏工程的 GUID → 产物解析、与 <c>.meta</c> 的 1:1 逻辑合并、
    /// 及默认拒绝 GUID 冲突（<c>E_ARTIFACT_GUID_MISMATCH</c>，绝不静默覆写）。
    /// </summary>
    public static AssetIdentityIndex BuildForProject(string projectRoot)
    {
        if (string.IsNullOrWhiteSpace(projectRoot) || !Directory.Exists(projectRoot))
            throw new DirectoryNotFoundException($"工程根不存在：{projectRoot}");
        string fullProject = Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot));
        if ((File.GetAttributes(fullProject) & FileAttributes.ReparsePoint) != 0)
            throw new IOException($"不支持链接工程根：{fullProject}");

        string sourceRoot = Path.Combine(fullProject, AssetArtifactManifest.ContentRootName);
        string assetRoot = Path.Combine(fullProject, AssetArtifactManifest.AssetRootName);
        bool hasSource = Directory.Exists(sourceRoot);
        bool hasAssets = Directory.Exists(assetRoot);

        var orphanMetas = new List<string>();
        var malformedMetas = new List<AssetMalformedMeta>();
        var sourceClaims = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var assetClaims = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var guidToSourcePath = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var guidToProductPath = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var conflictBuckets = new Dictionary<string, List<string>>(StringComparer.OrdinalIgnoreCase);

        if (hasSource)
        {
            ScanRootClaims(sourceRoot, AssetTargetRoot.SourceFiles, out sourceClaims, out _, orphanMetas, malformedMetas);
        }
        if (hasAssets)
        {
            ScanRootClaims(assetRoot, AssetTargetRoot.RuntimeAssets, out assetClaims, out _, orphanMetas, malformedMetas);
        }

        if (AssetArtifactManifest.Exists(fullProject))
        {
            if (AssetArtifactManifest.TryLoad(fullProject, out var manifest, out string errCode, out string errMsg))
            {
                var subMetaCache = new Dictionary<string, SidecarMetaData>(StringComparer.OrdinalIgnoreCase);
                foreach (var entry in manifest.Entries)
                {
                    if (!string.IsNullOrEmpty(entry.SubAssetKey))
                    {
                        // 1:N 多产物条目：按源 .meta 中的 subAssets[subAssetKey] 核验 GUID，不与源顶层 GUID 冲突。
                        if (hasSource)
                        {
                            if (!subMetaCache.TryGetValue(entry.SourcePath, out var metaData))
                            {
                                string metaFull = Path.Combine(sourceRoot, entry.SourcePath.Replace('/', Path.DirectorySeparatorChar)) + AssetMeta.MetaExtension;
                                metaData = File.Exists(metaFull) && AssetMeta.TryReadSidecarMeta(metaFull, out var parsed, out _) ? parsed : null;
                                subMetaCache[entry.SourcePath] = metaData;
                            }
                            if (metaData != null && metaData.SubAssets.TryGetValue(entry.SubAssetKey, out string expectedSubGuid) &&
                                !string.Equals(expectedSubGuid, entry.AssetGuid, StringComparison.OrdinalIgnoreCase))
                            {
                                string diag = $"{AssetArtifactErrorCodes.GuidMismatch}: {entry.SourcePath}[{entry.SubAssetKey}] (.meta={expectedSubGuid}, manifest={entry.AssetGuid})";
                                malformedMetas.Add(new AssetMalformedMeta(AssetArtifactManifest.FileName, diag));
                                AddConflictPath(conflictBuckets, expectedSubGuid, $"CAResources/{entry.SourcePath}");
                                AddConflictPath(conflictBuckets, expectedSubGuid, $"CAAssets/{entry.ProductPath}");
                                AddConflictPath(conflictBuckets, entry.AssetGuid, $"CAResources/{entry.SourcePath}");
                                AddConflictPath(conflictBuckets, entry.AssetGuid, $"CAAssets/{entry.ProductPath}");
                                continue;
                            }
                        }
                        guidToProductPath[entry.AssetGuid] = entry.ProductPath;
                        continue;
                    }

                    // 检查与 CAResources/<sourcePath>.meta 的 GUID 一致性（1:1 逻辑合并 vs 冲突拒绝）。
                    if (sourceClaims.TryGetValue(entry.SourcePath, out string metaGuid))
                    {
                        if (!string.Equals(metaGuid, entry.AssetGuid, StringComparison.OrdinalIgnoreCase))
                        {
                            string diag = $"{AssetArtifactErrorCodes.GuidMismatch}: {entry.SourcePath} (.meta={metaGuid}, manifest={entry.AssetGuid})";
                            malformedMetas.Add(new AssetMalformedMeta(AssetArtifactManifest.FileName, diag));
                            AddConflictPath(conflictBuckets, metaGuid, $"CAResources/{entry.SourcePath}");
                            AddConflictPath(conflictBuckets, metaGuid, $"CAAssets/{entry.ProductPath}");
                            AddConflictPath(conflictBuckets, entry.AssetGuid, $"CAResources/{entry.SourcePath}");
                            AddConflictPath(conflictBuckets, entry.AssetGuid, $"CAAssets/{entry.ProductPath}");
                            continue;
                        }
                        // 同 GUID 1:1 合法逻辑合并：保留双根归属映射，不判 E_DUPLICATE_GUID。
                        guidToSourcePath[entry.AssetGuid] = entry.SourcePath;
                        guidToProductPath[entry.AssetGuid] = entry.ProductPath;
                    }
                    else
                    {
                        guidToProductPath[entry.AssetGuid] = entry.ProductPath;
                        if (hasSource && File.Exists(Path.Combine(sourceRoot, entry.SourcePath.Replace('/', Path.DirectorySeparatorChar))))
                            guidToSourcePath[entry.AssetGuid] = entry.SourcePath;
                    }
                }
            }
            else
            {
                malformedMetas.Add(new AssetMalformedMeta(AssetArtifactManifest.FileName, $"{errCode}: {errMsg}"));
                RecordManifestConflictGuidsFromRaw(fullProject, sourceClaims, conflictBuckets);
            }
        }

        string primaryContentRoot = hasAssets ? assetRoot : (hasSource ? sourceRoot : fullProject);
        return FinalizeIndex(
            primaryContentRoot,
            fullProject,
            hasSource ? sourceRoot : null,
            hasAssets ? assetRoot : null,
            assetClaims,
            sourceClaims,
            null,
            guidToSourcePath,
            guidToProductPath,
            conflictBuckets,
            orphanMetas,
            malformedMetas);
    }

    private static void ScanRootClaims(
        string fullRoot,
        AssetTargetRoot? effectiveHint,
        out Dictionary<string, string> pathClaims,
        out Dictionary<string, string> regularFiles,
        List<string> orphanMetas,
        List<AssetMalformedMeta> malformedMetas)
    {
        regularFiles = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var metaFiles = new List<(string RelMeta, string FullMeta)>();
        var pending = new Stack<string>();
        pending.Push(fullRoot);

        while (pending.Count > 0)
        {
            string dir = pending.Pop();
            IEnumerable<string> subDirs;
            try { subDirs = Directory.EnumerateDirectories(dir); }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException) { continue; }
            foreach (string sub in subDirs)
            {
                try
                {
                    if ((File.GetAttributes(sub) & FileAttributes.ReparsePoint) != 0) continue;
                }
                catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException) { continue; }
                string relDir = Path.GetRelativePath(fullRoot, sub).Replace('\\', '/');
                if (AssetMeta.IsRestrictedSegmentPath(relDir)) continue;
                pending.Push(sub);
            }

            IEnumerable<string> files;
            try { files = Directory.EnumerateFiles(dir); }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException) { continue; }
            foreach (string file in files)
            {
                try
                {
                    if ((File.GetAttributes(file) & FileAttributes.ReparsePoint) != 0) continue;
                }
                catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException) { continue; }
                string rel = Path.GetRelativePath(fullRoot, file).Replace('\\', '/');
                if (AssetMeta.IsRestrictedSegmentPath(rel)) continue;
                if (AssetMeta.IsMetaPath(rel))
                    metaFiles.Add((rel, file));
                else
                    regularFiles[rel] = file;
            }
        }

        pathClaims = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var canonicalRel = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (string rel in regularFiles.Keys) canonicalRel[rel] = rel;

        foreach (var (relMeta, fullMeta) in metaFiles.OrderBy(m => m.RelMeta, StringComparer.Ordinal))
        {
            string targetRel = relMeta[..^AssetMeta.MetaExtension.Length];
            if (!canonicalRel.TryGetValue(targetRel, out string exactTarget))
            {
                orphanMetas.Add(relMeta);
                continue;
            }
            string targetFull = regularFiles[exactTarget];
            var targetMode = AssetTypeCapabilities.ResolveIdentityStorage(exactTarget, targetFull, effectiveHint);
            if (targetMode != AssetIdentityStorageMode.SidecarMeta)
            {
                malformedMetas.Add(new AssetMalformedMeta(
                    relMeta,
                    $"该资源类型不允许旁路 .meta（{exactTarget} 策略={targetMode}）"));
                continue;
            }
            if (!AssetMeta.TryReadSidecarGuid(fullMeta, out string guid, out string err))
            {
                malformedMetas.Add(new AssetMalformedMeta(relMeta, err ?? "非法 .meta"));
                continue;
            }
            pathClaims[exactTarget] = guid;
        }

        foreach (var kv in regularFiles.OrderBy(p => p.Key, StringComparer.Ordinal))
        {
            string rel = kv.Key;
            string full = kv.Value;
            if (AssetTypeCapabilities.ResolveIdentityStorage(rel, full, effectiveHint) != AssetIdentityStorageMode.EmbeddedHeader)
                continue;
            try
            {
                var info = new FileInfo(full);
                if (info.Length <= 2 || info.Length > 16 * 1024 * 1024) continue;
                using var fs = new FileStream(full, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
                Span<byte> peek = stackalloc byte[16];
                int n = fs.Read(peek);
                if (n <= 0 || !AssetMeta.LooksLikeJsonObject(peek[..n])) continue;
                fs.Position = 0;
                byte[] bytes = new byte[info.Length];
                int read = 0;
                while (read < bytes.Length)
                {
                    int c = fs.Read(bytes, read, bytes.Length - read);
                    if (c == 0) break;
                    read += c;
                }
                if (AssetMeta.TryReadHeaderGuid(bytes.AsSpan(0, read), out string headerGuid, out string headerErr))
                {
                    pathClaims[rel] = headerGuid;
                }
                else if (headerErr != null)
                {
                    malformedMetas.Add(new AssetMalformedMeta(rel, headerErr));
                }
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
            {
                continue;
            }
        }
    }

    private static void AddConflictPath(Dictionary<string, List<string>> buckets, string guid, string path)
    {
        if (string.IsNullOrWhiteSpace(guid)) return;
        if (!buckets.TryGetValue(guid, out var list))
        {
            list = new List<string>();
            buckets[guid] = list;
        }
        if (!list.Contains(path, StringComparer.OrdinalIgnoreCase))
            list.Add(path);
    }

    private static void RecordManifestConflictGuidsFromRaw(
        string projectRoot,
        Dictionary<string, string> sourceClaims,
        Dictionary<string, List<string>> conflictBuckets)
    {
        try
        {
            string rawPath = AssetArtifactManifest.PathFor(projectRoot);
            if (!File.Exists(rawPath)) return;
            using var doc = System.Text.Json.JsonDocument.Parse(File.ReadAllText(rawPath));
            if (doc.RootElement.ValueKind != System.Text.Json.JsonValueKind.Object ||
                !doc.RootElement.TryGetProperty("entries", out var entries) ||
                entries.ValueKind != System.Text.Json.JsonValueKind.Array)
                return;
            foreach (var item in entries.EnumerateArray())
            {
                if (item.ValueKind != System.Text.Json.JsonValueKind.Object) continue;
                if (!item.TryGetProperty("sourcePath", out var sp) || sp.ValueKind != System.Text.Json.JsonValueKind.String) continue;
                if (!item.TryGetProperty("assetGuid", out var ag) || ag.ValueKind != System.Text.Json.JsonValueKind.String) continue;
                string srcPath = sp.GetString();
                string prodPath = item.TryGetProperty("productPath", out var pp) && pp.ValueKind == System.Text.Json.JsonValueKind.String
                    ? pp.GetString() : srcPath;
                if (!AssetMeta.TryNormalizeGuid(ag.GetString(), out string mGuid)) continue;
                if (sourceClaims != null && sourceClaims.TryGetValue(srcPath, out string metaGuid) &&
                    !string.Equals(metaGuid, mGuid, StringComparison.OrdinalIgnoreCase))
                {
                    AddConflictPath(conflictBuckets, metaGuid, $"CAResources/{srcPath}");
                    AddConflictPath(conflictBuckets, metaGuid, $"CAAssets/{prodPath}");
                    AddConflictPath(conflictBuckets, mGuid, $"CAResources/{srcPath}");
                    AddConflictPath(conflictBuckets, mGuid, $"CAAssets/{prodPath}");
                }
            }
        }
        catch (Exception) { }
    }

    private static void OverlayManifestIntoSingleRoot(
        string projectRoot,
        AssetTargetRoot rootKind,
        Dictionary<string, string> pathClaims,
        Dictionary<string, string> guidToSourcePath,
        Dictionary<string, string> guidToProductPath,
        List<AssetMalformedMeta> malformedMetas,
        out Dictionary<string, List<string>> conflictBuckets)
    {
        conflictBuckets = new Dictionary<string, List<string>>(StringComparer.OrdinalIgnoreCase);
        if (AssetArtifactManifest.TryLoad(projectRoot, out var manifest, out string errCode, out string errMsg))
        {
            foreach (var entry in manifest.Entries)
            {
                if (!string.IsNullOrEmpty(entry.SubAssetKey))
                {
                    guidToProductPath[entry.AssetGuid] = entry.ProductPath;
                    continue;
                }
                if (rootKind == AssetTargetRoot.SourceFiles &&
                    pathClaims.TryGetValue(entry.SourcePath, out string metaGuid) &&
                    !string.Equals(metaGuid, entry.AssetGuid, StringComparison.OrdinalIgnoreCase))
                {
                    malformedMetas.Add(new AssetMalformedMeta(
                        AssetArtifactManifest.FileName,
                        $"{AssetArtifactErrorCodes.GuidMismatch}: {entry.SourcePath} (.meta={metaGuid}, manifest={entry.AssetGuid})"));
                    AddConflictPath(conflictBuckets, metaGuid, entry.SourcePath);
                    AddConflictPath(conflictBuckets, metaGuid, entry.ProductPath);
                    AddConflictPath(conflictBuckets, entry.AssetGuid, entry.SourcePath);
                    AddConflictPath(conflictBuckets, entry.AssetGuid, entry.ProductPath);
                    continue;
                }
                guidToProductPath[entry.AssetGuid] = entry.ProductPath;
                if (rootKind == AssetTargetRoot.SourceFiles)
                {
                    guidToSourcePath[entry.AssetGuid] = entry.SourcePath;
                }
            }
        }
        else
        {
            malformedMetas.Add(new AssetMalformedMeta(AssetArtifactManifest.FileName, $"{errCode}: {errMsg}"));
            RecordManifestConflictGuidsFromRaw(
                projectRoot,
                rootKind == AssetTargetRoot.SourceFiles ? pathClaims : null,
                conflictBuckets);
        }
    }

    private static AssetIdentityIndex FinalizeIndex(
        string contentRoot,
        string projectRoot,
        string sourceRoot,
        string assetRoot,
        Dictionary<string, string> assetClaims,
        Dictionary<string, string> sourceClaims,
        Dictionary<string, string> unhintedClaims,
        Dictionary<string, string> manifestGuidToSource,
        Dictionary<string, string> manifestGuidToProduct,
        Dictionary<string, List<string>> manifestConflictGuids,
        List<string> orphanMetas,
        List<AssetMalformedMeta> malformedMetas)
    {
        var byGuidLogical = new Dictionary<string, List<(string Kind, string Path)>>(StringComparer.OrdinalIgnoreCase);
        void AddLogical(string guid, string kind, string rel)
        {
            if (string.IsNullOrWhiteSpace(guid) || string.IsNullOrWhiteSpace(rel)) return;
            if (!byGuidLogical.TryGetValue(guid, out var list))
            {
                list = new List<(string, string)>();
                byGuidLogical[guid] = list;
            }
            if (!list.Any(item => item.Kind == kind && string.Equals(item.Path, rel, StringComparison.OrdinalIgnoreCase)))
                list.Add((kind, rel));
        }

        if (assetClaims != null)
            foreach (var (rel, guid) in assetClaims) AddLogical(guid, "asset", rel);
        if (sourceClaims != null)
            foreach (var (rel, guid) in sourceClaims) AddLogical(guid, "source", rel);
        if (unhintedClaims != null)
            foreach (var (rel, guid) in unhintedClaims) AddLogical(guid, "other", rel);

        foreach (var (guid, prodRel) in manifestGuidToProduct)
            AddLogical(guid, "manifest-product", prodRel);
        foreach (var (guid, srcRel) in manifestGuidToSource)
            AddLogical(guid, "manifest-source", srcRel);

        var guidToPath = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var pathToGuid = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var guidToSourcePath = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var guidToProductPath = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var duplicates = new List<AssetDuplicateGuid>();
        var conflictSet = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        if (manifestConflictGuids != null)
        {
            foreach (var (guid, paths) in manifestConflictGuids.OrderBy(kv => kv.Key, StringComparer.Ordinal))
            {
                if (paths.Count == 0) continue;
                paths.Sort(StringComparer.Ordinal);
                duplicates.Add(new AssetDuplicateGuid(guid, paths.AsReadOnly()));
                conflictSet.Add(guid);
            }
        }

        foreach (var (guid, items) in byGuidLogical.OrderBy(p => p.Key, StringComparer.Ordinal))
        {
            if (conflictSet.Contains(guid)) continue;

            // 同 GUID 的合法 1:1 源-产配对合并：允许恰好 1 条 source(含 manifest-source) + 1 条 manifest-product；
            // 若出现多个不同 source、多个不同 asset、或 native asset 与 manifest-product 冲突，则仍报 E_DUPLICATE_GUID。
            var distinctAssets = items.Where(i => i.Kind == "asset").Select(i => i.Path).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
            var distinctSources = items.Where(i => i.Kind is "source" or "manifest-source").Select(i => i.Path).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
            var distinctProducts = items.Where(i => i.Kind == "manifest-product").Select(i => i.Path).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
            var distinctOthers = items.Where(i => i.Kind == "other").Select(i => i.Path).Distinct(StringComparer.OrdinalIgnoreCase).ToList();

            bool hasConflict =
                distinctOthers.Count > 1 ||
                distinctAssets.Count > 1 ||
                distinctSources.Count > 1 ||
                distinctProducts.Count > 1 ||
                (distinctAssets.Count == 1 && (distinctSources.Count > 0 || distinctProducts.Count > 0)) ||
                (distinctOthers.Count == 1 && (distinctAssets.Count > 0 || distinctSources.Count > 0 || distinctProducts.Count > 0));

            if (hasConflict)
            {
                var colliding = items.Select(i => i.Path).Distinct(StringComparer.OrdinalIgnoreCase).OrderBy(p => p, StringComparer.Ordinal).ToList();
                duplicates.Add(new AssetDuplicateGuid(guid, colliding.AsReadOnly()));
                continue;
            }

            if (distinctAssets.Count == 1)
            {
                string p = distinctAssets[0];
                guidToProductPath[guid] = p;
                guidToPath[guid] = p;
                pathToGuid[p] = guid;
            }
            else if (distinctOthers.Count == 1)
            {
                string p = distinctOthers[0];
                guidToPath[guid] = p;
                pathToGuid[p] = guid;
            }
            else
            {
                if (distinctProducts.Count == 1)
                {
                    string prod = distinctProducts[0];
                    guidToProductPath[guid] = prod;
                    pathToGuid[prod] = guid;
                }
                if (distinctSources.Count == 1)
                {
                    string src = distinctSources[0];
                    guidToSourcePath[guid] = src;
                    pathToGuid.TryAdd(src, guid);
                }

                // 主 GuidToPath 口径：按 ContentRoot 所属根优先返回对应根相对路径（工程级优先产物路径，源根优先源路径）。
                bool preferSource = !string.IsNullOrEmpty(sourceRoot) &&
                    string.Equals(contentRoot, sourceRoot, StringComparison.OrdinalIgnoreCase);
                if (preferSource && distinctSources.Count == 1)
                    guidToPath[guid] = distinctSources[0];
                else if (distinctProducts.Count == 1)
                    guidToPath[guid] = distinctProducts[0];
                else if (distinctSources.Count == 1)
                    guidToPath[guid] = distinctSources[0];
            }
        }

        orphanMetas.Sort(StringComparer.Ordinal);
        return new AssetIdentityIndex(
            contentRoot,
            projectRoot,
            sourceRoot,
            assetRoot,
            guidToPath,
            pathToGuid,
            guidToSourcePath,
            guidToProductPath,
            duplicates,
            orphanMetas,
            malformedMetas);
    }

    public bool TryGetPath(string guid, out string relativePath)
    {
        relativePath = null;
        if (!AssetMeta.TryNormalizeGuid(guid, out string norm)) return false;
        return GuidToPath.TryGetValue(norm, out relativePath);
    }

    public bool TryGetGuid(string relativePath, out string guid)
    {
        guid = null;
        if (string.IsNullOrWhiteSpace(relativePath)) return false;
        return PathToGuid.TryGetValue(relativePath.Replace('\\', '/'), out guid);
    }

    public AssetReferenceResolution Resolve(string guid, string path)
    {
        bool hasGuid = !string.IsNullOrWhiteSpace(guid);
        bool hasPath = !string.IsNullOrWhiteSpace(path);
        if (!hasGuid && !hasPath)
            return new AssetReferenceResolution(AssetReferenceResolutionKind.Empty, null, null, null, null);

        string normalizedGuid = null;
        if (hasGuid)
        {
            if (AssetMeta.TryNormalizeGuid(guid, out normalizedGuid))
            {
                if (m_conflicts.TryGetValue(normalizedGuid, out var colliding))
                {
                    return new AssetReferenceResolution(
                        AssetReferenceResolutionKind.Conflict,
                        null,
                        normalizedGuid,
                        path,
                        $"资产 GUID 冲突（{normalizedGuid}）：{string.Join(" 与 ", colliding)}",
                        colliding);
                }
                if (GuidToPath.TryGetValue(normalizedGuid, out string livePath))
                {
                    string full = Path.Combine(ContentRoot, livePath.Replace('/', Path.DirectorySeparatorChar));
                    if (File.Exists(full))
                    {
                        return new AssetReferenceResolution(
                            AssetReferenceResolutionKind.ResolvedByGuid,
                            livePath,
                            normalizedGuid,
                            path,
                            null);
                    }
                }
            }
        }

        if (hasPath)
        {
            try
            {
                string full = AssetDatabase.AuthoringPath(ContentRoot, path);
                if (File.Exists(full))
                {
                    string reason = hasGuid
                        ? $"未命中 GUID {guid}，已按路径回退恢复：{path}"
                        : null;
                    return new AssetReferenceResolution(
                        AssetReferenceResolutionKind.ResolvedByPathFallback,
                        path,
                        normalizedGuid,
                        path,
                        reason);
                }
            }
            catch (Exception ex) when (ex is ArgumentException || ex is IOException)
            {
                return new AssetReferenceResolution(
                    AssetReferenceResolutionKind.Missing,
                    null,
                    normalizedGuid ?? guid,
                    path,
                    $"引用路径非法（{path}）：{ex.Message}");
            }
        }

        string detail = hasGuid && hasPath
            ? $"找不到目标资产（guid={guid}，上次路径={path}）"
            : hasGuid
                ? $"找不到目标资产（guid={guid}）"
                : $"源文件缺失 {path}";
        return new AssetReferenceResolution(
            AssetReferenceResolutionKind.Missing,
            null,
            normalizedGuid ?? guid,
            path,
            detail);
    }

    /// <summary>
    /// 按运行时资产根（<c>CAAssets/</c>）解析 GUID/路径引用（ASSET-06 D2）：
    /// 优先按 <c>guid</c> 命中 <see cref="GuidToProductPath"/> 中位于运行时资产根的真实文件（返回 <c>ResolvedByGuid</c>），
    /// 绝不将 <c>CAResources/</c> 源路径误拼到 <c>CAAssets/</c>；未命中再按 <c>path</c> 回退验证。
    /// </summary>
    public AssetReferenceResolution ResolveRuntimeAsset(string guid, string path)
    {
        bool hasGuid = !string.IsNullOrWhiteSpace(guid);
        bool hasPath = !string.IsNullOrWhiteSpace(path);
        if (!hasGuid && !hasPath)
            return new AssetReferenceResolution(AssetReferenceResolutionKind.Empty, null, null, null, null);

        string runtimeRoot = !string.IsNullOrEmpty(AssetRoot) ? AssetRoot : ContentRoot;
        string normalizedGuid = null;
        if (hasGuid && AssetMeta.TryNormalizeGuid(guid, out normalizedGuid))
        {
            if (m_conflicts.TryGetValue(normalizedGuid, out var colliding))
            {
                return new AssetReferenceResolution(
                    AssetReferenceResolutionKind.Conflict,
                    null,
                    normalizedGuid,
                    path,
                    $"资产 GUID 冲突（{normalizedGuid}）：{string.Join(" 与 ", colliding)}",
                    colliding);
            }
            if (GuidToProductPath.TryGetValue(normalizedGuid, out string prodPath) &&
                !string.IsNullOrEmpty(runtimeRoot))
            {
                string full = Path.Combine(runtimeRoot, prodPath.Replace('/', Path.DirectorySeparatorChar));
                if (File.Exists(full))
                {
                    return new AssetReferenceResolution(
                        AssetReferenceResolutionKind.ResolvedByGuid,
                        prodPath,
                        normalizedGuid,
                        path,
                        null);
                }
            }
        }

        if (hasPath && !string.IsNullOrEmpty(runtimeRoot))
        {
            try
            {
                string full = AssetDatabase.AuthoringPath(runtimeRoot, path);
                if (File.Exists(full))
                {
                    string reason = hasGuid ? $"未命中 GUID {guid}，已按运行时路径回退恢复：{path}" : null;
                    return new AssetReferenceResolution(
                        AssetReferenceResolutionKind.ResolvedByPathFallback,
                        path,
                        normalizedGuid,
                        path,
                        reason);
                }
            }
            catch (Exception ex) when (ex is ArgumentException || ex is IOException)
            {
                return new AssetReferenceResolution(
                    AssetReferenceResolutionKind.Missing,
                    null,
                    normalizedGuid ?? guid,
                    path,
                    $"引用路径非法（{path}）：{ex.Message}");
            }
        }

        string detail = hasGuid && hasPath
            ? $"找不到运行时资产（guid={guid}，上次路径={path}）"
            : hasGuid
                ? $"找不到运行时资产（guid={guid}）"
                : $"运行时资产缺失 {path}";
        return new AssetReferenceResolution(
            AssetReferenceResolutionKind.Missing,
            null,
            normalizedGuid ?? guid,
            path,
            detail);
    }

    /// <summary>
    /// 显式确保单个资产拥有稳定身份：
    /// 严格按 AssetTypeCapabilities.ResolveIdentityStorage 分发（EmbeddedHeader 写文件头、SidecarMeta 写 .meta、None 拒绝）。
    /// </summary>
    public static string EnsureIdentity(string contentRoot, string relativePath, AssetTargetRoot? rootHint = null)
    {
        if (string.IsNullOrWhiteSpace(relativePath))
            throw new ArgumentException("相对路径不能为空", nameof(relativePath));
        string fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot));
        string full = AssetDatabase.AuthoringPath(contentRoot, relativePath);
        if (!File.Exists(full))
            throw new FileNotFoundException($"找不到要登记身份的资产：{relativePath}", full);

        AssetTargetRoot? effectiveHint = InferRootHint(fullRoot, rootHint);
        var mode = AssetTypeCapabilities.ResolveIdentityStorage(relativePath, full, effectiveHint);
        if (mode == AssetIdentityStorageMode.EmbeddedHeader)
        {
            byte[] bytes = File.ReadAllBytes(full);
            if (AssetMeta.TryReadHeaderGuid(bytes, out string existing, out _))
                return existing;
            string fresh = AssetMeta.NewGuid();
            byte[] updated;
            if (relativePath.EndsWith(".scene", StringComparison.OrdinalIgnoreCase))
            {
                // Upgrade legacy v1–v4 .scene files cleanly to valid v5 (formatVersion=5 + components arrays)
                // so SceneCodec.Load never rejects assetGuid on version < 5.
                var parsedScene = Scene.SceneCodec.Decode(bytes, full);
                parsedScene.AssetGuid = fresh;
                updated = Scene.SceneCodec.Encode(parsedScene);
            }
            else
            {
                updated = AssetMeta.WithHeaderGuid(bytes, fresh, indented: false);
            }
            AssetMeta.WriteBytesAtomic(full, updated);
            return fresh;
        }

        if (mode != AssetIdentityStorageMode.SidecarMeta)
            throw new InvalidOperationException($"不支持为此类型生成资产 GUID（策略={mode}）：{relativePath}");

        string metaFull = AssetMeta.MetaPathFor(full);
        if (File.Exists(metaFull) && AssetMeta.TryReadSidecarGuid(metaFull, out string metaGuid, out _))
            return metaGuid;

        // ASSET-06 D2：创建 .meta 前先查工程根 AssetArtifacts.json 的 sourcePath，命中则复用该 assetGuid，
        // 杜绝后补 .meta 时生成第二份冲突 GUID。
        string reuseGuid = null;
        string normRel = relativePath.Replace('\\', '/');
        string parentProject = Path.GetDirectoryName(fullRoot);
        if (!string.IsNullOrWhiteSpace(parentProject) && AssetArtifactManifest.Exists(parentProject) &&
            AssetArtifactManifest.TryLoad(parentProject, out var manifest, out _, out _) &&
            manifest.TryGetBySourcePath(normRel, out var artEntry) &&
            AssetMeta.TryNormalizeGuid(artEntry.AssetGuid, out string existingManifestGuid))
        {
            reuseGuid = existingManifestGuid;
        }
        return AssetMeta.WriteSidecarMeta(full, reuseGuid);
    }

    /// <summary>显式为内容根内全部支持资产批量补齐稳定身份（按策略契约分发，跳过 None 与重解析点）。</summary>
    public static int EnsureAllIdentities(string contentRoot, AssetTargetRoot? rootHint = null)
    {
        string fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot));
        if (!Directory.Exists(fullRoot))
            throw new DirectoryNotFoundException($"内容根不存在：{contentRoot}");
        AssetTargetRoot? effectiveHint = InferRootHint(fullRoot, rootHint);
        int created = 0;
        var index = Build(fullRoot, effectiveHint);
        var pending = new Stack<string>();
        pending.Push(fullRoot);
        while (pending.Count > 0)
        {
            string dir = pending.Pop();
            foreach (string sub in Directory.EnumerateDirectories(dir))
            {
                if ((File.GetAttributes(sub) & FileAttributes.ReparsePoint) != 0) continue;
                string relDir = Path.GetRelativePath(fullRoot, sub).Replace('\\', '/');
                if (AssetMeta.IsRestrictedSegmentPath(relDir)) continue;
                pending.Push(sub);
            }
            foreach (string file in Directory.EnumerateFiles(dir))
            {
                if ((File.GetAttributes(file) & FileAttributes.ReparsePoint) != 0) continue;
                string rel = Path.GetRelativePath(fullRoot, file).Replace('\\', '/');
                if (index.TryGetGuid(rel, out _)) continue;
                var mode = AssetTypeCapabilities.ResolveIdentityStorage(rel, file, effectiveHint);
                if (mode is AssetIdentityStorageMode.EmbeddedHeader or AssetIdentityStorageMode.SidecarMeta)
                {
                    EnsureIdentity(fullRoot, rel, effectiveHint);
                    created++;
                }
            }
        }
        return created;
    }
}
