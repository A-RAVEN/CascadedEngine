using System;
using System.Buffers;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;

namespace Scripting.Managed.Assets;

/// <summary>ASSET-06 统一错误码（与 <c>Tools/asset_artifact_manifest.py</c> / <c>Tools/check_assets.py</c> 逐字对齐）。</summary>
public static class AssetArtifactErrorCodes
{
    /// <summary>清单结构/字段非法。</summary>
    public const string ManifestInvalid = "E_ARTIFACT_MANIFEST_INVALID";
    /// <summary>相对路径越界/非法段/受限目录。</summary>
    public const string PathUnsafe = "E_ARTIFACT_PATH_UNSAFE";
    /// <summary>类型所有权违规（原生资产/代码/未允许后缀）。</summary>
    public const string Ownership = "E_ARTIFACT_OWNERSHIP";
    /// <summary>路径链含符号链接/重解析点。</summary>
    public const string ReparsePoint = "E_ARTIFACT_REPARSE_POINT";
    /// <summary>清单内 productPath/sourcePath 大小写重复。</summary>
    public const string DuplicatePath = "E_ARTIFACT_DUPLICATE_PATH";
    /// <summary>entries 未按 productPath 的 UTF-8 码点序升序排列。</summary>
    public const string ManifestUnsorted = "E_ARTIFACT_MANIFEST_UNSORTED";
    /// <summary>声明的 importHash 与确定性重算不一致（三端统一归入 <see cref="HashMismatch"/>，保留别名常量以免破坏调用点）。</summary>
    public const string ImportHashMismatch = HashMismatch;
    /// <summary>两个无关资产共用同一 GUID。</summary>
    public const string DuplicateGuid = "E_DUPLICATE_GUID";
    /// <summary>清单 assetGuid 与本地 <c>.meta</c> 的 guid 冲突（默认拒绝，不静默覆写）。</summary>
    public const string GuidMismatch = "E_ARTIFACT_GUID_MISMATCH";
    /// <summary>产物磁盘内容哈希/长度与清单登记不符。</summary>
    public const string HashMismatch = "E_ARTIFACT_HASH_MISMATCH";
    /// <summary>缓存配置含明文凭据、落在源/资产根或只读 SDK 内等安全红线。</summary>
    public const string InsecureCacheConfig = "E_INSECURE_CACHE_CONFIG";
    /// <summary>缓存配置结构/类型/重复键非法（与 Python <c>E_ARTIFACT_CACHE_CONFIG</c> 逐字对齐）。</summary>
    public const string CacheConfigInvalid = "E_ARTIFACT_CACHE_CONFIG";
    /// <summary>拉取缺少可信预期哈希/长度。</summary>
    public const string ExpectedHashRequired = "E_ARTIFACT_EXPECTED_HASH_REQUIRED";
}

public sealed class AssetArtifactManifestException : Exception
{
    public string Code { get; }

    public AssetArtifactManifestException(string code, string message) : base(message)
    {
        Code = string.IsNullOrWhiteSpace(code) ? AssetArtifactErrorCodes.ManifestInvalid : code;
    }
}

/// <summary>
/// 清单条目（<c>&lt;project&gt;/AssetArtifacts.json</c>，schemaVersion = 1）：声明一条导入产物与源素材、
/// 导入参数及身份的强绑定。字段顺序与 <see cref="AssetArtifactManifest.Serialize"/> 逐字对齐三端协议。
/// </summary>
public sealed record AssetArtifactEntry(
    string AssetGuid,
    string ProductPath,
    string SourcePath,
    string ImporterId,
    int ImporterVersion,
    string Platform,
    string SourceSha256,
    string MetaSha256,
    string ImportHash,
    string ProductSha256,
    long ProductSizeBytes,
    string SubAssetKey = "",
    string ProductKind = "",
    string Role = "",
    IReadOnlyList<string> DependencyGuids = null,
    IReadOnlyDictionary<string, string> ExternalSourceHashes = null,
    string ImportSettingsHash = "")
{
    public bool HasExtendedFields =>
        !string.IsNullOrEmpty(SubAssetKey) ||
        !string.IsNullOrEmpty(ImportSettingsHash) ||
        (DependencyGuids != null && DependencyGuids.Count > 0) ||
        (ExternalSourceHashes != null && ExternalSourceHashes.Count > 0);

    /// <summary>按确定性算法计算 <c>importHash</c> 后构造条目。</summary>
    public static AssetArtifactEntry Create(
        string assetGuid,
        string productPath,
        string sourcePath,
        string importerId,
        int importerVersion,
        string platform,
        string sourceSha256,
        string metaSha256,
        string productSha256,
        long productSizeBytes,
        string subAssetKey = "",
        string productKind = "",
        string role = "",
        IReadOnlyList<string> dependencyGuids = null,
        IReadOnlyDictionary<string, string> externalSourceHashes = null,
        string importSettingsHash = "",
        IReadOnlyDictionary<string, string> resolvedDependencyProductHashes = null) =>
        new(
            assetGuid,
            productPath,
            sourcePath,
            importerId,
            importerVersion,
            platform,
            sourceSha256,
            metaSha256 ?? string.Empty,
            AssetArtifactManifest.ComputeExtendedImportHash(
                importerId, importerVersion, platform, sourceSha256, metaSha256,
                subAssetKey, importSettingsHash, externalSourceHashes, resolvedDependencyProductHashes),
            productSha256,
            productSizeBytes,
            subAssetKey ?? string.Empty,
            productKind ?? string.Empty,
            role ?? string.Empty,
            dependencyGuids,
            externalSourceHashes,
            importSettingsHash ?? string.Empty);
}

/// <summary>
/// 工程级源-产强绑定清单（ASSET-06 D1）：位于工程根、与 <c>EditorProject.json</c> 并列，不污染
/// <c>CAResources/</c>、<c>CAAssets/</c> 与独立发布包。
/// - 条目按 <c>productPath</c> 的 UTF-8 码点序（<see cref="CompareUtf8Ordinal"/>）严格升序，读取时乱序显式拒绝
///   （<c>E_ARTIFACT_MANIFEST_UNSORTED</c>），写入时一律排序；
/// - <c>importHash = SHA256("v1|" + importerId + "|" + importerVersion + "|" + platform + "|" + sourceSha256 + "|" + metaSha256)</c>，
///   与 Python 工具链逐字节一致；
/// - 严格类型所有权：仅允许受允许的机器导入产物，严禁 <c>.scene/.mat/.cue/.mix/.rml/.rcss/.shLib/.cs/.meta</c>
///   成为水合目标；拒绝绝对路径、<c>.</c>/<c>..</c>、受限段、重解析点、大小写重复、非法 UUID/哈希及与
///   <c>.meta</c> 的 GUID 冲突（<c>E_ARTIFACT_GUID_MISMATCH</c>）；
/// - 写盘一律原子（同目录临时文件 + 原子替换）。
/// </summary>
public sealed class AssetArtifactManifest
{
    public const string FileName = "AssetArtifacts.json";
    public const int CurrentSchemaVersion = 1;
    public const string ContentRootName = "CAResources";
    public const string AssetRootName = "CAAssets";

    private static readonly UTF8Encoding Utf8NoBom = new(false);

