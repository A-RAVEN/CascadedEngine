using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace Scripting.Managed.Assets;

/// <summary>
/// 产物缓存键（ASSET-06 D3）：<c>(platform, assetGuid, importHash)</c>。
/// 白名单：<c>platform</c> = <c>^[a-z0-9_-]{1,32}$</c>、<c>assetGuid</c> = 规范小写 UUID、
/// <c>importHash</c> = 64 位小写十六进制。任何后端在读写前 MUST 先通过 <see cref="IsValid"/> 校验。
/// </summary>
public sealed record ArtifactCacheKey(string Platform, string AssetGuid, string ImportHash)
{
    public bool IsValid() => TryValidate(out _);

    public bool TryValidate(out string error)
    {
        if (!AssetArtifactPaths.IsValidPlatformKey(Platform))
        {
            error = $"非法 platform 键（^[a-z0-9_-]{{1,32}}$）：{Platform}";
            return false;
        }
        if (!AssetArtifactPaths.IsCanonicalGuid(AssetGuid, out _))
        {
            error = $"非法 assetGuid（规范小写 UUID）：{AssetGuid}";
            return false;
        }
        if (!AssetArtifactPaths.IsValidSha256Hex(ImportHash))
        {
            error = $"非法 importHash（64 位小写十六进制）：{ImportHash}";
            return false;
        }
        error = null;
        return true;
    }

    /// <summary>缓存对象相对路径：<c>&lt;platform&gt;/&lt;assetGuid&gt;/&lt;importHash&gt;</c>。</summary>
    public string RelativePath => $"{Platform}/{AssetGuid}/{ImportHash}";

    internal void ValidateOrThrow()
    {
        if (!TryValidate(out string error))
            throw new ArgumentException(error, nameof(ArtifactCacheKey));
    }
}

public enum ArtifactCacheFetchStatus
{
    Hit = 0,
    Miss = 1,
    IntegrityMismatch = 2,
    Unavailable = 3,
}

/// <summary>一次拉取的结果（<see cref="Status"/> + 脱敏诊断 + 实际验签读数）。</summary>
public sealed record ArtifactCacheFetchResult(
    ArtifactCacheFetchStatus Status,
    string BackendId = null,
    string Diagnostic = null,
    string Sha256 = null,
    long BytesWritten = 0)
{
    public bool IsHit => Status == ArtifactCacheFetchStatus.Hit;
}

/// <summary>
/// 可插拔产物缓存后端契约（ASSET-06 D3）。
/// - <see cref="TryFetchToFile"/> 必须持有清单可信的 <c>expectedProductSha256</c> 与 <c>expectedSizeBytes</c>，
///   先写同目录临时文件、流式核验 SHA-256 与字节数一致后才原子替换目标；任一不符删除临时文件并返回
///   <see cref="ArtifactCacheFetchStatus.IntegrityMismatch"/>，目标文件零污染；
/// - 实现不得记录明文凭据；HTTP 后端禁止自动跟随重定向。
/// </summary>
public interface IArtifactCacheBackend : IDisposable
{
    string BackendId { get; }
    bool IsReadOnly { get; }
    bool Exists(ArtifactCacheKey key, CancellationToken ct);
    ArtifactCacheFetchResult TryFetchToFile(
        ArtifactCacheKey key,
        string destinationFullPath,
        string expectedProductSha256,
        long expectedSizeBytes,
        CancellationToken ct);
    bool TryPutFromFile(
        ArtifactCacheKey key,
        string sourceProductFullPath,
        string productSha256,
        CancellationToken ct,
        out string diagnostic);
}

public sealed class ArtifactCacheConfigException : Exception
{
    public string Code { get; }

    public ArtifactCacheConfigException(string code, string message) : base(message)
    {
        Code = string.IsNullOrWhiteSpace(code) ? AssetArtifactErrorCodes.CacheConfigInvalid : code;
    }
}

/// <summary>
/// 产物缓存统一配置（ASSET-06 D3）：
/// 优先级 <c>CASCADED_ARTIFACT_CACHE_DISABLE=1</c>（关闭远程/共享缓存）&gt; 环境变量覆盖
/// （<c>CASCADED_ARTIFACT_CACHE_DIR</c> / <c>CASCADED_ARTIFACT_CACHE_URL</c> / <c>CASCADED_ARTIFACT_CACHE_READONLY</c>）
/// &gt; <c>EditorProject.json</c> 可选 <c>artifactCache</c> 段 &gt; 默认（仅本地 <c>&lt;project&gt;/.cascaded/ddc</c>）。
/// 字段白名单与 <c>Tools/asset_artifact_manifest.py</c> 逐字对齐：
/// <c>localDir</c>/<c>remoteDir</c>/<c>remoteUrl</c>/<c>readOnly</c>/<c>push</c>/<c>authTokenEnvVar</c>（未知非凭据键宽容忽略）。
/// 安全红线：拒绝明文凭据键（<c>token</c>/<c>authToken</c>/<c>apiKey</c>/<c>secret</c>/<c>password</c>/<c>authorization</c>）、
/// 拒绝 <c>localDir</c> 非工程相对路径或落出 <c>&lt;project&gt;/.cascaded/</c>（绝对路径/逃逸）、
/// 拒绝任何缓存目录落在 <c>CAResources/</c>、<c>CAAssets/</c>、受限目录（<c>obj</c>/<c>bin</c>/<c>CAAssets.shader-manifests</c>/*.shlib）或只读 Engine SDK 内。
/// </summary>
public sealed class ArtifactCacheConfig
{
    public const string EnvDisable = "CASCADED_ARTIFACT_CACHE_DISABLE";
    public const string EnvDir = "CASCADED_ARTIFACT_CACHE_DIR";
    public const string EnvUrl = "CASCADED_ARTIFACT_CACHE_URL";
    public const string EnvReadOnly = "CASCADED_ARTIFACT_CACHE_READONLY";
    public const string DefaultLocalRelativeDir = ".cascaded/ddc";

    private const string InsecureCode = AssetArtifactErrorCodes.InsecureCacheConfig;
    private const string ConfigCode = AssetArtifactErrorCodes.CacheConfigInvalid;

    public string ProjectRoot { get; init; }
    public bool Disabled { get; init; }
    public string LocalDir { get; init; }
    public string RemoteDir { get; init; }
    public string RemoteUrl { get; init; }
    public bool ReadOnly { get; init; }
    /// <summary>显式推送开关：默认取 <c>EditorProject.json artifactCache.push</c>，CLI（如 <c>--push-cache</c>）可用 <see cref="WithPush"/> 覆盖。</summary>
    public bool Push { get; init; }
    public string AuthTokenEnvVar { get; init; }

    public bool HasRemote => !string.IsNullOrEmpty(RemoteUrl) || !string.IsNullOrEmpty(RemoteDir);

    /// <summary>返回覆盖 <see cref="Push"/> 的副本（不修改实例，供 CLI 开关使用）。</summary>
    public ArtifactCacheConfig WithPush(bool push) => new ArtifactCacheConfig
    {
        ProjectRoot = ProjectRoot,
        Disabled = Disabled,
        LocalDir = LocalDir,
        RemoteDir = RemoteDir,
        RemoteUrl = RemoteUrl,
        ReadOnly = ReadOnly,
        Push = push,
        AuthTokenEnvVar = AuthTokenEnvVar,
    };

