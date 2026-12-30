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
    public IReadOnlyDictionary<string, string> GuidToPath { get; }
    public IReadOnlyDictionary<string, string> PathToGuid { get; }
    public IReadOnlyList<AssetDuplicateGuid> DuplicateGuids { get; }
    public IReadOnlyList<string> OrphanMetas { get; }
    public IReadOnlyList<AssetMalformedMeta> MalformedMetas { get; }

    private readonly Dictionary<string, IReadOnlyList<string>> m_conflicts;

    private AssetIdentityIndex(
        string contentRoot,
        Dictionary<string, string> guidToPath,
        Dictionary<string, string> pathToGuid,
        List<AssetDuplicateGuid> duplicates,
        List<string> orphanMetas,
        List<AssetMalformedMeta> malformedMetas)
    {
        ContentRoot = contentRoot;
        GuidToPath = guidToPath;
        PathToGuid = pathToGuid;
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

        var regularFiles = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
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

        // 收集 (path -> guid)：自有头优先，外部资产读 .meta。
        var pathClaims = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var canonicalRel = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (string rel in regularFiles.Keys) canonicalRel[rel] = rel;

        var orphanMetas = new List<string>();
        var malformedMetas = new List<AssetMalformedMeta>();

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

        var byGuid = new Dictionary<string, List<string>>(StringComparer.OrdinalIgnoreCase);
        foreach (var (rel, guid) in pathClaims)
        {
            if (!byGuid.TryGetValue(guid, out var list))
            {
                list = new List<string>();
                byGuid[guid] = list;
            }
            list.Add(rel);
        }

        var guidToPath = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var pathToGuid = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var duplicates = new List<AssetDuplicateGuid>();

        foreach (var (guid, paths) in byGuid.OrderBy(p => p.Key, StringComparer.Ordinal))
        {
            paths.Sort(StringComparer.Ordinal);
            if (paths.Count == 1)
            {
                guidToPath[guid] = paths[0];
                pathToGuid[paths[0]] = guid;
            }
            else
            {
                duplicates.Add(new AssetDuplicateGuid(guid, paths.AsReadOnly()));
            }
        }

        orphanMetas.Sort(StringComparer.Ordinal);
        return new AssetIdentityIndex(fullRoot, guidToPath, pathToGuid, duplicates, orphanMetas, malformedMetas);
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
        return AssetMeta.WriteSidecarMeta(full);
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