    /// <summary>内置受允许的机器导入产物后缀（与 C# <c>AssetTypeCapabilities</c> / Python <c>BINARY_PRODUCT_EXTS</c> 对齐）。</summary>
    private static readonly HashSet<string> BuiltinImportedProductExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".tex", ".mesh", ".skel", ".anim", ".aud", ".res",
    };

    /// <summary>严禁出现在清单中或成为水合目标的后缀（引擎原生资产 / 代码 / 着色器 / 元数据）。</summary>
    private static readonly HashSet<string> ForbiddenArtifactExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".scene", ".mat", ".cue", ".mix", ".rml", ".rcss", ".shlib",
        ".cs", ".slang", ".hslang", ".meta", ".csproj", ".dll", ".pdb", ".tmp",
    };

    private static readonly HashSet<string> ForbiddenSourceExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".cs", ".slang", ".hslang", ".meta",
    };

    public static readonly IComparer<string> Utf8OrdinalComparer = Comparer<string>.Create(CompareUtf8Ordinal);

    public int SchemaVersion { get; }
    public IReadOnlyList<AssetArtifactEntry> Entries { get; }

    public AssetArtifactManifest(IEnumerable<AssetArtifactEntry> entries = null, int schemaVersion = CurrentSchemaVersion)
    {
        SchemaVersion = schemaVersion;
        Entries = SortEntries(entries);
    }

    public static AssetArtifactManifest Empty { get; } = new(Array.Empty<AssetArtifactEntry>());

    public static string PathFor(string projectRoot) =>
        Path.Combine(Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot)), FileName);

    public static bool Exists(string projectRoot)
    {
        if (string.IsNullOrWhiteSpace(projectRoot)) return false;
        try { return File.Exists(PathFor(projectRoot)); }
        catch (Exception) { return false; }
    }

    /// <summary>
    /// 确定性 <c>importHash</c>（与 Python 逐字节一致）：
    /// <c>SHA256("v1|" + importerId + "|" + importerVersion + "|" + platform + "|" + sourceSha256 + "|" + metaSha256)</c>。
    /// </summary>
    public static string ComputeImportHash(
        string importerId,
        int importerVersion,
        string platform,
        string sourceSha256,
        string metaSha256)
    {
        string payload = "v1|" + (importerId ?? string.Empty) +
                         "|" + importerVersion.ToString(CultureInfo.InvariantCulture) +
                         "|" + (platform ?? string.Empty) +
                         "|" + (sourceSha256 ?? string.Empty) +
                         "|" + (metaSha256 ?? string.Empty);
        byte[] hash = SHA256.HashData(Utf8NoBom.GetBytes(payload));
        return Convert.ToHexString(hash).ToLowerInvariant();
    }

    /// <summary>
    /// 1:N 多产物扩展确定性 <c>importHash</c>（空扩展字段时退化为 v1 公式字节不变；
    /// 非空时纳入 subAssetKey、importSettingsHash、有序 externalSourceHashes 与目标依赖的 productSha256）。
    /// </summary>
    public static string ComputeExtendedImportHash(
        string importerId,
        int importerVersion,
        string platform,
        string sourceSha256,
        string metaSha256,
        string subAssetKey,
        string importSettingsHash,
        IReadOnlyDictionary<string, string> externalSourceHashes,
        IReadOnlyDictionary<string, string> resolvedDependencyProductHashes)
    {
        bool hasExt = externalSourceHashes != null && externalSourceHashes.Count > 0;
        bool hasDep = resolvedDependencyProductHashes != null && resolvedDependencyProductHashes.Count > 0;
        if (string.IsNullOrEmpty(subAssetKey) && string.IsNullOrEmpty(importSettingsHash) && !hasExt && !hasDep)
            return ComputeImportHash(importerId, importerVersion, platform, sourceSha256, metaSha256);

        string extPart = hasExt
            ? string.Join(",", externalSourceHashes.OrderBy(kv => kv.Key, Utf8OrdinalComparer).Select(kv => kv.Key + "=" + kv.Value))
            : string.Empty;
        string depPart = hasDep
            ? string.Join(",", resolvedDependencyProductHashes.OrderBy(kv => kv.Key, Utf8OrdinalComparer).Select(kv => kv.Key + "=" + kv.Value))
            : string.Empty;
        string payload = "v2|" + (importerId ?? string.Empty) +
                         "|" + importerVersion.ToString(CultureInfo.InvariantCulture) +
                         "|" + (platform ?? string.Empty) +
                         "|" + (sourceSha256 ?? string.Empty) +
                         "|" + (metaSha256 ?? string.Empty) +
                         "|" + (subAssetKey ?? string.Empty) +
                         "|" + (importSettingsHash ?? string.Empty) +
                         "|" + extPart +
                         "|" + depPart;
        byte[] hash = SHA256.HashData(Utf8NoBom.GetBytes(payload));
        return Convert.ToHexString(hash).ToLowerInvariant();
    }

    /// <summary>
    /// 统一 UTF-8 码点序（等价于 UTF-8 字节序 / Unicode 码点序，消除 UTF-16 序在非 BMP 字符上的差异）。
    /// </summary>
    public static int CompareUtf8Ordinal(string a, string b)
    {
        if (ReferenceEquals(a, b)) return 0;
        if (a is null) return -1;
        if (b is null) return 1;
        byte[] left = Utf8NoBom.GetBytes(a);
        byte[] right = Utf8NoBom.GetBytes(b);
        int len = Math.Min(left.Length, right.Length);
        for (int i = 0; i < len; ++i)
        {
            if (left[i] != right[i])
                return left[i] < right[i] ? -1 : 1;
        }
        return left.Length.CompareTo(right.Length);
    }

    public static string ComputeFileSha256(string fullPath)
    {
        using var fs = new FileStream(fullPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
        return Convert.ToHexString(SHA256.HashData(fs)).ToLowerInvariant();
    }

    public static string TryComputeFileSha256(string fullPath)
    {
        try
        {
            if (string.IsNullOrWhiteSpace(fullPath) || !File.Exists(fullPath)) return null;
            return ComputeFileSha256(fullPath);
        }
        catch (Exception)
        {
            return null;
        }
    }

    public static bool SourceExists(string projectRoot, AssetArtifactEntry entry)
    {
        if (string.IsNullOrWhiteSpace(projectRoot) || entry == null || string.IsNullOrWhiteSpace(entry.SourcePath))
            return false;
        string full = Path.Combine(
            Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot)),
            ContentRootName,
            entry.SourcePath.Replace('/', Path.DirectorySeparatorChar));
        return File.Exists(full);
    }

    public AssetArtifactEntry FindByProductPath(string productPath)
    {
        if (string.IsNullOrWhiteSpace(productPath)) return null;
        return Entries.FirstOrDefault(e => string.Equals(e.ProductPath, productPath, StringComparison.OrdinalIgnoreCase));
    }

    public AssetArtifactEntry FindBySourcePath(string sourcePath)
    {
        if (string.IsNullOrWhiteSpace(sourcePath)) return null;
        return Entries.FirstOrDefault(e => string.Equals(e.SourcePath, sourcePath, StringComparison.OrdinalIgnoreCase));
    }

    public IReadOnlyList<AssetArtifactEntry> FindAllBySourcePath(string sourcePath)
    {
        if (string.IsNullOrWhiteSpace(sourcePath)) return Array.Empty<AssetArtifactEntry>();
        return Entries.Where(e => string.Equals(e.SourcePath, sourcePath, StringComparison.OrdinalIgnoreCase)).ToList();
    }

    public AssetArtifactEntry FindBySourceAndSubKey(string sourcePath, string subAssetKey)
    {
        if (string.IsNullOrWhiteSpace(sourcePath)) return null;
        string key = subAssetKey ?? string.Empty;
        return Entries.FirstOrDefault(e =>
            string.Equals(e.SourcePath, sourcePath, StringComparison.OrdinalIgnoreCase) &&
            string.Equals(e.SubAssetKey ?? string.Empty, key, StringComparison.OrdinalIgnoreCase));
    }

    public IReadOnlyList<string> FindSourcesDependingOnExternalFile(string externalRelPath)
    {
        if (string.IsNullOrWhiteSpace(externalRelPath)) return Array.Empty<string>();
        string norm = externalRelPath.Replace('\\', '/').Trim('/');
        return Entries
            .Where(e => e.ExternalSourceHashes != null &&
                        e.ExternalSourceHashes.Keys.Any(k => string.Equals(k, norm, StringComparison.OrdinalIgnoreCase)))
            .Select(e => e.SourcePath)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToList();
    }

    public IReadOnlyList<string> FindSourcesDependingOnGuid(string targetGuid)
    {
        if (!AssetMeta.TryNormalizeGuid(targetGuid, out string norm)) return Array.Empty<string>();
        return Entries
            .Where(e => e.DependencyGuids != null &&
                        e.DependencyGuids.Any(g => string.Equals(g, norm, StringComparison.OrdinalIgnoreCase)))
            .Select(e => e.SourcePath)
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToList();
    }

    public AssetArtifactEntry FindByGuid(string assetGuid)
    {
        if (!AssetMeta.TryNormalizeGuid(assetGuid, out string normalized)) return null;
        return Entries.FirstOrDefault(e => string.Equals(e.AssetGuid, normalized, StringComparison.OrdinalIgnoreCase));
    }

    public bool TryGetByProductPath(string productPath, out AssetArtifactEntry entry)
    {
        entry = FindByProductPath(productPath);
        return entry != null;
    }

    public bool TryGetBySourcePath(string sourcePath, out AssetArtifactEntry entry)
    {
        entry = FindBySourcePath(sourcePath);
        return entry != null;
    }

    /// <summary>以 <c>productPath</c> 为键新增或替换条目（返回排序后的新清单实例）。</summary>
    public AssetArtifactManifest Upsert(AssetArtifactEntry entry)
    {
        ArgumentNullException.ThrowIfNull(entry);
        var list = Entries.Where(e => !string.Equals(e.ProductPath, entry.ProductPath, StringComparison.OrdinalIgnoreCase)).ToList();
        list.Add(entry);
        return new AssetArtifactManifest(list);
    }

    public AssetArtifactManifest RemoveByProductPath(string productPath)
    {
        if (string.IsNullOrWhiteSpace(productPath)) return this;
        return new AssetArtifactManifest(
            Entries.Where(e => !string.Equals(e.ProductPath, productPath, StringComparison.OrdinalIgnoreCase)));
    }

    public AssetArtifactManifest RemoveBySourcePath(string sourcePath)
    {
        if (string.IsNullOrWhiteSpace(sourcePath)) return this;
        return new AssetArtifactManifest(
            Entries.Where(e => !string.Equals(e.SourcePath, sourcePath, StringComparison.OrdinalIgnoreCase)));
    }

    /// <summary>读取工程清单：文件不存在返回空清单；结构/所有权/路径/冲突非法抛出 <see cref="AssetArtifactManifestException"/>。</summary>
    public static AssetArtifactManifest Load(string projectRoot)
    {
        if (!TryLoad(projectRoot, out var manifest, out string code, out string message))
            throw new AssetArtifactManifestException(code, message);
        return manifest;
    }

    public static bool TryLoad(
        string projectRoot,
        out AssetArtifactManifest manifest,
        out string errorCode,
        out string errorMessage)
    {
        manifest = Empty;
        errorCode = null;
        errorMessage = null;
        if (string.IsNullOrWhiteSpace(projectRoot))
        {
            errorCode = AssetArtifactErrorCodes.ManifestInvalid;
            errorMessage = "工程根不能为空";
            return false;
        }

        string fullRoot;
        string path;
        try
        {
            fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot));
            path = Path.Combine(fullRoot, FileName);
        }
        catch (Exception ex)
        {
            errorCode = AssetArtifactErrorCodes.ManifestInvalid;
            errorMessage = $"工程根非法（{projectRoot}）：{ex.Message}";
            return false;
        }

        if (!File.Exists(path)) return true;
        try
        {
            if (AssetArtifactPaths.HasReparsePointBelow(fullRoot, FileName))
            {
                errorCode = AssetArtifactErrorCodes.ReparsePoint;
                errorMessage = $"不支持链接清单文件：{path}";
                return false;
            }
            string text = File.ReadAllText(path, Encoding.UTF8);
            manifest = Parse(text, fullRoot);
            return true;
        }
        catch (AssetArtifactManifestException ex)
        {
            errorCode = ex.Code;
            errorMessage = ex.Message;
            manifest = Empty;
            return false;
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
        {
            errorCode = AssetArtifactErrorCodes.ManifestInvalid;
            errorMessage = $"读取 AssetArtifacts.json 失败：{ex.Message}";
            manifest = Empty;
            return false;
        }
    }

    /// <summary>解析清单文本并做完整校验（含可选工程根的符号链接与 <c>.meta</c> GUID 冲突核对）。</summary>
    public static AssetArtifactManifest Parse(string jsonText, string projectRoot = null)
    {
        if (jsonText == null)
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, "AssetArtifacts.json 内容为空");

        JsonDocument doc;
        try
        {
            doc = JsonDocument.Parse(jsonText);
        }
        catch (JsonException ex)
        {
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"AssetArtifacts.json 不是合法 JSON：{ex.Message}");
        }

        using (doc)
        {
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
                throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, "AssetArtifacts.json 根节点必须为对象");

            var seenRoot = new HashSet<string>(StringComparer.Ordinal);
            int schemaVersion = -1;
            bool hasEntries = false;
            var entries = new List<AssetArtifactEntry>();
            foreach (var prop in root.EnumerateObject())
            {
                if (!seenRoot.Add(prop.Name))
                    throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"AssetArtifacts.json 含重复键 '{prop.Name}'");
                switch (prop.Name)
                {
                    case "schemaVersion":
                        if (prop.Value.ValueKind != JsonValueKind.Number || !prop.Value.TryGetInt32(out schemaVersion))
                            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, "schemaVersion 必须为整数");
                        break;
                    case "entries":
                        if (prop.Value.ValueKind != JsonValueKind.Array)
                            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, "entries 必须为数组");
                        hasEntries = true;
                        int index = 0;
                        foreach (var item in prop.Value.EnumerateArray())
                            entries.Add(ParseEntry(item, index++));
                        break;
                    default:
                        throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"AssetArtifacts.json 含未知字段 '{prop.Name}'");
                }
            }

            if (schemaVersion != CurrentSchemaVersion)
                throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"不支持的 schemaVersion={schemaVersion}（期望 {CurrentSchemaVersion}）");
            if (!hasEntries)
                throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, "AssetArtifacts.json 缺少 entries 数组");

            // 严格 UTF-8 码点序校验（乱序显式拒绝，不静默重排）。
            for (int i = 1; i < entries.Count; ++i)
            {
                if (CompareUtf8Ordinal(entries[i - 1].ProductPath, entries[i].ProductPath) > 0)
                    throw new AssetArtifactManifestException(
                        AssetArtifactErrorCodes.ManifestUnsorted,
                        $"entries 必须按 productPath 的 UTF-8 码点序升序排列（entries[{i}] '{entries[i].ProductPath}' 排在 '{entries[i - 1].ProductPath}' 之后）");
            }

            ValidateAll(entries, projectRoot);
            return new AssetArtifactManifest(entries);
        }
    }

    private static AssetArtifactEntry ParseEntry(JsonElement element, int index)
    {
        if (element.ValueKind != JsonValueKind.Object)
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}] 必须为对象");

        var seen = new HashSet<string>(StringComparer.Ordinal);
        string assetGuid = null, productPath = null, sourcePath = null, importerId = null, platform = null;
        string sourceSha = null, metaSha = null, importHash = null, productSha = null;
        string subAssetKey = string.Empty, productKind = string.Empty, role = string.Empty, importSettingsHash = string.Empty;
        List<string> dependencyGuids = null;
        Dictionary<string, string> externalSourceHashes = null;
        int importerVersion = -1;
        long productSize = -1;
        bool hasSize = false;

        foreach (var prop in element.EnumerateObject())
        {
            if (!seen.Add(prop.Name))
                throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}] 含重复键 '{prop.Name}'");
            switch (prop.Name)
            {
                case "assetGuid":
                    assetGuid = RequireString(prop.Value, index, prop.Name);
                    break;
                case "productPath":
                    productPath = RequireString(prop.Value, index, prop.Name);
                    break;
                case "sourcePath":
                    sourcePath = RequireString(prop.Value, index, prop.Name);
                    break;
                case "importerId":
                    importerId = RequireString(prop.Value, index, prop.Name);
                    break;
                case "importerVersion":
                    if (prop.Value.ValueKind != JsonValueKind.Number || !prop.Value.TryGetInt32(out importerVersion))
                        throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}].importerVersion 必须为整数");
                    break;
                case "platform":
                    platform = RequireString(prop.Value, index, prop.Name);
                    break;
                case "sourceSha256":
                    sourceSha = RequireString(prop.Value, index, prop.Name);
                    break;
                case "metaSha256":
                    metaSha = RequireString(prop.Value, index, prop.Name);
                    break;
                case "importHash":
                    importHash = RequireString(prop.Value, index, prop.Name);
                    break;
                case "productSha256":
                    productSha = RequireString(prop.Value, index, prop.Name);
                    break;
                case "productSizeBytes":
                    if (prop.Value.ValueKind != JsonValueKind.Number || !prop.Value.TryGetInt64(out productSize))
                        throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}].productSizeBytes 必须为整数");
                    hasSize = true;
                    break;
                case "subAssetKey":
                    subAssetKey = RequireString(prop.Value, index, prop.Name);
                    break;
                case "productKind":
                    productKind = RequireString(prop.Value, index, prop.Name);
                    break;
                case "role":
                    role = RequireString(prop.Value, index, prop.Name);
                    break;
                case "importSettingsHash":
                    importSettingsHash = RequireString(prop.Value, index, prop.Name);
                    break;
                case "dependencyGuids":
                    if (prop.Value.ValueKind != JsonValueKind.Array)
                        throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}].dependencyGuids 必须为数组");
                    dependencyGuids = new List<string>();
                    foreach (var dg in prop.Value.EnumerateArray())
                    {
                        if (dg.ValueKind != JsonValueKind.String)
                            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}].dependencyGuids 元素必须为字符串");
                        dependencyGuids.Add(dg.GetString() ?? string.Empty);
                    }
                    break;
                case "externalSourceHashes":
                    if (prop.Value.ValueKind != JsonValueKind.Object)
                        throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}].externalSourceHashes 必须为对象");
                    externalSourceHashes = new Dictionary<string, string>(StringComparer.Ordinal);
                    foreach (var eh in prop.Value.EnumerateObject())
                    {
                        if (eh.Value.ValueKind != JsonValueKind.String)
                            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}].externalSourceHashes['{eh.Name}'] 必须为字符串");
                        externalSourceHashes[eh.Name] = eh.Value.GetString() ?? string.Empty;
                    }
                    break;
                default:
                    throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}] 含未知字段 '{prop.Name}'");
            }
        }

        foreach (string field in new[]
                 {
                     "assetGuid", "productPath", "sourcePath", "importerId", "platform",
                     "sourceSha256", "metaSha256", "importHash", "productSha256",
                 })
        {
            bool present = field switch
            {
                "assetGuid" => assetGuid != null,
                "productPath" => productPath != null,
                "sourcePath" => sourcePath != null,
                "importerId" => importerId != null,
                "platform" => platform != null,
                "sourceSha256" => sourceSha != null,
                "metaSha256" => metaSha != null,
                "importHash" => importHash != null,
                "productSha256" => productSha != null,
                _ => true,
            };
            if (!present)
                throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}] 缺少字段 '{field}'");
        }
        if (importerVersion < 0)
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}] 缺少字段 'importerVersion'");
        if (!hasSize)
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}] 缺少字段 'productSizeBytes'");

        // 与 Python 一致：必须为规范小写 hyphenated UUID（拒绝大写或非标准写法，保证跨语言零分歧）。
        return new AssetArtifactEntry(
            assetGuid, productPath, sourcePath, importerId, importerVersion, platform,
            sourceSha, metaSha, importHash, productSha, productSize,
            subAssetKey, productKind, role, dependencyGuids, externalSourceHashes, importSettingsHash);
    }

    private static string RequireString(JsonElement value, int index, string field)
    {
        if (value.ValueKind != JsonValueKind.String)
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{index}].{field} 必须为字符串");
        return value.GetString() ?? string.Empty;
    }

    /// <summary>校验并原子写入 <c>&lt;project&gt;/AssetArtifacts.json</c>（条目按 UTF-8 码点序排序）。</summary>
    public void Save(string projectRoot)
    {
        if (string.IsNullOrWhiteSpace(projectRoot))
            throw new ArgumentException("工程根不能为空", nameof(projectRoot));
        string fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot));
        ValidateAll(Entries, fullRoot);

        if (AssetArtifactPaths.HasReparsePointBelow(fullRoot, null))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ReparsePoint, $"工程根为链接目录，拒绝写入清单：{fullRoot}");

        string target = Path.Combine(fullRoot, FileName);
        if (File.Exists(target) && AssetArtifactPaths.HasReparsePointBelow(fullRoot, FileName))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ReparsePoint, $"不支持链接清单文件：{target}");

        byte[] bytes = Serialize(Entries);
        string temp = target + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var fs = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                fs.Write(bytes, 0, bytes.Length);
                fs.Flush(flushToDisk: true);
            }
            File.Move(temp, target, overwrite: true);
        }
        finally
        {
            try { if (File.Exists(temp)) File.Delete(temp); }
            catch (Exception) { }
        }
    }

    /// <summary>按 schemaVersion=1 与 UTF-8 码点序输出规范化字节（末尾带换行）。</summary>
    public static byte[] Serialize(IEnumerable<AssetArtifactEntry> entries)
    {
        var buffer = new ArrayBufferWriter<byte>();
        using (var writer = new Utf8JsonWriter(buffer, new JsonWriterOptions
               {
                   Indented = true,
                   Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
               }))
        {
            writer.WriteStartObject();
            writer.WriteNumber("schemaVersion", CurrentSchemaVersion);
            writer.WriteStartArray("entries");
            foreach (var entry in SortEntries(entries))
            {
                writer.WriteStartObject();
                writer.WriteString("assetGuid", entry.AssetGuid);
                writer.WriteString("productPath", entry.ProductPath);
                writer.WriteString("sourcePath", entry.SourcePath);
                writer.WriteString("importerId", entry.ImporterId);
                writer.WriteNumber("importerVersion", entry.ImporterVersion);
                writer.WriteString("platform", entry.Platform);
                writer.WriteString("sourceSha256", entry.SourceSha256);
                writer.WriteString("metaSha256", entry.MetaSha256 ?? string.Empty);
                writer.WriteString("importHash", entry.ImportHash);
                writer.WriteString("productSha256", entry.ProductSha256);
                writer.WriteNumber("productSizeBytes", entry.ProductSizeBytes);
                if (!string.IsNullOrEmpty(entry.SubAssetKey))
                    writer.WriteString("subAssetKey", entry.SubAssetKey);
                if (!string.IsNullOrEmpty(entry.ProductKind))
                    writer.WriteString("productKind", entry.ProductKind);
                if (!string.IsNullOrEmpty(entry.Role))
                    writer.WriteString("role", entry.Role);
                if (entry.DependencyGuids != null && entry.DependencyGuids.Count > 0)
                {
                    writer.WriteStartArray("dependencyGuids");
                    foreach (string dg in entry.DependencyGuids.OrderBy(g => g, Utf8OrdinalComparer))
                        writer.WriteStringValue(dg);
                    writer.WriteEndArray();
                }
                if (entry.ExternalSourceHashes != null && entry.ExternalSourceHashes.Count > 0)
                {
                    writer.WriteStartObject("externalSourceHashes");
                    foreach (var kv in entry.ExternalSourceHashes.OrderBy(p => p.Key, Utf8OrdinalComparer))
                        writer.WriteString(kv.Key, kv.Value);
                    writer.WriteEndObject();
                }
                if (!string.IsNullOrEmpty(entry.ImportSettingsHash))
                    writer.WriteString("importSettingsHash", entry.ImportSettingsHash);
                writer.WriteEndObject();
            }
            writer.WriteEndArray();
            writer.WriteEndObject();
        }

        // 强制规范化为纯 LF (\n) + 末尾换行，确保 Windows 与 POSIX、C# 与 Python 字节级 100% 一致。
        var raw = buffer.WrittenSpan;
        int crCount = 0;
        for (int i = 0; i < raw.Length; ++i)
        {
            if (raw[i] == (byte)'\r') crCount++;
        }
        byte[] result = new byte[raw.Length - crCount + 1];
        int dst = 0;
        for (int i = 0; i < raw.Length; ++i)
        {
            byte b = raw[i];
            if (b != (byte)'\r') result[dst++] = b;
        }
        result[dst] = (byte)'\n';
        return result;
    }

    public static IReadOnlyList<AssetArtifactEntry> SortEntries(IEnumerable<AssetArtifactEntry> entries)
    {
        if (entries == null) return Array.Empty<AssetArtifactEntry>();
        return entries
            .OrderBy(e => e?.ProductPath ?? string.Empty, Utf8OrdinalComparer)
            .ToArray();
    }

    /// <summary>完整校验：字段合法性、类型所有权白名单、重复/冲突、重解析点与 <c>.meta</c> GUID 冲突。</summary>
    public static void ValidateAll(IReadOnlyList<AssetArtifactEntry> entries, string projectRoot = null)
    {
        if (entries == null || entries.Count == 0) return;

        string fullRoot = null;
        if (!string.IsNullOrWhiteSpace(projectRoot))
        {
            fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot));
            if (AssetArtifactPaths.HasReparsePointBelow(fullRoot, null))
                throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ReparsePoint, $"工程根为链接目录：{fullRoot}");
        }

        var policyOverrides = fullRoot != null
            ? AssetArtifactPaths.LoadProjectIdentityPolicyOverrides(fullRoot)
            : new Dictionary<string, AssetIdentityPolicy>(StringComparer.OrdinalIgnoreCase);

        var reimporterById = new Dictionary<string, ISourceAssetReimporter>(StringComparer.Ordinal);
        var reimporterProductExts = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var reimporter in AssetTypeCapabilities.ReimporterSnapshot())
        {
            if (reimporter == null) continue;
            if (!string.IsNullOrWhiteSpace(reimporter.ImporterId))
                reimporterById[reimporter.ImporterId] = reimporter;
            if (!string.IsNullOrWhiteSpace(reimporter.ProductExtension))
                reimporterProductExts.Add(reimporter.ProductExtension.Trim().ToLowerInvariant());
            if (reimporter.AdditionalProductExtensions != null)
            {
                foreach (string extraExt in reimporter.AdditionalProductExtensions)
                    if (!string.IsNullOrWhiteSpace(extraExt))
                        reimporterProductExts.Add(extraExt.Trim().ToLowerInvariant());
            }
        }

        var guidToProductSha = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var e in entries)
        {
            if (e != null && !string.IsNullOrEmpty(e.AssetGuid) && !string.IsNullOrEmpty(e.ProductSha256))
                guidToProductSha.TryAdd(e.AssetGuid, e.ProductSha256);
        }

        var seenProducts = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        var seenSourceSubKeys = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        var seenGuids = new Dictionary<string, (string Product, string Source, int Index)>(StringComparer.OrdinalIgnoreCase);

        for (int i = 0; i < entries.Count; ++i)
        {
            var entry = entries[i];
            if (entry == null)
                throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"entries[{i}] 为空");

            ValidateEntry(entry, i, fullRoot, policyOverrides, reimporterById, reimporterProductExts, guidToProductSha);

            if (seenProducts.TryGetValue(entry.ProductPath, out int dupProduct))
                throw new AssetArtifactManifestException(
                    AssetArtifactErrorCodes.DuplicatePath,
                    $"productPath 重复（大小写不敏感）：entries[{dupProduct}] 与 entries[{i}] 均为 {entry.ProductPath}");
            seenProducts[entry.ProductPath] = i;

            string compositeKey = $"{entry.SourcePath}\0{entry.SubAssetKey ?? string.Empty}";
            if (seenSourceSubKeys.TryGetValue(compositeKey, out int dupSource))
                throw new AssetArtifactManifestException(
                    AssetArtifactErrorCodes.DuplicatePath,
                    string.IsNullOrEmpty(entry.SubAssetKey)
                        ? $"sourcePath 重复（大小写不敏感）：entries[{dupSource}] 与 entries[{i}] 均为 {entry.SourcePath}"
                        : $"(sourcePath, subAssetKey) 重复（大小写不敏感）：entries[{dupSource}] 与 entries[{i}] 均为 ({entry.SourcePath}, {entry.SubAssetKey})");
            seenSourceSubKeys[compositeKey] = i;

            if (seenGuids.TryGetValue(entry.AssetGuid, out var prev))
            {
                if (!string.Equals(prev.Product, entry.ProductPath, StringComparison.OrdinalIgnoreCase) ||
                    !string.Equals(prev.Source, entry.SourcePath, StringComparison.OrdinalIgnoreCase))
                    throw new AssetArtifactManifestException(
                        AssetArtifactErrorCodes.DuplicateGuid,
                        $"同一 assetGuid {entry.AssetGuid} 指向多个无关资产：entries[{prev.Index}]（{prev.Product}）与 entries[{i}]（{entry.ProductPath}）");
            }
            else
            {
                seenGuids[entry.AssetGuid] = (entry.ProductPath, entry.SourcePath, i);
            }
        }
    }

    private static void ValidateEntry(
        AssetArtifactEntry entry,
        int index,
        string fullRoot,
        Dictionary<string, AssetIdentityPolicy> policyOverrides,
        Dictionary<string, ISourceAssetReimporter> reimporterById,
        HashSet<string> reimporterProductExts,
        Dictionary<string, string> guidToProductSha)
    {
        string prefix = $"entries[{index}]";

        if (!AssetArtifactPaths.IsCanonicalGuid(entry.AssetGuid, out _))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.assetGuid 必须为规范小写 UUID：{entry.AssetGuid}");

        if (!AssetArtifactPaths.IsSafeRelativeAssetPath(entry.ProductPath, out string productErr))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.PathUnsafe, $"{prefix}.productPath 非法（{productErr}）：{entry.ProductPath}");
        if (!AssetArtifactPaths.IsSafeRelativeAssetPath(entry.SourcePath, out string sourceErr))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.PathUnsafe, $"{prefix}.sourcePath 非法（{sourceErr}）：{entry.SourcePath}");

        if (string.IsNullOrWhiteSpace(entry.ImporterId) || entry.ImporterId.Length > 128 ||
            entry.ImporterId.Any(ch => ch < 0x20 || ch == 0x7F || ch == '|' || char.IsWhiteSpace(ch)))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.importerId 非法（不可含空白、控制符或 '|'）：{entry.ImporterId}");
        if (entry.ImporterVersion < 1)
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.importerVersion 必须 >= 1：{entry.ImporterVersion}");
        if (!AssetArtifactPaths.IsValidPlatformKey(entry.Platform))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.platform 非法（^[a-z0-9_-]{{1,32}}$）：{entry.Platform}");

        if (!AssetArtifactPaths.IsValidSha256Hex(entry.SourceSha256))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.sourceSha256 必须为 64 位小写十六进制");
        if (!string.IsNullOrEmpty(entry.MetaSha256) && !AssetArtifactPaths.IsValidSha256Hex(entry.MetaSha256))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.metaSha256 必须为空或 64 位小写十六进制");
        if (!AssetArtifactPaths.IsValidSha256Hex(entry.ProductSha256))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.productSha256 必须为 64 位小写十六进制");
        if (!AssetArtifactPaths.IsValidSha256Hex(entry.ImportHash))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.importHash 必须为 64 位小写十六进制");
        if (entry.ProductSizeBytes < 0)
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.productSizeBytes 不能为负：{entry.ProductSizeBytes}");
        if (!string.IsNullOrEmpty(entry.ImportSettingsHash) && !AssetArtifactPaths.IsValidSha256Hex(entry.ImportSettingsHash))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.importSettingsHash 必须为空或 64 位小写十六进制");
        if (!string.IsNullOrEmpty(entry.SubAssetKey) && entry.SubAssetKey.Any(ch => ch < 0x20 || ch == 0x7F || ch == '|'))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.subAssetKey 含非法字符");
        if (!string.IsNullOrEmpty(entry.Role) && entry.Role != "primary" && entry.Role != "sub")
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.role 必须为 'primary' 或 'sub'：{entry.Role}");

        Dictionary<string, string> resolvedDeps = null;
        if (entry.DependencyGuids != null && entry.DependencyGuids.Count > 0)
        {
            resolvedDeps = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (string dg in entry.DependencyGuids)
            {
                if (!AssetArtifactPaths.IsCanonicalGuid(dg, out _))
                    throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.dependencyGuids 含非法 GUID：{dg}");
                string targetSha = guidToProductSha != null && guidToProductSha.TryGetValue(dg, out string sha) ? sha : string.Empty;
                resolvedDeps[dg] = targetSha;
            }
        }
        if (entry.ExternalSourceHashes != null && entry.ExternalSourceHashes.Count > 0)
        {
            foreach (var kv in entry.ExternalSourceHashes)
            {
                if (!AssetArtifactPaths.IsSafeRelativeAssetPath(kv.Key, out string depErr))
                    throw new AssetArtifactManifestException(AssetArtifactErrorCodes.PathUnsafe, $"{prefix}.externalSourceHashes 路径非法（{depErr}）：{kv.Key}");
                if (!AssetArtifactPaths.IsValidSha256Hex(kv.Value))
                    throw new AssetArtifactManifestException(AssetArtifactErrorCodes.ManifestInvalid, $"{prefix}.externalSourceHashes['{kv.Key}'] 必须为 64 位小写十六进制");
            }
        }

        string expectedImportHash = ComputeExtendedImportHash(
            entry.ImporterId, entry.ImporterVersion, entry.Platform, entry.SourceSha256, entry.MetaSha256,
            entry.SubAssetKey, entry.ImportSettingsHash, entry.ExternalSourceHashes, resolvedDeps);
        if (!string.Equals(expectedImportHash, entry.ImportHash, StringComparison.Ordinal))
            throw new AssetArtifactManifestException(
                AssetArtifactErrorCodes.ImportHashMismatch,
                $"{prefix}.importHash 与确定性重算不一致（期望 {expectedImportHash}，实际 {entry.ImportHash}）");

        // ---- 类型所有权白名单（禁止原生资产被水合覆写） ----
        string productExt = Path.GetExtension(entry.ProductPath).ToLowerInvariant();
        if (string.IsNullOrEmpty(productExt))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.Ownership, $"{prefix}.productPath 缺少后缀：{entry.ProductPath}");
        if (ForbiddenArtifactExtensions.Contains(productExt))
            throw new AssetArtifactManifestException(
                AssetArtifactErrorCodes.Ownership,
                $"{prefix}.productPath 后缀 {productExt} 属于引擎原生资产/代码/元数据，严禁成为导入产物或水合目标：{entry.ProductPath}");

        bool allowedProductExt =
            BuiltinImportedProductExtensions.Contains(productExt) ||
            reimporterProductExts.Contains(productExt) ||
            (policyOverrides.TryGetValue(productExt, out var overridePolicy) &&
             overridePolicy.Storage == AssetIdentityStorageMode.None &&
             overridePolicy.TargetRoot == AssetTargetRoot.RuntimeAssets);
        if (!allowedProductExt)
            throw new AssetArtifactManifestException(
                AssetArtifactErrorCodes.Ownership,
                $"{prefix}.productPath 后缀 {productExt} 不属于受允许的机器导入产物：{entry.ProductPath}");

        if (AssetArtifactPaths.TryResolvePolicyForManifest(entry.ProductPath, policyOverrides, out var productPolicy) &&
            (productPolicy.Storage != AssetIdentityStorageMode.None || productPolicy.TargetRoot != AssetTargetRoot.RuntimeAssets))
            throw new AssetArtifactManifestException(
                AssetArtifactErrorCodes.Ownership,
                $"{prefix}.productPath 必须为 RuntimeAssets 机器产物策略（当前 {productPolicy.Storage}/{productPolicy.TargetRoot}）：{entry.ProductPath}");

        string sourceExt = Path.GetExtension(entry.SourcePath).ToLowerInvariant();
        if (string.IsNullOrEmpty(sourceExt))
            throw new AssetArtifactManifestException(AssetArtifactErrorCodes.Ownership, $"{prefix}.sourcePath 缺少后缀：{entry.SourcePath}");
        if (ForbiddenSourceExtensions.Contains(sourceExt))
            throw new AssetArtifactManifestException(
                AssetArtifactErrorCodes.Ownership,
                $"{prefix}.sourcePath 后缀 {sourceExt} 不允许作为导入源素材：{entry.SourcePath}");
        bool hasExplicitSourcePolicy = AssetArtifactPaths.TryResolvePolicyForManifest(entry.SourcePath, policyOverrides, out var sourcePolicy);
        bool declaredByRegisteredImporter = reimporterById.TryGetValue(entry.ImporterId, out var declaredImp) &&
            declaredImp.SourceExtensions != null &&
            declaredImp.SourceExtensions.Any(e => string.Equals(e?.Trim(), sourceExt, StringComparison.OrdinalIgnoreCase));
        if (hasExplicitSourcePolicy)
        {
            if (sourcePolicy.TargetRoot != AssetTargetRoot.SourceFiles)
                throw new AssetArtifactManifestException(
                    AssetArtifactErrorCodes.Ownership,
                    $"{prefix}.sourcePath 必须归属 CAResources 源根：{entry.SourcePath}");
        }
        else if (!declaredByRegisteredImporter)
        {
            throw new AssetArtifactManifestException(
                AssetArtifactErrorCodes.Ownership,
                $"{prefix}.sourcePath 必须归属 CAResources 源根：{entry.SourcePath}");
        }

        // 已加载对应 importerId 的单产物导入器时，核对产物映射一致（1:N 多产物由 subAssetKey 决定子路径）。
        if (string.IsNullOrEmpty(entry.SubAssetKey) && reimporterById.TryGetValue(entry.ImporterId, out var reimporter))
        {
            string expectedProduct;
            try
            {
                expectedProduct = reimporter.GetProductRelativePath(entry.SourcePath)?.Replace('\\', '/');
            }
            catch (Exception ex)
            {
                throw new AssetArtifactManifestException(
                    AssetArtifactErrorCodes.ManifestInvalid,
                    $"{prefix} 导入器 {entry.ImporterId} 无法解析产物路径（{entry.SourcePath}）：{ex.Message}");
            }
            if (!string.Equals(expectedProduct, entry.ProductPath, StringComparison.OrdinalIgnoreCase))
                throw new AssetArtifactManifestException(
                    AssetArtifactErrorCodes.ManifestInvalid,
                    $"{prefix}.productPath 与导入器 {entry.ImporterId} 映射不一致（期望 {expectedProduct}，实际 {entry.ProductPath}）");
        }

        if (fullRoot == null) return;

        // ---- 重解析点 / 符号链接守卫 ----
        if (AssetArtifactPaths.HasReparsePointBelow(fullRoot, $"{ContentRootName}/{entry.SourcePath}"))
            throw new AssetArtifactManifestException(
                AssetArtifactErrorCodes.ReparsePoint,
                $"{prefix}.sourcePath 路径链含符号链接/重解析点：CAResources/{entry.SourcePath}");
        if (AssetArtifactPaths.HasReparsePointBelow(fullRoot, $"{AssetRootName}/{entry.ProductPath}"))
            throw new AssetArtifactManifestException(
                AssetArtifactErrorCodes.ReparsePoint,
                $"{prefix}.productPath 路径链含符号链接/重解析点：CAAssets/{entry.ProductPath}");

        // ---- 与本地 .meta GUID 权威规则：1:1 比对 meta.guid，1:N 比对 meta.subAssets[subAssetKey] ----
        string metaFull = Path.Combine(
            fullRoot,
            ContentRootName,
            entry.SourcePath.Replace('/', Path.DirectorySeparatorChar)) + AssetMeta.MetaExtension;
        if (File.Exists(metaFull))
        {
            if (AssetArtifactPaths.IsReparsePoint(metaFull))
                throw new AssetArtifactManifestException(
                    AssetArtifactErrorCodes.ReparsePoint,
                    $"{prefix} 的 CAResources/{entry.SourcePath}.meta 为符号链接/重解析点");
            if (!AssetMeta.TryReadSidecarMeta(metaFull, out var metaData, out string metaErr))
                throw new AssetArtifactManifestException(
                    AssetArtifactErrorCodes.GuidMismatch,
                    $"{prefix} 的 CAResources/{entry.SourcePath}.meta 无法读取（{metaErr}），与清单 {entry.AssetGuid} 冲突");
            if (string.IsNullOrEmpty(entry.SubAssetKey))
            {
                if (!string.Equals(metaData.Guid, entry.AssetGuid, StringComparison.OrdinalIgnoreCase))
                    throw new AssetArtifactManifestException(
                        AssetArtifactErrorCodes.GuidMismatch,
                        $"{prefix}.assetGuid={entry.AssetGuid} 与 CAResources/{entry.SourcePath}.meta 的 guid={metaData.Guid} 冲突（默认拒绝覆写）");
            }
            else if (metaData.SubAssets.TryGetValue(entry.SubAssetKey, out string expectedSubGuid))
            {
                if (!string.Equals(expectedSubGuid, entry.AssetGuid, StringComparison.OrdinalIgnoreCase))
                    throw new AssetArtifactManifestException(
                        AssetArtifactErrorCodes.GuidMismatch,
                        $"{prefix}.assetGuid={entry.AssetGuid} 与 CAResources/{entry.SourcePath}.meta 的 subAssets['{entry.SubAssetKey}']={expectedSubGuid} 冲突（默认拒绝覆写）");
            }
        }
    }
}