    public static string DefaultLocalDir(string projectRoot) =>
        Path.Combine(Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot)), ".cascaded", "ddc");

    public static ArtifactCacheConfig Load(string projectRoot, Func<string, string> env = null)
    {
        if (!TryLoad(projectRoot, out var config, out string code, out string message, env))
            throw new ArtifactCacheConfigException(code, message);
        return config;
    }

    public static bool TryLoad(
        string projectRoot,
        out ArtifactCacheConfig config,
        out string errorCode,
        out string errorMessage,
        Func<string, string> env = null)
    {
        config = null;
        errorCode = null;
        errorMessage = null;
        env ??= Environment.GetEnvironmentVariable;

        if (string.IsNullOrWhiteSpace(projectRoot))
        {
            errorCode = InsecureCode;
            errorMessage = "工程根不能为空";
            return false;
        }

        string fullRoot;
        try
        {
            fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot));
        }
        catch (Exception ex)
        {
            errorCode = InsecureCode;
            errorMessage = $"工程根非法（{projectRoot}）：{ex.Message}";
            return false;
        }

        try
        {
            var section = ReadProjectSection(fullRoot);

            string localDir = section?.LocalDir;
            string remoteDir = section?.RemoteDir;
            string remoteUrl = section?.RemoteUrl;
            bool readOnly = section?.ReadOnly ?? false;
            bool push = section?.Push ?? false;
            string tokenEnvVar = section?.AuthTokenEnvVar;

            bool disabled = string.Equals(env(EnvDisable)?.Trim(), "1", StringComparison.Ordinal);

            // localDir：环境变量（显式外部缓存根，允许绝对路径）> EditorProject.json（必须落 <project>/.cascaded/ 之内）> 默认。
            string envDir = env(EnvDir)?.Trim();
            string resolvedLocal;
            if (!string.IsNullOrEmpty(envDir))
                resolvedLocal = ValidateExplicitCacheDirectory(envDir, fullRoot, EnvDir);
            else if (string.IsNullOrEmpty(localDir))
                resolvedLocal = Path.Combine(fullRoot, ".cascaded", "ddc");
            else
                resolvedLocal = ValidateProjectLocalCacheDirectory(localDir, fullRoot, "artifactCache.localDir");

            string resolvedRemoteDir = string.IsNullOrEmpty(remoteDir)
                ? null
                : ValidateExplicitCacheDirectory(remoteDir, fullRoot, "artifactCache.remoteDir");

            string envUrl = env(EnvUrl)?.Trim();
            string effectiveUrl = !string.IsNullOrEmpty(envUrl) ? envUrl : remoteUrl;
            string urlLabel = !string.IsNullOrEmpty(envUrl) ? EnvUrl : "artifactCache.remoteUrl";
            string normalizedRemoteUrl = string.IsNullOrEmpty(effectiveUrl)
                ? null
                : ValidateRemoteUrl(effectiveUrl, urlLabel);

            string envReadOnly = env(EnvReadOnly)?.Trim();
            if (envReadOnly == "1") readOnly = true;
            else if (envReadOnly == "0") readOnly = false;

            if (!string.IsNullOrEmpty(tokenEnvVar) && !ArtifactCacheFiles.IsValidEnvVarName(tokenEnvVar))
                throw new ArtifactCacheConfigException(
                    InsecureCode,
                    $"artifactCache.authTokenEnvVar 必须是合法的环境变量名（禁止明文令牌）：{tokenEnvVar}");

            // DISABLE=1 关闭远程/共享缓存（本地 L1 仍可用，与 Tools/cascaded_project.py 一致）。
            if (disabled)
            {
                resolvedRemoteDir = null;
                normalizedRemoteUrl = null;
            }

            config = new ArtifactCacheConfig
            {
                ProjectRoot = fullRoot,
                Disabled = disabled,
                LocalDir = resolvedLocal,
                RemoteDir = resolvedRemoteDir,
                RemoteUrl = normalizedRemoteUrl,
                ReadOnly = readOnly,
                Push = push,
                AuthTokenEnvVar = string.IsNullOrEmpty(tokenEnvVar) ? null : tokenEnvVar,
            };
            return true;
        }
        catch (ArtifactCacheConfigException ex)
        {
            errorCode = ex.Code;
            errorMessage = ex.Message;
            return false;
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is JsonException)
        {
            errorCode = ConfigCode;
            errorMessage = $"读取产物缓存配置失败：{ex.Message}";
            return false;
        }
    }

    /// <summary>按当前配置构造后端链：L1 = 本地文件缓存；L2 = 共享目录与/或 HTTP 缓存（禁用时仅 L1）。</summary>
    public IArtifactCacheBackend CreateBackend()
    {
        string local = LocalDir;
        if (string.IsNullOrEmpty(local))
        {
            if (string.IsNullOrEmpty(ProjectRoot)) return null;
            local = DefaultLocalDir(ProjectRoot);
        }

        IArtifactCacheBackend l1 = new FileSystemArtifactCache(local, ReadOnly, "l1");
        IArtifactCacheBackend l2 = null;
        if (!string.IsNullOrEmpty(RemoteDir))
            l2 = new FileSystemArtifactCache(RemoteDir, ReadOnly, "shared");
        if (!string.IsNullOrEmpty(RemoteUrl))
        {
            var http = new HttpArtifactCache(RemoteUrl, AuthTokenEnvVar, ReadOnly, backendId: "http");
            l2 = l2 == null ? http : new CompositeArtifactCache(l2, http, "l2");
        }
        return l2 == null ? l1 : new CompositeArtifactCache(l1, l2);
    }

    private sealed class ProjectSection
    {
        internal string LocalDir;
        internal string RemoteDir;
        internal string RemoteUrl;
        internal string AuthTokenEnvVar;
        internal bool? ReadOnly;
        internal bool? Push;
    }

    private static ProjectSection ReadProjectSection(string projectRoot)
    {
        string manifestPath = Path.Combine(projectRoot, "EditorProject.json");
        if (!File.Exists(manifestPath)) return null;
        if (AssetArtifactPaths.HasReparsePointBelow(projectRoot, "EditorProject.json"))
            throw new ArtifactCacheConfigException(InsecureCode, $"EditorProject.json 为符号链接/重解析点：{manifestPath}");

        string text = File.ReadAllText(manifestPath, Encoding.UTF8);
        JsonDocument doc;
        try
        {
            doc = JsonDocument.Parse(text);
        }
        catch (JsonException ex)
        {
            throw new ArtifactCacheConfigException(ConfigCode, $"EditorProject.json 不是合法 JSON：{ex.Message}");
        }

        using (doc)
        {
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return null;

            // 重复 JSON 键（任意层级）与 Python parse_json_with_duplicates 同口径：报 E_ARTIFACT_CACHE_CONFIG。
            EnsureNoDuplicateJsonKeys(root, "EditorProject.json");

            JsonElement? section = null;
            int occurrences = 0;
            foreach (var prop in root.EnumerateObject())
            {
                if (!string.Equals(prop.Name, "artifactCache", StringComparison.Ordinal)) continue;
                occurrences++;
                section = prop.Value;
            }
            if (occurrences > 1)
                throw new ArtifactCacheConfigException(ConfigCode, "EditorProject.json 含重复键 'artifactCache'");
            if (section == null) return null;

            var element = section.Value;
            if (element.ValueKind != JsonValueKind.Object)
                throw new ArtifactCacheConfigException(ConfigCode, "EditorProject.json 'artifactCache' 必须为对象");

            EnsureNoPlaintextCredentialKeys(element, "artifactCache");

            var result = new ProjectSection();
            var seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (var prop in element.EnumerateObject())
            {
                if (!seen.Add(prop.Name))
                    throw new ArtifactCacheConfigException(ConfigCode, $"artifactCache 含重复键 '{prop.Name}'");
                switch (prop.Name)
                {
                    case "localDir":
                        result.LocalDir = RequireString(prop.Value, prop.Name);
                        break;
                    case "remoteDir":
                        result.RemoteDir = RequireString(prop.Value, prop.Name);
                        break;
                    case "remoteUrl":
                        result.RemoteUrl = RequireString(prop.Value, prop.Name);
                        break;
                    case "readOnly":
                        result.ReadOnly = RequireBool(prop.Value, prop.Name);
                        break;
                    case "push":
                        result.Push = RequireBool(prop.Value, prop.Name);
                        break;
                    case "authTokenEnvVar":
                        result.AuthTokenEnvVar = RequireString(prop.Value, prop.Name);
                        break;
                    default:
                        // 与 Python validate_artifact_cache_config 一致：未知非凭据键宽容忽略（前向兼容），
                        // 凭据类键已由 EnsureNoPlaintextCredentialKeys 先行拒绝。
                        break;
                }
            }
            return result;
        }
    }

    private static void EnsureNoDuplicateJsonKeys(JsonElement element, string path)
    {
        switch (element.ValueKind)
        {
            case JsonValueKind.Object:
                var seen = new HashSet<string>(StringComparer.Ordinal);
                foreach (var prop in element.EnumerateObject())
                {
                    if (!seen.Add(prop.Name))
                        throw new ArtifactCacheConfigException(
                            ConfigCode, $"{path} contains duplicate JSON key '{prop.Name}'");
                    EnsureNoDuplicateJsonKeys(prop.Value, path + "." + prop.Name);
                }
                break;
            case JsonValueKind.Array:
                int i = 0;
                foreach (var item in element.EnumerateArray())
                    EnsureNoDuplicateJsonKeys(item, $"{path}[{i++}]");
                break;
        }
    }

    private static void EnsureNoPlaintextCredentialKeys(JsonElement element, string path)
    {
        switch (element.ValueKind)
        {
            case JsonValueKind.Object:
                foreach (var prop in element.EnumerateObject())
                {
                    if (IsForbiddenCredentialKey(prop.Name))
                        throw new ArtifactCacheConfigException(
                            InsecureCode,
                            $"{path}.{prop.Name} 不允许以明文出现在工程配置中（请改用 authTokenEnvVar 间接引用环境变量）");
                    EnsureNoPlaintextCredentialKeys(prop.Value, $"{path}.{prop.Name}");
                }
                break;
            case JsonValueKind.Array:
                int i = 0;
                foreach (var item in element.EnumerateArray())
                    EnsureNoPlaintextCredentialKeys(item, $"{path}[{i++}]");
                break;
        }
    }

    internal static bool IsForbiddenCredentialKey(string key)
    {
        if (string.IsNullOrWhiteSpace(key)) return false;
        var sb = new StringBuilder(key.Length);
        foreach (char ch in key)
        {
            if (char.IsLetterOrDigit(ch)) sb.Append(char.ToLowerInvariant(ch));
        }
        string norm = sb.ToString();
        if (norm == "authtokenenvvar") return false;
        if (norm is "token" or "authtoken" or "apikey" or "secret" or "password" or "authorization"
            or "credential" or "credentials" or "bearer")
            return true;
        return norm.Contains("token") || norm.Contains("secret") || norm.Contains("password") || norm.Contains("apikey");
    }

    private static string RequireString(JsonElement value, string field)
    {
        if (value.ValueKind != JsonValueKind.String)
            throw new ArtifactCacheConfigException(ConfigCode, $"artifactCache.{field} 必须为字符串");
        return value.GetString() ?? string.Empty;
    }

    private static bool RequireBool(JsonElement value, string field)
    {
        if (value.ValueKind == JsonValueKind.True) return true;
        if (value.ValueKind == JsonValueKind.False) return false;
        throw new ArtifactCacheConfigException(ConfigCode, $"artifactCache.{field} 必须为布尔值");
    }

    /// <summary>
    /// <c>EditorProject.json artifactCache.localDir</c>：必须是工程相对路径且解析到 <c>&lt;project&gt;/.cascaded/</c> 之下
    /// （绝对路径、<c>..</c> 逃逸、工程根本身、<c>.cascaded</c> 自身与任何受限目录均拒）。
    /// </summary>
    private static string ValidateProjectLocalCacheDirectory(string raw, string projectRoot, string field)
    {
        if (string.IsNullOrWhiteSpace(raw))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 必须是非空字符串");
        if (raw.Any(ch => ch < 0x20))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 含控制字符");

        string value = raw.Trim();
        string normalizedProject = NormalizeDirectory(projectRoot, field, raw);
        if (Path.IsPathRooted(value))
            throw new ArtifactCacheConfigException(
                InsecureCode,
                $"{field}='{raw}' must be a project-relative path inside .cascaded/ (absolute paths escape the project root)");

        string candidate = ResolveCandidate(normalizedProject, value, field, raw);
        if (AssetArtifactPaths.HasReparsePointInPath(candidate))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 路径或祖先目录含符号链接/重解析点：{candidate}");

        string cascadedRoot = Path.Combine(normalizedProject, ".cascaded");
        if (!AssetArtifactPaths.IsInsideOrEqual(candidate, normalizedProject))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field}='{raw}' escapes the project root (resolved to '{candidate}')");
        if (!AssetArtifactPaths.IsInsideOrEqual(candidate, cascadedRoot) ||
            string.Equals(candidate, Path.TrimEndingDirectorySeparator(Path.GetFullPath(cascadedRoot)),
                OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
            throw new ArtifactCacheConfigException(
                InsecureCode, $"{field}='{raw}' must resolve inside <project>/.cascaded/ (resolved to '{candidate}')");

        EnsureCacheDirectoryAllowed(candidate, normalizedProject, field, raw);
        return candidate;
    }

    /// <summary>
    /// 显式缓存根（环境变量 <c>CASCADED_ARTIFACT_CACHE_DIR</c> / CLI <c>--cache-dir</c> / <c>remoteDir</c>）：
    /// 允许绝对外部目录，但仍拒落 <c>CAResources/</c>、<c>CAAssets/</c>、受限目录、工程根与 SDK。
    /// </summary>
    private static string ValidateExplicitCacheDirectory(string raw, string projectRoot, string field)
    {
        if (string.IsNullOrWhiteSpace(raw))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 必须是非空字符串");
        if (raw.Any(ch => ch < 0x20))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 含控制字符");

        string value = raw.Trim();
        string normalizedProject = NormalizeDirectory(projectRoot, field, raw);
        string candidate = ResolveCandidate(normalizedProject, value, field, raw);
        if (AssetArtifactPaths.HasReparsePointInPath(candidate))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 路径或祖先目录含符号链接/重解析点：{candidate}");

        EnsureCacheDirectoryAllowed(candidate, normalizedProject, field, raw);
        return candidate;
    }

    private static string NormalizeDirectory(string projectRoot, string field, string raw)
    {
        try
        {
            return Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot));
        }
        catch (Exception ex)
        {
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 工程根非法（{projectRoot}）：{ex.Message}");
        }
    }

    private static string ResolveCandidate(string normalizedProject, string value, string field, string raw)
    {
        try
        {
            bool isAbsolute = Path.IsPathRooted(value);
            return Path.TrimEndingDirectorySeparator(
                Path.GetFullPath(isAbsolute ? value : Path.Combine(normalizedProject, value)));
        }
        catch (Exception ex)
        {
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 路径非法（{raw}）：{ex.Message}");
        }
    }

    /// <summary>三端共享的受保护目录黑名单：工程根/祖先、<c>CAResources</c>/<c>CAAssets</c>、<c>obj</c>/<c>bin</c>、
    /// <c>CAAssets.shader-manifests</c>、任意 <c>*.shlib</c> 段与只读 Engine SDK。</summary>
    private static void EnsureCacheDirectoryAllowed(string candidate, string normalizedProject, string field, string raw)
    {
        if (AssetArtifactPaths.IsInsideOrEqual(normalizedProject, candidate))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 不能指向工程根自身或其祖先目录：{candidate}");

        foreach (string protectedRel in new[]
                 {
                     AssetArtifactManifest.ContentRootName, AssetArtifactManifest.AssetRootName,
                     "CAAssets.shader-manifests", "obj", "bin",
                 })
        {
            string protectedRoot = Path.Combine(normalizedProject, protectedRel);
            if (AssetArtifactPaths.IsInsideOrEqual(candidate, protectedRoot))
                throw new ArtifactCacheConfigException(InsecureCode, $"{field}='{raw}' 不允许落在 {protectedRel}/ 内：{candidate}");
        }

        foreach (string segment in candidate.Split(new[] { Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar }, StringSplitOptions.RemoveEmptyEntries))
        {
            if (segment.EndsWith(".shlib", StringComparison.OrdinalIgnoreCase))
                throw new ArtifactCacheConfigException(InsecureCode, $"{field}='{raw}' 不允许落在 *.shlib 目录内：{candidate}");
        }

        string sdkRoot = ResolveEngineSdkRoot();
        if (!string.IsNullOrEmpty(sdkRoot) && AssetArtifactPaths.IsInsideOrEqual(candidate, sdkRoot))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 不允许写入只读 Engine SDK（{sdkRoot}）：{candidate}");

        try
        {
            if (File.Exists(candidate))
                throw new ArtifactCacheConfigException(InsecureCode, $"{field} 指向已存在的文件而非目录：{candidate}");
        }
        catch (ArtifactCacheConfigException) { throw; }
        catch (Exception) { }
    }

    private static string ValidateRemoteUrl(string raw, string field = "remoteUrl")
    {
        string value = raw.Trim();
        if (!Uri.TryCreate(value, UriKind.Absolute, out var uri) ||
            (uri.Scheme != Uri.UriSchemeHttp && uri.Scheme != Uri.UriSchemeHttps))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 只允许 http:// 或 https://：{value}");
        if (!string.IsNullOrEmpty(uri.UserInfo))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 不允许内嵌明文凭据（user:pass@）");
        if (!string.IsNullOrEmpty(uri.Query) || !string.IsNullOrEmpty(uri.Fragment))
            throw new ArtifactCacheConfigException(InsecureCode, $"{field} 不允许携带 query/fragment（禁止以 URL 夹带凭据）");
        return value.TrimEnd('/');
    }

    internal static string ResolveEngineSdkRoot()
    {
        static bool IsSdkMarker(string dir) =>
            !string.IsNullOrEmpty(dir) && File.Exists(Path.Combine(dir, "sdk", "msbuild", "Cascaded.Game.props"));

        string envSdk = Environment.GetEnvironmentVariable("CASCADED_ENGINE_SDK");
        if (!string.IsNullOrWhiteSpace(envSdk))
        {
            try
            {
                string full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(envSdk.Trim()));
                if (IsSdkMarker(full)) return full;
                return full;
            }
            catch (Exception)
            {
            }
        }

        string asmDir = Path.GetDirectoryName(typeof(ArtifactCacheConfig).Assembly.Location);
        if (!string.IsNullOrEmpty(asmDir))
        {
            for (var dir = new DirectoryInfo(asmDir); dir != null; dir = dir.Parent)
                if (IsSdkMarker(dir.FullName)) return dir.FullName;
        }

        string procDir = !string.IsNullOrEmpty(Environment.ProcessPath)
            ? Path.GetDirectoryName(Environment.ProcessPath)
            : null;
        if (!string.IsNullOrEmpty(procDir))
        {
            for (var dir = new DirectoryInfo(procDir); dir != null; dir = dir.Parent)
                if (IsSdkMarker(dir.FullName)) return dir.FullName;
        }
        return null;
    }
}

