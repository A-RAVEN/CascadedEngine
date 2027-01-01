using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using Scripting.Managed.Assets.Importers;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed.Assets;

public enum AssetTargetRoot
{
    RuntimeAssets = 0,
    SourceFiles = 1,
}

public enum AssetIdentityStorageMode
{
    /// <summary>不分配资产 GUID（目录、.cs 源码、.meta、机器产物及非身份运行时文件）。</summary>
    None = 0,
    /// <summary>引擎自有结构化文本资产，在顶层 JSON 文件头内嵌 "assetGuid"，严禁生成旁路 .meta。</summary>
    EmbeddedHeader = 1,
    /// <summary>外部原生源文件，通过同目录旁路 &lt;file&gt;.meta 存储稳定 GUID（仅允许位于 SourceFiles 根）。</summary>
    SidecarMeta = 2,
}

public sealed record AssetIdentityPolicy(
    string Extension,
    AssetIdentityStorageMode Storage,
    AssetTargetRoot TargetRoot,
    string DisplayName = null);

public sealed record AssetCreatorDescriptor(
    string TypeId,
    string Menu,
    string Category,
    string Icon,
    string Extension,
    string DefaultName,
    bool IsDirectory = false,
    AssetTargetRoot TargetRoot = AssetTargetRoot.RuntimeAssets,
    AssetIdentityStorageMode? IdentityStorage = null)
{
    public AssetCreatorDescriptor(
        string TypeId,
        string Menu,
        string Category,
        string Icon,
        string Extension,
        string DefaultName,
        bool IsDirectory)
        : this(TypeId, Menu, Category, Icon, Extension, DefaultName, IsDirectory, AssetTargetRoot.RuntimeAssets, null)
    {
    }
}

public sealed record AssetCreationContext(
    string ContentRoot,
    string Directory,
    string LeafName,
    string RelativePath);

public interface IAssetCreator
{
    AssetCreatorDescriptor Descriptor { get; }
    byte[] CreateContent(AssetCreationContext context);
}

public static class AssetTypeCapabilities
{
    private sealed record CustomRegistration(IAssetCreator Creator, long OwnerInstance);
    private sealed record CustomPolicyRegistration(AssetIdentityPolicy Policy, long OwnerInstance);
    private sealed record CustomReimporterRegistration(ISourceAssetReimporter Reimporter, long OwnerInstance);