/// <summary>清单/缓存共用的路径、哈希与重解析点安全辅助（与 Python <c>asset_artifact_manifest.py</c> 规则一致）。</summary>
internal static class AssetArtifactPaths
{
    internal static readonly char[] InvalidSegmentChars =
        Path.GetInvalidFileNameChars()
            .Concat(new[] { ':', '*', '?', '"', '<', '>', '|', '\u007f' })
            .Distinct()
            .ToArray();

    internal static bool IsValidSha256Hex(string raw) =>
        raw != null && raw.Length == 64 && raw.All(c => (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));

    internal static bool IsValidPlatformKey(string raw)
    {
        if (string.IsNullOrEmpty(raw) || raw.Length > 32) return false;
        foreach (char c in raw)
        {
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
                return false;
        }
        return true;
    }

    /// <summary>规范小写 UUID（缓存键/服务端路由要求）。</summary>
    internal static bool IsCanonicalGuid(string raw, out string normalized)
    {
        normalized = null;
        if (!AssetMeta.TryNormalizeGuid(raw, out string norm)) return false;
        if (!string.Equals(norm, raw, StringComparison.Ordinal)) return false;
        normalized = norm;
        return true;
    }

    internal static bool IsSafeRelativeAssetPath(string path, out string error)
    {
        error = null;
        if (string.IsNullOrEmpty(path))
        {
            error = "相对路径为空";
            return false;
        }
        if (path.Trim() != path)
        {
            error = "含首尾空白";
            return false;
        }
        if (path.Any(ch => ch < 0x20 || ch == 0x7F))
        {
            error = "含控制字符";
            return false;
        }
        if (path.IndexOf('\\') >= 0)
        {
            error = "必须使用正斜杠";
            return false;
        }
        if (path[0] == '/' || path.IndexOf(':') >= 0 || Path.IsPathRooted(path))
        {
            error = "不能为绝对路径或含盘符";
            return false;
        }
        if (path[path.Length - 1] == '/' || path.Contains("//", StringComparison.Ordinal))
        {
            error = "含空段";
            return false;
        }
        foreach (string segment in path.Split('/'))
        {
            if (segment.Length == 0 || segment == "." || segment == "..")
            {
                error = $"含非法段 '{segment}'";
                return false;
            }
            if (segment[segment.Length - 1] == '.' || segment[segment.Length - 1] == ' ')
            {
                error = $"段 '{segment}' 不能以点或空格结尾";
                return false;
            }
            if (segment.IndexOfAny(InvalidSegmentChars) >= 0)
            {
                error = $"段 '{segment}' 含非法字符";
                return false;
            }
            if (segment.Equals("obj", StringComparison.OrdinalIgnoreCase) ||
                segment.Equals("bin", StringComparison.OrdinalIgnoreCase) ||
                segment.Equals(".cascaded", StringComparison.OrdinalIgnoreCase) ||
                segment.Equals("CAAssets.shader-manifests", StringComparison.OrdinalIgnoreCase) ||
                segment.EndsWith(".shlib", StringComparison.OrdinalIgnoreCase))
            {
                error = $"含受限段 '{segment}'";
                return false;
            }
            if (segment.EndsWith(AssetMeta.MetaExtension, StringComparison.OrdinalIgnoreCase))
            {
                error = $"不允许引用 .meta 路径段 '{segment}'";
                return false;
            }
        }
        return true;
    }