/// <summary>
/// 文件系统产物缓存（共享目录 / 本地 L1）：对象布局与 HTTP 服务端及 Python 工具链一致
/// （<c>&lt;root&gt;/&lt;platform&gt;/&lt;assetGuid&gt;/&lt;importHash&gt;</c>）。
/// 写入遵循「同键同内容幂等、同键异内容拒写（防投毒）」；拉取先写同目录临时文件验签后原子提交。
/// </summary>
public sealed class FileSystemArtifactCache : IArtifactCacheBackend
{
    public const string DefaultBackendId = "filesystem";
    private readonly string m_root;
    private readonly object m_gate = new();

    public FileSystemArtifactCache(string rootDirectory, bool readOnly = false, string backendId = null)
    {
        if (string.IsNullOrWhiteSpace(rootDirectory))
            throw new ArgumentException("缓存根目录不能为空", nameof(rootDirectory));
        m_root = Path.TrimEndingDirectorySeparator(Path.GetFullPath(rootDirectory));
        IsReadOnly = readOnly;
        BackendId = string.IsNullOrWhiteSpace(backendId) ? DefaultBackendId : backendId;
    }

    public string RootDirectory => m_root;
    public string BackendId { get; }
    public bool IsReadOnly { get; }

    public string KeyFilePath(ArtifactCacheKey key)
    {
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        return Path.Combine(m_root, key.Platform, key.AssetGuid, key.ImportHash);
    }