    private static readonly object Gate = new();
    private static readonly List<IAssetCreator> Builtins = new()
    {
        new FolderCreator(),
        new CSharpScriptCreator(),
        new EntityBehaviorScriptCreator(),
        new SceneCreator(),
        new ShaderCreator(),
    };
    private static readonly List<ISourceAssetReimporter> BuiltinReimporters = new()
    {
        new PngAutoReimporter(),
        new ObjAutoReimporter(),
        new ModelAssetCompiler(),
    };
    private static readonly HashSet<string> ReservedCodeExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".cs", ".slang", ".hslang", ".meta",
    };

    // Built-in extension -> identity storage & target root policies (1:1 aligned with Tools/check_assets.py).
    private static readonly Dictionary<string, AssetIdentityPolicy> BuiltinPolicies = BuildBuiltinPolicies();

    private static readonly Dictionary<string, CustomRegistration> Custom = new(StringComparer.Ordinal);
    private static readonly Dictionary<long, Dictionary<string, IAssetCreator>> Staged = new();

    private static readonly Dictionary<string, CustomPolicyRegistration> CustomPolicies = new(StringComparer.OrdinalIgnoreCase);
    private static readonly Dictionary<long, Dictionary<string, AssetIdentityPolicy>> StagedPolicies = new();

    private static readonly Dictionary<string, CustomReimporterRegistration> CustomReimporters = new(StringComparer.Ordinal);
    private static readonly Dictionary<long, Dictionary<string, ISourceAssetReimporter>> StagedReimporters = new();

    private static Dictionary<string, AssetIdentityPolicy> BuildBuiltinPolicies()
    {
        var map = new Dictionary<string, AssetIdentityPolicy>(StringComparer.OrdinalIgnoreCase);
        void Add(AssetIdentityStorageMode storage, AssetTargetRoot root, params string[] exts)
        {
            foreach (string ext in exts)
                map[ext] = new AssetIdentityPolicy(ext, storage, root);
        }

        Add(AssetIdentityStorageMode.EmbeddedHeader, AssetTargetRoot.RuntimeAssets,
            ".scene", ".mat", ".cue", ".mix", ".montage");
        Add(AssetIdentityStorageMode.SidecarMeta, AssetTargetRoot.SourceFiles,
            ".png", ".jpg", ".jpeg", ".tga", ".bmp",
            ".obj", ".fbx", ".gltf", ".glb",
            ".slang", ".hslang",
            ".wav", ".ogg", ".mp3", ".flac");
        Add(AssetIdentityStorageMode.None, AssetTargetRoot.SourceFiles,
            ".cs");
        Add(AssetIdentityStorageMode.None, AssetTargetRoot.RuntimeAssets,
            ".rml", ".rcss", ".shlib", ".aud", ".tex", ".mesh", ".skel", ".anim", ".res", ".ttf", ".ttc", ".otf");
        return map;
    }

    private sealed class StageScope : IDisposable
    {
        private readonly long m_owner;
        private bool m_disposed;
        internal StageScope(long owner) => m_owner = owner;
        public void Dispose()
        {
            if (m_disposed) return;
            m_disposed = true;
            lock (Gate)
            {
                Staged.Remove(m_owner);
                StagedPolicies.Remove(m_owner);
                StagedReimporters.Remove(m_owner);
            }
        }
    }

    private static readonly HashSet<string> CSharpKeywords = new(StringComparer.Ordinal)
    {
        "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked",
        "class", "const", "continue", "decimal", "default", "delegate", "do", "double", "else",
        "enum", "event", "explicit", "extern", "false", "finally", "fixed", "float", "for",
        "foreach", "goto", "if", "implicit", "in", "int", "interface", "internal", "is", "lock",
        "long", "namespace", "new", "null", "object", "operator", "out", "override", "params",
        "private", "protected", "public", "readonly", "ref", "return", "sbyte", "sealed", "short",
        "sizeof", "stackalloc", "static", "string", "struct", "switch", "this", "throw", "true",
        "try", "typeof", "uint", "ulong", "unchecked", "unsafe", "ushort", "using", "virtual",
        "void", "volatile", "while",
    };

    public static bool IsValidCSharpIdentifier(string name)
    {
        if (string.IsNullOrEmpty(name)) return false;
        if (!(char.IsLetter(name[0]) || name[0] == '_')) return false;
        for (int i = 1; i < name.Length; ++i)
        {
            if (!(char.IsLetterOrDigit(name[i]) || name[i] == '_')) return false;
        }
        return !CSharpKeywords.Contains(name);
    }

    private static string ValidateAndNormalizeExtension(string extension, string paramName)
    {
        if (string.IsNullOrWhiteSpace(extension))
            throw new ArgumentException("扩展名不能为空", paramName);
        string ext = extension.Trim().ToLowerInvariant();
        if (!ext.StartsWith('.') || ext.Length < 2 ||
            ext.IndexOfAny(new[] { '/', '\\', ' ', ':', '*', '?', '"', '<', '>', '|' }) >= 0)
            throw new ArgumentException($"非法扩展名：{extension}", paramName);
        if (ext == AssetMeta.MetaExtension)
            throw new ArgumentException("不允许为内部 .meta 后缀注册资源策略", paramName);
        return ext;
    }

    private static void ValidatePolicyCombination(AssetIdentityPolicy policy, string paramName)
    {
        if (policy.Storage == AssetIdentityStorageMode.SidecarMeta && policy.TargetRoot != AssetTargetRoot.SourceFiles)
            throw new ArgumentException(
                $"非法身份策略组合（{policy.Extension}）：SidecarMeta 只能用于 SourceFiles（CAResources），禁止用于 RuntimeAssets（CAAssets）",
                paramName);
        if (policy.Storage == AssetIdentityStorageMode.EmbeddedHeader && policy.TargetRoot != AssetTargetRoot.RuntimeAssets)
            throw new ArgumentException(
                $"非法身份策略组合（{policy.Extension}）：EmbeddedHeader 只能用于 RuntimeAssets（CAAssets），禁止用于 SourceFiles（CAResources）",
                paramName);
    }

    private static bool PolicyMatches(AssetIdentityPolicy a, AssetIdentityPolicy b) =>
        a.Storage == b.Storage && a.TargetRoot == b.TargetRoot;

    private static AssetIdentityPolicy DeriveCreatorPolicy(AssetCreatorDescriptor d)
    {
        if (d.IsDirectory) return null;
        string ext = ValidateAndNormalizeExtension(d.Extension, nameof(d));
        AssetIdentityStorageMode storage = d.IdentityStorage ?? (d.TargetRoot == AssetTargetRoot.SourceFiles
            ? (ext == ".cs" ? AssetIdentityStorageMode.None : AssetIdentityStorageMode.SidecarMeta)
            : (ext == ".scene" ? AssetIdentityStorageMode.EmbeddedHeader : AssetIdentityStorageMode.None));
        var policy = new AssetIdentityPolicy(ext, storage, d.TargetRoot, d.Menu);
        ValidatePolicyCombination(policy, nameof(d));
        return policy;
    }

    public static void RegisterIdentityPolicy(AssetIdentityPolicy policy) =>
        RegisterIdentityPolicyForOwner(policy, GameAssembly.AssetAccessInstance);

    internal static void RegisterIdentityPolicyForOwner(AssetIdentityPolicy policy, long owner)
    {
        ArgumentNullException.ThrowIfNull(policy);
        string ext = ValidateAndNormalizeExtension(policy.Extension, nameof(policy));
        var normalized = policy with { Extension = ext };
        ValidatePolicyCombination(normalized, nameof(policy));

        lock (Gate)
        {
            if (BuiltinPolicies.TryGetValue(ext, out var builtin))
            {
                if (PolicyMatches(builtin, normalized)) return;
                throw new ArgumentException(
                    $"不能覆盖内置扩展名 {ext} 的身份策略（内置={builtin.Storage}/{builtin.TargetRoot}，请求={normalized.Storage}/{normalized.TargetRoot}）",
                    nameof(policy));
            }
            if (owner > 0 && StagedPolicies.TryGetValue(owner, out var staged))
            {
                if (staged.TryGetValue(ext, out var existingStaged))
                {
                    if (PolicyMatches(existingStaged, normalized)) return;
                    throw new ArgumentException($"同一程序集重复声明冲突的扩展名身份策略：{ext}", nameof(policy));
                }
                if (Staged.TryGetValue(owner, out var stagedCreators))
                {
                    foreach (var c in stagedCreators.Values)
                    {
                        var cp = DeriveCreatorPolicy(c.Descriptor);
                        if (cp != null && string.Equals(cp.Extension, ext, StringComparison.OrdinalIgnoreCase) && !PolicyMatches(cp, normalized))
                            throw new ArgumentException($"扩展名 {ext} 身份策略与已暂存创建器 {c.Descriptor.TypeId} 冲突", nameof(policy));
                    }
                }
                staged[ext] = normalized;
                return;
            }
            if (CustomPolicies.TryGetValue(ext, out var existingCustom))
            {
                if (PolicyMatches(existingCustom.Policy, normalized)) return;
                throw new ArgumentException($"扩展名 {ext} 已存在冲突的身份策略", nameof(policy));
            }
            foreach (var reg in Custom.Values)
            {
                var cp = DeriveCreatorPolicy(reg.Creator.Descriptor);
                if (cp != null && string.Equals(cp.Extension, ext, StringComparison.OrdinalIgnoreCase) && !PolicyMatches(cp, normalized))
                    throw new ArgumentException($"扩展名 {ext} 身份策略与已注册创建器 {reg.Creator.Descriptor.TypeId} 冲突", nameof(policy));
            }
            CustomPolicies[ext] = new CustomPolicyRegistration(normalized, owner);
        }
    }

    public static bool UnregisterIdentityPolicy(string extension)
    {
        if (string.IsNullOrWhiteSpace(extension)) return false;
        string ext = extension.Trim().ToLowerInvariant();
        lock (Gate) return CustomPolicies.Remove(ext);
    }

    public static IReadOnlyList<AssetIdentityPolicy> IdentityPolicySnapshot()
    {
        lock (Gate)
        {
            var merged = new Dictionary<string, AssetIdentityPolicy>(StringComparer.OrdinalIgnoreCase);
            foreach (var kv in BuiltinPolicies) merged[kv.Key] = kv.Value;
            foreach (var reg in Custom.Values)
            {
                var cp = DeriveCreatorPolicy(reg.Creator.Descriptor);
                if (cp != null && !merged.ContainsKey(cp.Extension))
                    merged[cp.Extension] = cp;
            }
            foreach (var kv in CustomPolicies) merged[kv.Key] = kv.Value.Policy;
            return merged.Values.OrderBy(p => p.Extension, StringComparer.OrdinalIgnoreCase).ToList();
        }
    }

    public static bool TryResolvePolicy(string relativePath, out AssetIdentityPolicy policy)
    {
        policy = null;
        if (string.IsNullOrWhiteSpace(relativePath)) return false;
        string ext = Path.GetExtension(relativePath);
        if (string.IsNullOrEmpty(ext)) return false;
        ext = ext.ToLowerInvariant();

        lock (Gate)
        {
            if (BuiltinPolicies.TryGetValue(ext, out policy)) return true;
            if (CustomPolicies.TryGetValue(ext, out var customPol))
            {
                policy = customPol.Policy;
                return true;
            }
            foreach (var reg in Custom.Values)
            {
                if (!reg.Creator.Descriptor.IsDirectory &&
                    string.Equals(reg.Creator.Descriptor.Extension, ext, StringComparison.OrdinalIgnoreCase))
                {
                    policy = DeriveCreatorPolicy(reg.Creator.Descriptor);
                    return policy != null;
                }
            }
        }
        if (GeneratedAssetCodec.HasRegisteredExtension(ext))
        {
            policy = new AssetIdentityPolicy(ext, AssetIdentityStorageMode.EmbeddedHeader, AssetTargetRoot.RuntimeAssets);
            return true;
        }
        return false;
    }

    public static AssetTargetRoot? ResolveTargetRoot(string relativePath) =>
        TryResolvePolicy(relativePath, out var pol) ? pol.TargetRoot : null;

    public static AssetIdentityStorageMode ResolveIdentityStorage(
        string relativePath,
        string fullPath = null,
        AssetTargetRoot? rootHint = null)
    {
        if (string.IsNullOrWhiteSpace(relativePath)) return AssetIdentityStorageMode.None;
        if (AssetMeta.IsMetaPath(relativePath) || AssetMeta.IsRestrictedSegmentPath(relativePath))
            return AssetIdentityStorageMode.None;
        if (!string.IsNullOrEmpty(fullPath) && Directory.Exists(fullPath))
            return AssetIdentityStorageMode.None;

        if (TryResolvePolicy(relativePath, out var policy))
            return policy.Storage;

        // Unregistered extension fallback: inspect JSON envelope safely (size + 16-byte peek guard).
        if (!string.IsNullOrEmpty(fullPath) && AssetMeta.FileHasGeneratedAssetEnvelope(fullPath))
            return AssetIdentityStorageMode.EmbeddedHeader;

        if (rootHint == AssetTargetRoot.RuntimeAssets)
            return AssetIdentityStorageMode.None;

        return AssetIdentityStorageMode.SidecarMeta;
    }

    public static void RegisterReimporter(ISourceAssetReimporter reimporter) =>
        RegisterReimporterForOwner(reimporter, GameAssembly.AssetAccessInstance);

    internal static void RegisterReimporterForOwner(ISourceAssetReimporter reimporter, long owner)
    {
        ArgumentNullException.ThrowIfNull(reimporter);
        if (string.IsNullOrWhiteSpace(reimporter.ImporterId))
            throw new ArgumentException("自动重导入器 ImporterId 不能为空", nameof(reimporter));
        if (reimporter.SourceExtensions == null || reimporter.SourceExtensions.Count == 0)
            throw new ArgumentException($"自动重导入器 {reimporter.ImporterId} 必须声明至少一个 SourceExtensions", nameof(reimporter));
        string prodExt = ValidateAndNormalizeExtension(reimporter.ProductExtension, nameof(reimporter));
        var normExts = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (string rawExt in reimporter.SourceExtensions)
        {
            string ext = ValidateAndNormalizeExtension(rawExt, nameof(reimporter));
            if (ReservedCodeExtensions.Contains(ext))
                throw new ArgumentException($"自动重导入器 {reimporter.ImporterId} 不允许抢占代码/着色器/元数据后缀：{ext}", nameof(reimporter));
            if (string.Equals(ext, prodExt, StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException($"自动重导入器 {reimporter.ImporterId} 的源后缀与产物后缀不能相同：{ext}", nameof(reimporter));
            normExts.Add(ext);
        }

        lock (Gate)
        {
            foreach (var b in BuiltinReimporters)
            {
                if (string.Equals(b.ImporterId, reimporter.ImporterId, StringComparison.Ordinal))
                    throw new ArgumentException($"重复注册内置自动重导入器 ImporterId：{reimporter.ImporterId}", nameof(reimporter));
                foreach (string bext in b.SourceExtensions)
                    if (normExts.Contains(bext))
                        throw new ArgumentException($"自动重导入器 {reimporter.ImporterId} 的扩展名 {bext} 与内置导入器 {b.ImporterId} 冲突", nameof(reimporter));
            }

            if (owner > 0 && StagedReimporters.TryGetValue(owner, out var staged))
            {
                if (staged.ContainsKey(reimporter.ImporterId))
                    throw new ArgumentException($"重复注册自动重导入器 ImporterId：{reimporter.ImporterId}", nameof(reimporter));
                foreach (var other in staged.Values)
                    foreach (string oext in other.SourceExtensions)
                        if (normExts.Contains(oext))
                            throw new ArgumentException($"自动重导入器 {reimporter.ImporterId} 的扩展名 {oext} 与 {other.ImporterId} 冲突", nameof(reimporter));
                staged[reimporter.ImporterId] = reimporter;
                return;
            }

            if (CustomReimporters.TryGetValue(reimporter.ImporterId, out var existing))
            {
                if (existing.Reimporter.GetType() == reimporter.GetType() &&
                    existing.OwnerInstance == owner)
                    return; // Idempotent re-registration for same importer in non-staged test context.
                throw new ArgumentException($"重复注册自动重导入器 ImporterId：{reimporter.ImporterId}", nameof(reimporter));
            }
            foreach (var other in CustomReimporters.Values)
                foreach (string oext in other.Reimporter.SourceExtensions)
                    if (normExts.Contains(oext))
                        throw new ArgumentException($"自动重导入器 {reimporter.ImporterId} 的扩展名 {oext} 与已注册导入器 {other.Reimporter.ImporterId} 冲突", nameof(reimporter));

            CustomReimporters[reimporter.ImporterId] = new CustomReimporterRegistration(reimporter, owner);
        }
    }

    public static bool UnregisterReimporter(string importerId)
    {
        if (string.IsNullOrWhiteSpace(importerId)) return false;
        lock (Gate) return CustomReimporters.Remove(importerId);
    }

    public static ISourceAssetReimporter FindReimporterForExtension(string extension)
    {
        if (string.IsNullOrWhiteSpace(extension)) return null;
        string ext = extension.Trim();
        if (!ext.StartsWith('.')) ext = "." + ext;
        lock (Gate)
        {
            foreach (var b in BuiltinReimporters)
                foreach (string bext in b.SourceExtensions)
                    if (string.Equals(bext, ext, StringComparison.OrdinalIgnoreCase))
                        return b;
            foreach (var reg in CustomReimporters.Values)
                foreach (string cext in reg.Reimporter.SourceExtensions)
                    if (string.Equals(cext, ext, StringComparison.OrdinalIgnoreCase))
                        return reg.Reimporter;
        }
        return null;
    }

    public static ISourceAssetReimporter FindReimporterById(string importerId)
    {
        if (string.IsNullOrWhiteSpace(importerId)) return null;
        string id = importerId.Trim();
        lock (Gate)
        {
            foreach (var b in BuiltinReimporters)
                if (string.Equals(b.ImporterId, id, StringComparison.Ordinal))
                    return b;
            if (CustomReimporters.TryGetValue(id, out var reg))
                return reg.Reimporter;
        }
        return null;
    }

    public static IReadOnlyList<ISourceAssetReimporter> ReimporterSnapshot()
    {
        lock (Gate)
        {
            var list = new List<ISourceAssetReimporter>(BuiltinReimporters.Count + CustomReimporters.Count);
            list.AddRange(BuiltinReimporters);
            list.AddRange(CustomReimporters.Values.Select(v => v.Reimporter).OrderBy(r => r.ImporterId, StringComparer.Ordinal));
            return list;
        }
    }

    public static void Register(IAssetCreator creator) => RegisterForOwner(creator, GameAssembly.AssetAccessInstance);

    internal static void RegisterForOwner(IAssetCreator creator, long owner)
    {
        ArgumentNullException.ThrowIfNull(creator);
        var d = creator.Descriptor ?? throw new ArgumentException("创建器 Descriptor 不能为空", nameof(creator));
        if (string.IsNullOrWhiteSpace(d.TypeId))
            throw new ArgumentException("创建器 TypeId 不能为空", nameof(creator));
        if (string.IsNullOrWhiteSpace(d.Menu))
            throw new ArgumentException($"创建器 {d.TypeId} 的 Menu 不能为空", nameof(creator));
        if (string.IsNullOrWhiteSpace(d.DefaultName))
            throw new ArgumentException($"创建器 {d.TypeId} 的 DefaultName 不能为空", nameof(creator));
        AssetIdentityPolicy derivedPolicy = null;
        if (d.IsDirectory)
        {
            if (!string.IsNullOrEmpty(d.Extension))
                throw new ArgumentException($"目录创建器 {d.TypeId} 的 Extension 必须为空", nameof(creator));
        }
        else
        {
            derivedPolicy = DeriveCreatorPolicy(d);
        }

        lock (Gate)
        {
            if (Builtins.Any(b => string.Equals(b.Descriptor.TypeId, d.TypeId, StringComparison.Ordinal)))
                throw new ArgumentException($"重复注册的资产创建器 TypeId：{d.TypeId}", nameof(creator));

            if (derivedPolicy != null && BuiltinPolicies.TryGetValue(derivedPolicy.Extension, out var builtinPol) &&
                !PolicyMatches(builtinPol, derivedPolicy))
            {
                throw new ArgumentException(
                    $"创建器 {d.TypeId} 声明的扩展名 {derivedPolicy.Extension} 身份策略（{derivedPolicy.Storage}/{derivedPolicy.TargetRoot}）与内置策略（{builtinPol.Storage}/{builtinPol.TargetRoot}）冲突",
                    nameof(creator));
            }

            if (owner > 0 && Staged.TryGetValue(owner, out var staged))
            {
                if (staged.ContainsKey(d.TypeId))
                    throw new ArgumentException($"重复注册的资产创建器 TypeId：{d.TypeId}", nameof(creator));
                if (derivedPolicy != null)
                {
                    if (StagedPolicies.TryGetValue(owner, out var sp) && sp.TryGetValue(derivedPolicy.Extension, out var exSp) && !PolicyMatches(exSp, derivedPolicy))
                        throw new ArgumentException($"创建器 {d.TypeId} 扩展名 {derivedPolicy.Extension} 身份策略与已暂存策略冲突", nameof(creator));
                    foreach (var other in staged.Values)
                    {
                        var op = DeriveCreatorPolicy(other.Descriptor);
                        if (op != null && string.Equals(op.Extension, derivedPolicy.Extension, StringComparison.OrdinalIgnoreCase) && !PolicyMatches(op, derivedPolicy))
                            throw new ArgumentException($"创建器 {d.TypeId} 扩展名 {derivedPolicy.Extension} 身份策略与 {other.Descriptor.TypeId} 冲突", nameof(creator));
                    }
                }
                staged[d.TypeId] = creator;
                return;
            }
            if (Custom.ContainsKey(d.TypeId))
                throw new ArgumentException($"重复注册的资产创建器 TypeId：{d.TypeId}", nameof(creator));
            if (derivedPolicy != null)
            {
                if (CustomPolicies.TryGetValue(derivedPolicy.Extension, out var cp) && !PolicyMatches(cp.Policy, derivedPolicy))
                    throw new ArgumentException($"创建器 {d.TypeId} 扩展名 {derivedPolicy.Extension} 身份策略与已注册策略冲突", nameof(creator));
                foreach (var other in Custom.Values)
                {
                    var op = DeriveCreatorPolicy(other.Creator.Descriptor);
                    if (op != null && string.Equals(op.Extension, derivedPolicy.Extension, StringComparison.OrdinalIgnoreCase) && !PolicyMatches(op, derivedPolicy))
                        throw new ArgumentException($"创建器 {d.TypeId} 扩展名 {derivedPolicy.Extension} 身份策略与 {other.Creator.Descriptor.TypeId} 冲突", nameof(creator));
                }
            }
            Custom[d.TypeId] = new CustomRegistration(creator, owner);
        }
    }

    internal static IDisposable Stage(long ownerInstance)
    {
        if (ownerInstance <= 0)
            throw new ArgumentOutOfRangeException(nameof(ownerInstance), "ownerInstance 必须大于 0");
        lock (Gate)
        {
            Staged[ownerInstance] = new Dictionary<string, IAssetCreator>(StringComparer.Ordinal);
            StagedPolicies[ownerInstance] = new Dictionary<string, AssetIdentityPolicy>(StringComparer.OrdinalIgnoreCase);
            StagedReimporters[ownerInstance] = new Dictionary<string, ISourceAssetReimporter>(StringComparer.Ordinal);
        }
        return new StageScope(ownerInstance);
    }

    internal static void ActivateStage(long newOwnerInstance, long previousOwnerInstance)
    {
        lock (Gate)
        {
            Staged.TryGetValue(newOwnerInstance, out var stagedCreators);
            StagedPolicies.TryGetValue(newOwnerInstance, out var stagedPolicies);
            StagedReimporters.TryGetValue(newOwnerInstance, out var stagedReimporters);

            // Validate atomically against surviving custom entries (excluding previousOwnerInstance) BEFORE mutating.
            var survivingCreators = Custom.Where(kv => previousOwnerInstance <= 0 || kv.Value.OwnerInstance != previousOwnerInstance).ToList();
            var survivingPolicies = CustomPolicies.Where(kv => previousOwnerInstance <= 0 || kv.Value.OwnerInstance != previousOwnerInstance).ToList();
            var survivingReimporters = CustomReimporters.Where(kv => previousOwnerInstance <= 0 || kv.Value.OwnerInstance != previousOwnerInstance).ToList();

            if (stagedCreators != null)
            {
                foreach (var kv in stagedCreators)
                {
                    if (survivingCreators.Any(s => string.Equals(s.Key, kv.Key, StringComparison.Ordinal)))
                        throw new InvalidOperationException($"激活脚本资产创建器冲突：{kv.Key}");
                    var dp = DeriveCreatorPolicy(kv.Value.Descriptor);
                    if (dp != null)
                    {
                        foreach (var sp in survivingPolicies)
                            if (string.Equals(sp.Key, dp.Extension, StringComparison.OrdinalIgnoreCase) && !PolicyMatches(sp.Value.Policy, dp))
                                throw new InvalidOperationException($"激活脚本资产创建器 {kv.Key} 扩展名 {dp.Extension} 身份策略冲突");
                        foreach (var sc in survivingCreators)
                        {
                            var op = DeriveCreatorPolicy(sc.Value.Creator.Descriptor);
                            if (op != null && string.Equals(op.Extension, dp.Extension, StringComparison.OrdinalIgnoreCase) && !PolicyMatches(op, dp))
                                throw new InvalidOperationException($"激活脚本资产创建器 {kv.Key} 扩展名 {dp.Extension} 与 {sc.Key} 身份策略冲突");
                        }
                    }
                }
            }
            if (stagedPolicies != null)
            {
                foreach (var kv in stagedPolicies)
                {
                    foreach (var sp in survivingPolicies)
                        if (string.Equals(sp.Key, kv.Key, StringComparison.OrdinalIgnoreCase) && !PolicyMatches(sp.Value.Policy, kv.Value))
                            throw new InvalidOperationException($"激活脚本扩展名身份策略冲突：{kv.Key}");
                    foreach (var sc in survivingCreators)
                    {
                        var op = DeriveCreatorPolicy(sc.Value.Creator.Descriptor);
                        if (op != null && string.Equals(op.Extension, kv.Key, StringComparison.OrdinalIgnoreCase) && !PolicyMatches(op, kv.Value))
                            throw new InvalidOperationException($"激活脚本扩展名身份策略 {kv.Key} 与创建器 {sc.Key} 冲突");
                    }
                }
            }

            if (stagedReimporters != null)
            {
                foreach (var kv in stagedReimporters)
                {
                    if (survivingReimporters.Any(s => string.Equals(s.Key, kv.Key, StringComparison.Ordinal)))
                        throw new InvalidOperationException($"激活脚本自动重导入器冲突：{kv.Key}");
                    foreach (string ext in kv.Value.SourceExtensions)
                    {
                        foreach (var sr in survivingReimporters)
                            if (sr.Value.Reimporter.SourceExtensions.Any(e => string.Equals(e, ext, StringComparison.OrdinalIgnoreCase)))
                                throw new InvalidOperationException($"激活脚本自动重导入器 {kv.Key} 扩展名 {ext} 与 {sr.Key} 冲突");
                    }
                }
            }

            // All validations succeeded — commit atomically.
            if (previousOwnerInstance > 0)
            {
                foreach (string key in Custom.Where(kv => kv.Value.OwnerInstance == previousOwnerInstance).Select(kv => kv.Key).ToList())
                    Custom.Remove(key);
                foreach (string key in CustomPolicies.Where(kv => kv.Value.OwnerInstance == previousOwnerInstance).Select(kv => kv.Key).ToList())
                    CustomPolicies.Remove(key);
                foreach (string key in CustomReimporters.Where(kv => kv.Value.OwnerInstance == previousOwnerInstance).Select(kv => kv.Key).ToList())
                    CustomReimporters.Remove(key);
            }
            if (newOwnerInstance > 0)
            {
                Staged.Remove(newOwnerInstance);
                StagedPolicies.Remove(newOwnerInstance);
                StagedReimporters.Remove(newOwnerInstance);
                if (stagedCreators != null)
                    foreach (var kv in stagedCreators)
                        Custom[kv.Key] = new CustomRegistration(kv.Value, newOwnerInstance);
                if (stagedPolicies != null)
                    foreach (var kv in stagedPolicies)
                        CustomPolicies[kv.Key] = new CustomPolicyRegistration(kv.Value, newOwnerInstance);
                if (stagedReimporters != null)
                    foreach (var kv in stagedReimporters)
                        CustomReimporters[kv.Key] = new CustomReimporterRegistration(kv.Value, newOwnerInstance);
            }
        }
    }

    public static bool Unregister(string typeId)
    {
        if (string.IsNullOrWhiteSpace(typeId)) return false;
        lock (Gate) return Custom.Remove(typeId);
    }

    internal static void ClearForOwner(long ownerInstance)
    {
        if (ownerInstance <= 0) return;
        lock (Gate)
        {
            Staged.Remove(ownerInstance);
            StagedPolicies.Remove(ownerInstance);
            StagedReimporters.Remove(ownerInstance);
            foreach (string key in Custom.Where(kv => kv.Value.OwnerInstance == ownerInstance).Select(kv => kv.Key).ToList())
                Custom.Remove(key);
            foreach (string key in CustomPolicies.Where(kv => kv.Value.OwnerInstance == ownerInstance).Select(kv => kv.Key).ToList())
                CustomPolicies.Remove(key);
            foreach (string key in CustomReimporters.Where(kv => kv.Value.OwnerInstance == ownerInstance).Select(kv => kv.Key).ToList())
                CustomReimporters.Remove(key);
        }
    }

    internal static void ClearCustom()
    {
        lock (Gate)
        {
            Custom.Clear();
            Staged.Clear();
            CustomPolicies.Clear();
            StagedPolicies.Clear();
            CustomReimporters.Clear();
            StagedReimporters.Clear();
        }
    }

    internal static IAssetCreator Find(string typeId, out string source)
    {
        source = null;
        if (string.IsNullOrWhiteSpace(typeId)) return null;
        lock (Gate)
        {
            foreach (var b in Builtins)
            {
                if (string.Equals(b.Descriptor.TypeId, typeId, StringComparison.Ordinal))
                {
                    source = "builtin";
                    return b;
                }
            }
            if (Custom.TryGetValue(typeId, out var reg))
            {
                source = "custom";
                return reg.Creator;
            }
        }
        return null;
    }

    internal static IReadOnlyList<(IAssetCreator Creator, string Source)> Snapshot()
    {
        lock (Gate)
        {
            var list = new List<(IAssetCreator, string)>(Builtins.Count + Custom.Count);
            foreach (var b in Builtins) list.Add((b, "builtin"));
            foreach (var c in Custom.Values.OrderBy(v => v.Creator.Descriptor.Menu, StringComparer.Ordinal))
                list.Add((c.Creator, "custom"));
            return list;
        }
    }

    private sealed class FolderCreator : IAssetCreator
    {
        public AssetCreatorDescriptor Descriptor { get; } = new(
            TypeId: "builtin.folder",
            Menu: "文件夹",
            Category: "基础",
            Icon: "folder",
            Extension: string.Empty,
            DefaultName: "NewFolder",
            IsDirectory: true);

        public byte[] CreateContent(AssetCreationContext context) => Array.Empty<byte>();
    }

    private sealed class CSharpScriptCreator : IAssetCreator
    {
        private static readonly UTF8Encoding Utf8NoBom = new(false);

        public AssetCreatorDescriptor Descriptor { get; } = new(
            TypeId: "builtin.csharp-script",
            Menu: "C# 脚本",
            Category: "脚本",
            Icon: "csharp",
            Extension: ".cs",
            DefaultName: "NewScript",
            IsDirectory: false,
            TargetRoot: AssetTargetRoot.SourceFiles,
            IdentityStorage: AssetIdentityStorageMode.None);

        public byte[] CreateContent(AssetCreationContext context)
        {
            if (!IsValidCSharpIdentifier(context.LeafName))
                throw new ArgumentException($"C# 脚本名称必须是合法的 C# 标识符（不能以数字开头或使用关键字）：{context.LeafName}");
            string code =
                "using System;\n\n" +
                "namespace GameScripts\n" +
                "{\n" +
                $"    public sealed class {context.LeafName}\n" +
                "    {\n" +
                "        public void OnStart()\n" +
                "        {\n" +
                "        }\n\n" +
                "        public void OnUpdate(double deltaSeconds)\n" +
                "        {\n" +
                "        }\n" +
                "    }\n" +
                "}\n";
            return Utf8NoBom.GetBytes(code);
        }
    }

    private sealed class EntityBehaviorScriptCreator : IAssetCreator
    {
        private static readonly UTF8Encoding Utf8NoBom = new(false);

        public AssetCreatorDescriptor Descriptor { get; } = new(
            TypeId: "builtin.entity-behavior",
            Menu: "实体行为脚本 (C#)",
            Category: "脚本",
            Icon: "csharp",
            Extension: ".cs",
            DefaultName: "NewBehavior",
            IsDirectory: false,
            TargetRoot: AssetTargetRoot.SourceFiles,
            IdentityStorage: AssetIdentityStorageMode.None);

        public byte[] CreateContent(AssetCreationContext context)
        {
            if (!IsValidCSharpIdentifier(context.LeafName))
                throw new ArgumentException($"实体行为脚本名称必须是合法的 C# 标识符（不能以数字开头或使用关键字）：{context.LeafName}");
            string scriptId = "game." + context.LeafName.ToLowerInvariant();
            string code =
                "using System;\n" +
                "using Scripting.Managed;\n" +
                "using Scripting.Managed.Scene;\n\n" +
                "namespace GameScripts\n" +
                "{\n" +
                $"    [EntityScript(\"{scriptId}\", DisplayName = \"{context.LeafName}\")]\n" +
                $"    public sealed class {context.LeafName} : EntityBehavior\n" +
                "    {\n" +
                "        [Inspectable]\n" +
                "        public float Speed = 1.0f;\n\n" +
                "        public override void OnStart()\n" +
                "        {\n" +
                "        }\n\n" +
                "        public override void OnUpdate(GameUpdateContext update)\n" +
                "        {\n" +
                "        }\n\n" +
                "        public override void OnFixedUpdate(double fixedDeltaSeconds)\n" +
                "        {\n" +
                "        }\n\n" +
                "        public override void OnDestroy()\n" +
                "        {\n" +
                "        }\n" +
                "    }\n" +
                "}\n";
            return Utf8NoBom.GetBytes(code);
        }
    }

    private sealed class SceneCreator : IAssetCreator
    {
        public AssetCreatorDescriptor Descriptor { get; } = new(
            TypeId: "builtin.scene",
            Menu: "场景",
            Category: "场景",
            Icon: "scene",
            Extension: ".scene",
            DefaultName: "NewScene",
            IsDirectory: false,
            TargetRoot: AssetTargetRoot.RuntimeAssets,
            IdentityStorage: AssetIdentityStorageMode.EmbeddedHeader);

        public byte[] CreateContent(AssetCreationContext context)
        {
            var scene = SceneModel.Create(context.LeafName);
            scene.AssetGuid = AssetMeta.NewGuid();
            return SceneCodec.Encode(scene);
        }
    }

    private sealed class ShaderCreator : IAssetCreator
    {
        private static readonly UTF8Encoding Utf8NoBom = new(false);

        public AssetCreatorDescriptor Descriptor { get; } = new(
            TypeId: "builtin.shader",
            Menu: "着色器",
            Category: "渲染",
            Icon: "shader",
            Extension: ".slang",
            DefaultName: "NewShader",
            IsDirectory: false,
            TargetRoot: AssetTargetRoot.SourceFiles,
            IdentityStorage: AssetIdentityStorageMode.SidecarMeta);

        public byte[] CreateContent(AssetCreationContext context)
        {
            string code =
                $"// {context.LeafName}.slang\n\n" +
                "struct VSInput\n" +
                "{\n" +
                "    float3 position : POSITION;\n" +
                "};\n\n" +
                "struct PSInput\n" +
                "{\n" +
                "    float4 position : SV_Position;\n" +
                "};\n\n" +
                "[shader(\"vertex\")]\n" +
                "PSInput VSMain(VSInput input)\n" +
                "{\n" +
                "    PSInput output;\n" +
                "    output.position = float4(input.position, 1.0);\n" +
                "    return output;\n" +
                "}\n\n" +
                "[shader(\"fragment\")]\n" +
                "float4 PSMain(PSInput input) : SV_Target\n" +
                "{\n" +
                "    return float4(1.0, 1.0, 1.0, 1.0);\n" +
                "}\n";
            return Utf8NoBom.GetBytes(code);
        }
    }
}