    internal static bool IsReparsePoint(string path)
    {
        try
        {
            if (!File.Exists(path) && !Directory.Exists(path)) return false;
            return (File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0;
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is ArgumentException)
        {
            return false;
        }
    }

    /// <summary>检查绝对路径从盘符根到叶子的每一级是否存在重解析点（供缓存根安全校验）。</summary>
    internal static bool HasReparsePointInPath(string fullPath)
    {
        if (string.IsNullOrWhiteSpace(fullPath)) return false;
        try
        {
            string normalized = Path.GetFullPath(fullPath);
            string root = Path.GetPathRoot(normalized) ?? string.Empty;
            if (!string.IsNullOrEmpty(root) && IsReparsePoint(root)) return true;
            string rest = normalized.Length > root.Length ? normalized[root.Length..] : string.Empty;
            string current = root;
            foreach (string segment in rest.Split(
                         new[] { Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar },
                         StringSplitOptions.RemoveEmptyEntries))
            {
                current = Path.Combine(current, segment);
                if (IsReparsePoint(current)) return true;
            }
        }
        catch (Exception)
        {
            return false;
        }
        return false;
    }

    /// <summary>检查 <paramref name="rootFull"/> 自身及其下 <paramref name="relativePath"/>（正斜杠，可空）逐级是否存在重解析点。</summary>
    internal static bool HasReparsePointBelow(string rootFull, string relativePath)
    {
        if (string.IsNullOrWhiteSpace(rootFull)) return false;
        string current = Path.TrimEndingDirectorySeparator(rootFull);
        if (IsReparsePoint(current)) return true;
        if (string.IsNullOrEmpty(relativePath)) return false;
        foreach (string segment in relativePath.Split('/', StringSplitOptions.RemoveEmptyEntries))
        {
            current = Path.Combine(current, segment);
            if (IsReparsePoint(current)) return true;
        }
        return false;
    }

    internal static bool IsInsideOrEqual(string candidateFull, string directoryFull)
    {
        string cand = Path.TrimEndingDirectorySeparator(Path.GetFullPath(candidateFull));
        string dir = Path.TrimEndingDirectorySeparator(Path.GetFullPath(directoryFull));
        var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        if (string.Equals(cand, dir, cmp)) return true;
        return cand.StartsWith(dir + Path.DirectorySeparatorChar, cmp);
    }

    internal static bool TryResolvePolicyForManifest(
        string relativePath,
        Dictionary<string, AssetIdentityPolicy> overrides,
        out AssetIdentityPolicy policy)
    {
        if (AssetTypeCapabilities.TryResolvePolicy(relativePath, out policy))
            return true;
        string ext = Path.GetExtension(relativePath)?.ToLowerInvariant();
        if (!string.IsNullOrEmpty(ext) && overrides != null && overrides.TryGetValue(ext, out policy))
            return true;
        policy = null;
        return false;
    }

    /// <summary>从 <c>EditorProject.json</c> 读取自定义 <c>assetIdentityPolicies</c>（与 Python 规则一致；内置策略优先）。</summary>
    internal static Dictionary<string, AssetIdentityPolicy> LoadProjectIdentityPolicyOverrides(string projectRoot)
    {
        var result = new Dictionary<string, AssetIdentityPolicy>(StringComparer.OrdinalIgnoreCase);
        if (string.IsNullOrWhiteSpace(projectRoot)) return result;
        string manifestPath = Path.Combine(projectRoot, "EditorProject.json");
        if (!File.Exists(manifestPath)) return result;
        try
        {
            using var doc = JsonDocument.Parse(File.ReadAllText(manifestPath, Encoding.UTF8));
            if (doc.RootElement.ValueKind != JsonValueKind.Object) return result;
            if (!doc.RootElement.TryGetProperty("assetIdentityPolicies", out var list) ||
                list.ValueKind != JsonValueKind.Array)
                return result;
            foreach (var item in list.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.Object) continue;
                if (!item.TryGetProperty("extension", out var extEl) || extEl.ValueKind != JsonValueKind.String) continue;
                if (!item.TryGetProperty("storage", out var storageEl) || storageEl.ValueKind != JsonValueKind.String) continue;
                if (!item.TryGetProperty("targetRoot", out var rootEl) || rootEl.ValueKind != JsonValueKind.String) continue;

                string ext = (extEl.GetString() ?? string.Empty).Trim().ToLowerInvariant();
                string storage = storageEl.GetString();
                string targetRoot = rootEl.GetString();
                if (!ext.StartsWith('.') || ext.Length < 2 || ext == AssetMeta.MetaExtension) continue;

                AssetIdentityStorageMode? mode = storage switch
                {
                    "none" => AssetIdentityStorageMode.None,
                    "embeddedHeader" => AssetIdentityStorageMode.EmbeddedHeader,
                    "sidecarMeta" => AssetIdentityStorageMode.SidecarMeta,
                    _ => null,
                };
                AssetTargetRoot? root = targetRoot switch
                {
                    "assets" => AssetTargetRoot.RuntimeAssets,
                    "source" => AssetTargetRoot.SourceFiles,
                    _ => null,
                };
                if (mode == null || root == null) continue;
                if (mode == AssetIdentityStorageMode.SidecarMeta && root != AssetTargetRoot.SourceFiles) continue;
                if (mode == AssetIdentityStorageMode.EmbeddedHeader && root != AssetTargetRoot.RuntimeAssets) continue;

                // 内置策略优先，不被自定义覆盖（与 Python / AssetTypeCapabilities 一致）。
                if (AssetTypeCapabilities.TryResolvePolicy("x" + ext, out _)) continue;
                if (result.TryGetValue(ext, out var existing) &&
                    (existing.Storage != mode.Value || existing.TargetRoot != root.Value))
                    continue;
                result[ext] = new AssetIdentityPolicy(ext, mode.Value, root.Value);
            }
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is JsonException)
        {
            // EditorProject.json 自身的结构错误由 check_assets / 编辑器装载诊断；此处仅忽略自定义策略。
        }
        return result;
    }
}