    private static string KeyRelativePath(ArtifactCacheKey key) => key.RelativePath;

    public bool Exists(ArtifactCacheKey key, CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        string path = KeyFilePath(key);
        try
        {
            if (AssetArtifactPaths.HasReparsePointBelow(m_root, KeyRelativePath(key))) return false;
            return File.Exists(path);
        }
        catch (Exception)
        {
            return false;
        }
    }

    public ArtifactCacheFetchResult TryFetchToFile(
        ArtifactCacheKey key,
        string destinationFullPath,
        string expectedProductSha256,
        long expectedSizeBytes,
        CancellationToken ct)
    {
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        if (string.IsNullOrWhiteSpace(destinationFullPath))
            throw new ArgumentException("目标文件路径不能为空", nameof(destinationFullPath));
        if (!ArtifactCacheFiles.TryValidateExpected(expectedProductSha256, expectedSizeBytes, out string expectedError))
            return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.IntegrityMismatch, BackendId, expectedError);

        string sourcePath = KeyFilePath(key);
        try
        {
            if (AssetArtifactPaths.HasReparsePointBelow(m_root, KeyRelativePath(key)))
                return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Unavailable, BackendId, "缓存对象路径含符号链接/重解析点，已拒绝");
            if (!File.Exists(sourcePath))
                return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Miss, BackendId);

            using var source = new FileStream(sourcePath, FileMode.Open, FileAccess.Read, FileShare.Read);
            var copyStatus = ArtifactCacheFiles.StreamToVerifiedFile(
                source, destinationFullPath, expectedProductSha256, expectedSizeBytes, ct,
                out string actualSha, out long written, out string error);
            return copyStatus switch
            {
                ArtifactCacheCopyStatus.Ok =>
                    new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Hit, BackendId, null, actualSha, written),
                ArtifactCacheCopyStatus.IntegrityMismatch =>
                    new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.IntegrityMismatch, BackendId, error),
                _ => new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Unavailable, BackendId, error),
            };
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
        {
            return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Unavailable, BackendId, $"读取缓存对象失败：{ex.Message}");
        }
    }

    public bool TryPutFromFile(
        ArtifactCacheKey key,
        string sourceProductFullPath,
        string productSha256,
        CancellationToken ct,
        out string diagnostic)
    {
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        diagnostic = null;

        if (!AssetArtifactPaths.IsValidSha256Hex(productSha256))
        {
            diagnostic = "非法 SHA-256（必须 64 位小写十六进制）";
            return false;
        }
        if (IsReadOnly)
        {
            diagnostic = $"{BackendId} 为只读缓存后端";
            return false;
        }
        if (string.IsNullOrWhiteSpace(sourceProductFullPath))
        {
            diagnostic = "来源文件路径为空";
            return false;
        }

        string sourceFull;
        try
        {
            sourceFull = Path.GetFullPath(sourceProductFullPath);
        }
        catch (Exception ex)
        {
            diagnostic = $"来源路径非法：{ex.Message}";
            return false;
        }
        if (!File.Exists(sourceFull))
        {
            diagnostic = $"来源产物不存在：{sourceFull}";
            return false;
        }
        if (AssetArtifactPaths.IsReparsePoint(sourceFull))
        {
            diagnostic = "来源产物为符号链接/重解析点，拒绝推送";
            return false;
        }

        try
        {
            if (AssetArtifactPaths.HasReparsePointBelow(m_root, KeyRelativePath(key)))
            {
                diagnostic = "缓存目录或键路径含符号链接/重解析点，拒绝写入";
                return false;
            }

            string targetFull = Path.Combine(m_root, key.Platform, key.AssetGuid, key.ImportHash);
            string sourceSha;
            long sourceBytes;
            using (var input = new FileStream(sourceFull, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                sourceSha = ArtifactCacheFiles.ComputeSha256(input, ct, out sourceBytes);
            if (!string.Equals(sourceSha, productSha256, StringComparison.Ordinal))
            {
                diagnostic = $"{AssetArtifactErrorCodes.HashMismatch}: 来源产物 SHA-256 与声明不符（声明 {productSha256}，实际 {sourceSha}）";
                return false;
            }

            lock (m_gate)
            {
                if (File.Exists(targetFull))
                {
                    string existingSha = AssetArtifactManifest.TryComputeFileSha256(targetFull);
                    if (string.Equals(existingSha, productSha256, StringComparison.Ordinal))
                        return true;
                    diagnostic = $"同键异内容（防缓存投毒拒写）：{key.RelativePath}";
                    return false;
                }

                Directory.CreateDirectory(Path.GetDirectoryName(targetFull));
                string temp = targetFull + "." + Guid.NewGuid().ToString("N") + ".tmp";
                try
                {
                    string copiedSha;
                    long copiedBytes;
                    using (var input = new FileStream(sourceFull, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                    using (var output = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                    {
                        copiedSha = ArtifactCacheFiles.CopyWithHash(input, output, ct, out copiedBytes);
                        output.Flush(flushToDisk: true);
                    }
                    if (copiedBytes != sourceBytes || !string.Equals(copiedSha, productSha256, StringComparison.Ordinal))
                    {
                        diagnostic = "来源产物在写入期间发生变化，已放弃写入";
                        return false;
                    }
                    try
                    {
                        File.Move(temp, targetFull, overwrite: false);
                        return true;
                    }
                    catch (IOException) when (File.Exists(targetFull))
                    {
                        string existingSha = AssetArtifactManifest.TryComputeFileSha256(targetFull);
                        if (string.Equals(existingSha, productSha256, StringComparison.Ordinal))
                            return true;
                        diagnostic = $"同键异内容（防缓存投毒拒写）：{key.RelativePath}";
                        return false;
                    }
                }
                finally
                {
                    try { if (File.Exists(temp)) File.Delete(temp); }
                    catch (Exception) { }
                }
            }
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
        {
            diagnostic = $"写入缓存对象失败：{ex.Message}";
            return false;
        }
    }

    /// <summary>隔离/删除单个缓存对象（供 <see cref="CompositeArtifactCache"/> 清理 L1 坏块）。</summary>
    public bool TryDeleteKey(ArtifactCacheKey key, out string diagnostic)
    {
        diagnostic = null;
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        try
        {
            string path = Path.Combine(m_root, key.Platform, key.AssetGuid, key.ImportHash);
            if (AssetArtifactPaths.HasReparsePointBelow(m_root, KeyRelativePath(key)))
            {
                diagnostic = "缓存对象路径含符号链接/重解析点，拒绝删除";
                return false;
            }
            if (File.Exists(path)) File.Delete(path);
            return true;
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
        {
            diagnostic = $"隔离缓存对象失败：{ex.Message}";
            return false;
        }
    }

    public void Dispose()
    {
    }
}

/// <summary>
/// HTTP 产物缓存（ASSET-06 D3）：仅允许 <c>http://</c>/<c>https://</c>；禁用自动重定向
/// （<c>AllowAutoRedirect = false</c>，防止跨源泄露 <c>Authorization</c>）；令牌仅经环境变量名间接引用；
/// 拉取流式验签 SHA-256 与字节长度后原子提交；诊断信息严格脱敏不打印令牌。
/// </summary>
public sealed class HttpArtifactCache : IArtifactCacheBackend
{
    public const string DefaultBackendId = "http";
    private static readonly TimeSpan DefaultTimeout = TimeSpan.FromSeconds(30);

    private readonly Uri m_baseUri;
    private readonly string m_authTokenEnvVar;
    private readonly HttpClient m_client;
    private bool m_disposed;

    public HttpArtifactCache(
        string baseUrl,
        string authTokenEnvVar = null,
        bool readOnly = false,
        TimeSpan? requestTimeout = null,
        string backendId = null)
    {
        if (string.IsNullOrWhiteSpace(baseUrl))
            throw new ArgumentException("缓存服务 URL 不能为空", nameof(baseUrl));
        string trimmed = baseUrl.Trim();
        if (!Uri.TryCreate(trimmed, UriKind.Absolute, out var uri) ||
            (uri.Scheme != Uri.UriSchemeHttp && uri.Scheme != Uri.UriSchemeHttps))
            throw new ArgumentException($"HttpArtifactCache 仅允许 http:// 或 https://：{baseUrl}", nameof(baseUrl));
        if (!string.IsNullOrEmpty(uri.UserInfo))
            throw new ArgumentException("HttpArtifactCache URL 不允许内嵌明文凭据", nameof(baseUrl));
        if (!string.IsNullOrEmpty(uri.Query) || !string.IsNullOrEmpty(uri.Fragment))
            throw new ArgumentException("HttpArtifactCache URL 不允许携带 query 或 fragment", nameof(baseUrl));
        if (!string.IsNullOrEmpty(authTokenEnvVar) && !ArtifactCacheFiles.IsValidEnvVarName(authTokenEnvVar))
            throw new ArgumentException($"authTokenEnvVar 必须是合法环境变量名：{authTokenEnvVar}", nameof(authTokenEnvVar));

        m_baseUri = new Uri(trimmed.TrimEnd('/') + "/", UriKind.Absolute);
        m_authTokenEnvVar = string.IsNullOrWhiteSpace(authTokenEnvVar) ? null : authTokenEnvVar.Trim();
        IsReadOnly = readOnly;
        BackendId = string.IsNullOrWhiteSpace(backendId) ? DefaultBackendId : backendId;

        var timeout = requestTimeout ?? DefaultTimeout;
        if (timeout <= TimeSpan.Zero) timeout = DefaultTimeout;
        var handler = new SocketsHttpHandler
        {
            // 严禁自动跟随重定向：跨源 3xx 会把 Authorization 头泄露给第三方主机。
            AllowAutoRedirect = false,
            UseCookies = false,
            ConnectTimeout = TimeSpan.FromSeconds(Math.Clamp((int)timeout.TotalSeconds, 1, 10)),
            PooledConnectionLifetime = TimeSpan.FromMinutes(2),
        };
        m_client = new HttpClient(handler, disposeHandler: true)
        {
            Timeout = timeout,
        };
    }

    public string BackendId { get; }
    public bool IsReadOnly { get; }
    public string BaseUrl => m_baseUri.ToString().TrimEnd('/');

    private void ThrowIfDisposed()
    {
        if (m_disposed) throw new ObjectDisposedException(nameof(HttpArtifactCache));
    }

    private string ResolveToken()
    {
        if (m_authTokenEnvVar == null) return null;
        string token = Environment.GetEnvironmentVariable(m_authTokenEnvVar);
        return string.IsNullOrWhiteSpace(token) ? null : token.Trim();
    }

    private string Sanitize(string text)
    {
        if (string.IsNullOrEmpty(text)) return text;
        string token = ResolveToken();
        if (!string.IsNullOrEmpty(token))
            text = text.Replace(token, "***", StringComparison.Ordinal);
        return text;
    }

    private Uri BuildKeyUri(ArtifactCacheKey key) =>
        new Uri(m_baseUri, "v1/artifacts/" + key.Platform + "/" + key.AssetGuid + "/" + key.ImportHash);

    private HttpRequestMessage CreateRequest(HttpMethod method, ArtifactCacheKey key)
    {
        var request = new HttpRequestMessage(method, BuildKeyUri(key));
        string token = ResolveToken();
        if (!string.IsNullOrEmpty(token))
            request.Headers.TryAddWithoutValidation("Authorization", "Bearer " + token);
        return request;
    }

    public bool Exists(ArtifactCacheKey key, CancellationToken ct)
    {
        ThrowIfDisposed();
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        try
        {
            using var request = CreateRequest(HttpMethod.Head, key);
            using var response = m_client.Send(request, HttpCompletionOption.ResponseHeadersRead, ct);
            return (int)response.StatusCode == 200;
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception)
        {
            return false;
        }
    }

    public ArtifactCacheFetchResult TryFetchToFile(
        ArtifactCacheKey key,
        string destinationFullPath,
        string expectedProductSha256,
        long expectedSizeBytes,
        CancellationToken ct)
    {
        ThrowIfDisposed();
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        if (string.IsNullOrWhiteSpace(destinationFullPath))
            throw new ArgumentException("目标文件路径不能为空", nameof(destinationFullPath));
        if (!ArtifactCacheFiles.TryValidateExpected(expectedProductSha256, expectedSizeBytes, out string expectedError))
            return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.IntegrityMismatch, BackendId, expectedError);

        try
        {
            using var request = CreateRequest(HttpMethod.Get, key);
            using var response = m_client.Send(request, HttpCompletionOption.ResponseHeadersRead, ct);
            int code = (int)response.StatusCode;
            if (code == 404)
                return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Miss, BackendId);
            if (code >= 300 && code < 400)
                return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Unavailable, BackendId, $"HTTP {code} 重定向被拒绝（禁止跨源携带凭据）");
            if (code == 401 || code == 403)
                return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Unavailable, BackendId, $"HTTP {code}：缓存服鉴权失败或无权限（请检查 authTokenEnvVar 指向的环境变量）");
            if (code != 200)
                return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Unavailable, BackendId, $"HTTP {code} {response.ReasonPhrase}");

            using var stream = response.Content.ReadAsStream(ct);
            var copyStatus = ArtifactCacheFiles.StreamToVerifiedFile(
                stream, destinationFullPath, expectedProductSha256, expectedSizeBytes, ct,
                out string actualSha, out long written, out string error);
            return copyStatus switch
            {
                ArtifactCacheCopyStatus.Ok =>
                    new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Hit, BackendId, null, actualSha, written),
                ArtifactCacheCopyStatus.IntegrityMismatch =>
                    new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.IntegrityMismatch, BackendId, Sanitize(error)),
                _ => new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Unavailable, BackendId, Sanitize(error)),
            };
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex) when (ex is HttpRequestException || ex is IOException || ex is TaskCanceledException || ex is TimeoutException)
        {
            return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.Unavailable, BackendId, Sanitize($"HTTP 拉取失败：{ex.Message}"));
        }
    }

    public bool TryPutFromFile(
        ArtifactCacheKey key,
        string sourceProductFullPath,
        string productSha256,
        CancellationToken ct,
        out string diagnostic)
    {
        ThrowIfDisposed();
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        diagnostic = null;

        if (!AssetArtifactPaths.IsValidSha256Hex(productSha256))
        {
            diagnostic = "非法 SHA-256（必须 64 位小写十六进制）";
            return false;
        }
        if (IsReadOnly)
        {
            diagnostic = $"{BackendId} 为只读缓存后端";
            return false;
        }
        if (string.IsNullOrWhiteSpace(sourceProductFullPath))
        {
            diagnostic = "来源文件路径为空";
            return false;
        }

        string sourceFull;
        try
        {
            sourceFull = Path.GetFullPath(sourceProductFullPath);
        }
        catch (Exception ex)
        {
            diagnostic = $"来源路径非法：{ex.Message}";
            return false;
        }
        if (!File.Exists(sourceFull))
        {
            diagnostic = $"来源产物不存在：{sourceFull}";
            return false;
        }
        if (AssetArtifactPaths.IsReparsePoint(sourceFull))
        {
            diagnostic = "来源产物为符号链接/重解析点，拒绝推送";
            return false;
        }

        long actualBytes;
        string actualSha;
        try
        {
            using var fs = new FileStream(sourceFull, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
            actualSha = ArtifactCacheFiles.ComputeSha256(fs, ct, out actualBytes);
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
        {
            diagnostic = $"读取来源产物失败：{ex.Message}";
            return false;
        }

        if (!string.Equals(actualSha, productSha256, StringComparison.Ordinal))
        {
            diagnostic = $"{AssetArtifactErrorCodes.HashMismatch}: 来源产物 SHA-256 与声明不符（声明 {productSha256}，实际 {actualSha}）";
            return false;
        }

        try
        {
            using var request = CreateRequest(HttpMethod.Put, key);
            request.Content = new StreamContent(new FileStream(sourceFull, FileMode.Open, FileAccess.Read, FileShare.ReadWrite));
            request.Content.Headers.ContentType = new MediaTypeHeaderValue("application/octet-stream");
            request.Content.Headers.ContentLength = actualBytes;
            request.Headers.TryAddWithoutValidation("X-Content-SHA256", productSha256);

            using var response = m_client.Send(request, HttpCompletionOption.ResponseHeadersRead, ct);
            int code = (int)response.StatusCode;
            if (code == 200 || code == 201) return true;
            if (code == 409)
            {
                diagnostic = $"同键异内容：HTTP 409 防投毒拒写（{key.RelativePath}）";
                return false;
            }
            if (code == 401)
            {
                diagnostic = "HTTP 401：缓存服鉴权失败（请检查 authTokenEnvVar 指向的环境变量）";
                return false;
            }
            if (code == 403)
            {
                diagnostic = "HTTP 403：缓存服只读或拒绝写入";
                return false;
            }
            if (code == 413)
            {
                diagnostic = "HTTP 413：产物超出缓存服大小限制";
                return false;
            }
            if (code >= 300 && code < 400)
            {
                diagnostic = $"HTTP {code} 重定向被拒绝（禁止跨源携带凭据）";
                return false;
            }
            diagnostic = $"HTTP {code} {response.ReasonPhrase}";
            return false;
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex) when (ex is HttpRequestException || ex is IOException || ex is TaskCanceledException || ex is TimeoutException)
        {
            diagnostic = Sanitize($"HTTP 推送失败：{ex.Message}");
            return false;
        }
    }

    public void Dispose()
    {
        if (m_disposed) return;
        m_disposed = true;
        try { m_client.Dispose(); } catch (Exception) { }
    }
}

/// <summary>
/// 组合产物缓存（L1 本地 + L2 远端，ASSET-06 D3）：
/// - L1 <see cref="ArtifactCacheFetchStatus.Hit"/> 直接返回；
/// - L1 <see cref="ArtifactCacheFetchStatus.IntegrityMismatch"/> 隔离删除损坏的 L1 缓存对象、记录诊断并自动回退 L2；
/// - L2 <see cref="ArtifactCacheFetchStatus.Hit"/> 后若 L1 可写则回填 L1；
/// - L2 <see cref="ArtifactCacheFetchStatus.Miss"/>/<see cref="ArtifactCacheFetchStatus.Unavailable"/> 原样返回对应状态。
/// </summary>
public sealed class CompositeArtifactCache : IArtifactCacheBackend
{
    private readonly IArtifactCacheBackend m_l1;
    private readonly IArtifactCacheBackend m_l2;
    private readonly ConcurrentQueue<string> m_diagnostics = new();
    private readonly Action<string> m_diagnosticSink;
    private bool m_disposed;

    public CompositeArtifactCache(
        IArtifactCacheBackend l1,
        IArtifactCacheBackend l2 = null,
        string backendId = null,
        Action<string> diagnosticSink = null)
    {
        m_l1 = l1 ?? throw new ArgumentNullException(nameof(l1));
        m_l2 = l2;
        m_diagnosticSink = diagnosticSink;
        BackendId = string.IsNullOrWhiteSpace(backendId)
            ? (l2 == null ? l1.BackendId : l1.BackendId + "+" + l2.BackendId)
            : backendId;
    }

    public string BackendId { get; }
    public bool IsReadOnly => m_l1.IsReadOnly && (m_l2 == null || m_l2.IsReadOnly);
    public IArtifactCacheBackend Level1 => m_l1;
    public IArtifactCacheBackend Level2 => m_l2;

    public IReadOnlyList<string> DrainDiagnostics()
    {
        var list = new List<string>();
        while (m_diagnostics.TryDequeue(out string message))
            list.Add(message);
        return list;
    }

    private void Emit(string message)
    {
        if (string.IsNullOrEmpty(message)) return;
        m_diagnostics.Enqueue(message);
        try { m_diagnosticSink?.Invoke(message); }
        catch (Exception) { }
    }

    private void QuarantineLevel1(ArtifactCacheKey key, string reason)
    {
        string detail = null;
        if (m_l1 is FileSystemArtifactCache fs)
            fs.TryDeleteKey(key, out detail);
        Emit($"[产物缓存] L1 缓存对象损坏已隔离（{key.RelativePath}）：{reason}{(string.IsNullOrEmpty(detail) ? string.Empty : "；" + detail)}");
    }

    public bool Exists(ArtifactCacheKey key, CancellationToken ct)
    {
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        if (m_l1.Exists(key, ct)) return true;
        return m_l2 != null && m_l2.Exists(key, ct);
    }

    public ArtifactCacheFetchResult TryFetchToFile(
        ArtifactCacheKey key,
        string destinationFullPath,
        string expectedProductSha256,
        long expectedSizeBytes,
        CancellationToken ct)
    {
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        if (string.IsNullOrWhiteSpace(destinationFullPath))
            throw new ArgumentException("目标文件路径不能为空", nameof(destinationFullPath));
        if (!ArtifactCacheFiles.TryValidateExpected(expectedProductSha256, expectedSizeBytes, out string expectedError))
            return new ArtifactCacheFetchResult(ArtifactCacheFetchStatus.IntegrityMismatch, BackendId, expectedError);

        var l1Result = m_l1.TryFetchToFile(key, destinationFullPath, expectedProductSha256, expectedSizeBytes, ct);
        if (l1Result.Status == ArtifactCacheFetchStatus.Hit)
            return l1Result;

        bool l1Corrupt = l1Result.Status == ArtifactCacheFetchStatus.IntegrityMismatch;
        if (l1Corrupt)
            QuarantineLevel1(key, l1Result.Diagnostic ?? "完整性校验失败");

        if (m_l2 == null)
            return l1Result;

        var l2Result = m_l2.TryFetchToFile(key, destinationFullPath, expectedProductSha256, expectedSizeBytes, ct);
        if (l2Result.Status == ArtifactCacheFetchStatus.Hit)
        {
            if (!m_l1.IsReadOnly)
            {
                bool backfilled = m_l1.TryPutFromFile(key, destinationFullPath, expectedProductSha256, ct, out string putDiagnostic);
                if (!backfilled)
                    Emit($"[产物缓存] L1 回填失败（{key.RelativePath}）：{putDiagnostic}");
            }
            return l2Result;
        }

        return l2Result;
    }

    public bool TryPutFromFile(
        ArtifactCacheKey key,
        string sourceProductFullPath,
        string productSha256,
        CancellationToken ct,
        out string diagnostic)
    {
        ArgumentNullException.ThrowIfNull(key);
        key.ValidateOrThrow();
        diagnostic = null;

        if (IsReadOnly)
        {
            diagnostic = $"{BackendId} 为只读缓存链";
            return false;
        }

        bool l1Ok = true;
        string l1Diagnostic = null;
        if (!m_l1.IsReadOnly)
            l1Ok = m_l1.TryPutFromFile(key, sourceProductFullPath, productSha256, ct, out l1Diagnostic);

        bool l2Ok = true;
        string l2Diagnostic = null;
        if (m_l2 != null && !m_l2.IsReadOnly)
            l2Ok = m_l2.TryPutFromFile(key, sourceProductFullPath, productSha256, ct, out l2Diagnostic);

        if (!l1Ok || !l2Ok)
        {
            diagnostic = string.Join("；", new[] { l1Diagnostic, l2Diagnostic }.Where(d => !string.IsNullOrEmpty(d)));
            return false;
        }
        return true;
    }

    public void Dispose()
    {
        if (m_disposed) return;
        m_disposed = true;
        try { m_l1.Dispose(); } catch (Exception) { }
        try { m_l2?.Dispose(); } catch (Exception) { }
    }
}

internal enum ArtifactCacheCopyStatus
{
    Ok = 0,
    IntegrityMismatch = 1,
    IoError = 2,
}

internal static class ArtifactCacheFiles
{
    internal static bool IsValidEnvVarName(string raw)
    {
        if (string.IsNullOrEmpty(raw) || raw.Length > 64) return false;
        if (!((raw[0] >= 'A' && raw[0] <= 'Z') || (raw[0] >= 'a' && raw[0] <= 'z') || raw[0] == '_'))
            return false;
        foreach (char ch in raw)
        {
            if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_'))
                return false;
        }
        return true;
    }

    internal static bool TryValidateExpected(string expectedProductSha256, long expectedSizeBytes, out string error)
    {
        error = null;
        if (!AssetArtifactPaths.IsValidSha256Hex(expectedProductSha256))
        {
            error = $"{AssetArtifactErrorCodes.ExpectedHashRequired}: 缺少可信预期 productSha256（必须为 64 位小写十六进制），拒绝盲拉缓存";
            return false;
        }
        if (expectedSizeBytes < 0)
        {
            error = $"{AssetArtifactErrorCodes.ExpectedHashRequired}: 缺少可信预期 productSizeBytes（必须 >= 0），拒绝盲拉缓存";
            return false;
        }
        return true;
    }

    internal static string ComputeSha256(Stream source, CancellationToken ct, out long totalBytes)
    {
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        byte[] buffer = new byte[81920];
        long total = 0;
        int read;
        while ((read = source.Read(buffer, 0, buffer.Length)) > 0)
        {
            ct.ThrowIfCancellationRequested();
            hash.AppendData(buffer, 0, read);
            total += read;
        }
        totalBytes = total;
        return Convert.ToHexString(hash.GetHashAndReset()).ToLowerInvariant();
    }

    internal static string CopyWithHash(Stream source, Stream destination, CancellationToken ct, out long totalBytes)
    {
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        byte[] buffer = new byte[81920];
        long total = 0;
        int read;
        while ((read = source.Read(buffer, 0, buffer.Length)) > 0)
        {
            ct.ThrowIfCancellationRequested();
            hash.AppendData(buffer, 0, read);
            destination.Write(buffer, 0, read);
            total += read;
        }
        totalBytes = total;
        return Convert.ToHexString(hash.GetHashAndReset()).ToLowerInvariant();
    }

    /// <summary>
    /// 流式写入目标同目录临时文件并核验 SHA-256 与字节长度，全部通过后才原子替换目标文件；
    /// 任一不符立即删除临时文件且目标文件零修改。
    /// </summary>
    internal static ArtifactCacheCopyStatus StreamToVerifiedFile(
        Stream source,
        string destinationFullPath,
        string expectedSha256,
        long expectedSizeBytes,
        CancellationToken ct,
        out string actualSha256,
        out long bytesWritten,
        out string error)
    {
        actualSha256 = null;
        bytesWritten = 0;
        error = null;

        string full;
        try
        {
            full = Path.GetFullPath(destinationFullPath);
        }
        catch (Exception ex)
        {
            error = $"目标路径非法：{ex.Message}";
            return ArtifactCacheCopyStatus.IoError;
        }

        string parent = Path.GetDirectoryName(full);
        if (AssetArtifactPaths.HasReparsePointInPath(full))
        {
            error = "目标路径或祖先目录含符号链接/重解析点，拒绝写入";
            return ArtifactCacheCopyStatus.IoError;
        }

        string temp = full + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            if (!string.IsNullOrEmpty(parent)) Directory.CreateDirectory(parent);
            string sha;
            long total;
            using (var destination = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                byte[] buffer = new byte[81920];
                int read;
                total = 0;
                while ((read = source.Read(buffer, 0, buffer.Length)) > 0)
                {
                    ct.ThrowIfCancellationRequested();
                    hash.AppendData(buffer, 0, read);
                    destination.Write(buffer, 0, read);
                    total += read;
                    if (expectedSizeBytes >= 0 && total > expectedSizeBytes)
                        break; // 长度已超可信预期：提前中止，避免无界读取。
                }
                destination.Flush(flushToDisk: true);
                sha = Convert.ToHexString(hash.GetHashAndReset()).ToLowerInvariant();
            }

            actualSha256 = sha;
            bytesWritten = total;

            if (total != expectedSizeBytes)
            {
                error = $"产物长度不符（期望 {expectedSizeBytes}，实际 {total}）";
                return ArtifactCacheCopyStatus.IntegrityMismatch;
            }
            if (!string.Equals(sha, expectedSha256, StringComparison.Ordinal))
            {
                error = $"产物 SHA-256 不符（期望 {expectedSha256}，实际 {sha}）";
                return ArtifactCacheCopyStatus.IntegrityMismatch;
            }
            if (AssetArtifactPaths.IsReparsePoint(temp))
            {
                error = "临时文件为符号链接/重解析点，拒绝提交";
                return ArtifactCacheCopyStatus.IoError;
            }

            File.Move(temp, full, overwrite: true);
            return ArtifactCacheCopyStatus.Ok;
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is NotSupportedException)
        {
            error = $"写入目标文件失败：{ex.Message}";
            return ArtifactCacheCopyStatus.IoError;
        }
        finally
        {
            try { if (File.Exists(temp)) File.Delete(temp); }
            catch (Exception) { }
        }
    }
}
