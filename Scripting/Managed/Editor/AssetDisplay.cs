// editor-asset-browser 任务 2.2：显示提供者（design D4）。
//
// 接口形状按**资产中心**定：输入是资产标识（相对路径）与提供者需要的上下文，输出是显示条目列表。
// v1 退化为"一文件 = 一个资产"（默认提供者产一条）；v2 溯源落地后（程序集展开成源树 / 1→N 衍生物归组）
// 只需按种类注册新提供者，接口不用推翻。
//
// editor-code-source-display 1.1 / 1.2：注册键从「仅种类」扩到「种类 + 路径」（精确绑定 → 种类默认 →
// 默认提供者），并新增「注册显示资源」表 —— 路径不在资产根里被枚举到的资源（C# 的 dll 在 bin/）也能
// 引入显示条目。IO 全部由主线程做完填进 <see cref="AssetContext"/>（含源文件信息 SourceFiles），
// 提供者只投影、不碰文件系统、不调门面。
//
// editor-code-source-display 5.1（2026-11-25 用户裁定）：条目**只有 path + kind 两个字段**。大小 / 修改时间 /
// 注册状态 / 子条目 / 编号这类固定元数据是强加字段，全部删掉；提供者决定显示什么（含不存在的历史路径、
// 虚拟条目），浏览器忠实渲染。
//
// **显示逻辑不挂到 IResource 核心接口上**：反序列化接口不背编辑器义务，提供者纯编辑器侧框架代码
//（本文件只在 Scripting/Managed/Editor/ 下）。
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;

namespace Scripting.Managed.Editor
{
    /// <summary>1:N 多产物源下的只读子资产条目（ANIM-01 D5；仅当源存在多产物时随主条目附带）。</summary>
    internal sealed class AssetSubEntry
    {
        internal string Path = string.Empty;
        internal string Kind = "file";
        internal string SubAssetKey = string.Empty;
        internal string DisplayName = string.Empty;
        internal string AssetGuid = string.Empty;
        internal bool ReadOnly = true;

        internal Dictionary<string, object> ToJson()
        {
            return new Dictionary<string, object>
            {
                ["path"] = Path,
                ["kind"] = Kind,
                ["subAssetKey"] = SubAssetKey,
                ["displayName"] = DisplayName,
                ["assetGuid"] = AssetGuid,
                ["readOnly"] = ReadOnly,
            };
        }
    }

    /// <summary>
    /// 一条资产条目（PROTOCOL.md 2.6）：单产物默认只有 `path` + `kind` 两个字段；
    /// 1:N 多产物容器源（如 .glb/.gltf）可选附带 `subAssets` 与 `productOnly`（缺省时不序列化，零破坏）。
    /// </summary>
    internal sealed class AssetEntry
    {
        internal string Path = string.Empty;
        internal string Kind = "file";
        internal List<AssetSubEntry> SubAssets;
        internal bool? ProductOnly;

        internal Dictionary<string, object> ToJson()
        {
            var dict = new Dictionary<string, object>
            {
                ["path"] = Path,
                ["kind"] = Kind,
            };
            if (SubAssets != null && SubAssets.Count > 0)
            {
                var list = new List<Dictionary<string, object>>(SubAssets.Count);
                foreach (var sub in SubAssets) list.Add(sub.ToJson());
                dict["subAssets"] = list;
            }
            if (ProductOnly == true)
            {
                dict["productOnly"] = true;
            }
            return dict;
        }
    }

    /// <summary>
    /// 一个源文件的信息（editor-code-source-display D3 / 5.3）：**主线程**读 shLib 字节 / 扫内容根之后填好
    ///（只有源路径 + 存在性），源显示提供者据此决定条目的 kind，不碰文件系统。
    ///
    /// `Path` 是**相对内容根** `CAResources` 的正斜杠路径（如 `Shaders/FinalBlit.slang`、
    /// `Game/GameEntry.cs`）—— unified-content-resource-model D6 起只有这一个基准（删双基准）。
    /// </summary>
    internal sealed class AssetSourceFile
    {
        internal string Path = string.Empty;
        /// <summary>源文件当前是否存在（缺失的历史路径仍要产条目，kind 用 missing 变体表达）。</summary>
        internal bool Exists;
    }

    /// <summary>
    /// 描述一个资产所需的上下文（资产中心的输入）：由编辑器服务在枚举时填好；提供者不碰文件系统、
    /// 不调门面（那些都在主线程命令里已经做完）。
    ///
    /// 字段都是提供者**投影时真正需要的输入**：`RelativePath` + `Kind`（默认提供者用）、`SourceFiles`
    /// （主线程填好的源文件列表）、`OmittedSourceDirectories`（明示略去的源目录，如生成绑定目录 —— 取回路径）。
    /// </summary>
    internal sealed class AssetContext
    {
        internal string RelativePath = string.Empty;
        internal string Kind = "file";
        /// <summary>该资产映射到的源文件（主线程填好；数据型资产为空列表）。</summary>
        internal List<AssetSourceFile> SourceFiles = new List<AssetSourceFile>();
        /// <summary>本批明示略去的源目录（相对工程根，如 `out/build/<preset>/codegen/bindings`）。</summary>
        internal List<string> OmittedSourceDirectories = new List<string>();
    }

    /// <summary>
    /// 一个资产的详情请求上下文（PROTOCOL.md 2.7，asset-browser-v2 1.1）：条目 `path` + `kind` + **内容根**。
    /// 列表投影（<see cref="IDisplayProvider.Describe"/>）仍不碰文件系统；详情查询允许提供者按自己的
    /// 语义回答（文件类 stat、shader 类库内查询）—— 内容根由主线程解析好交进来，提供者不调门面。
    /// </summary>
    internal sealed class AssetDetailsContext
    {
        internal string Path = string.Empty;
        internal string Kind = string.Empty;
        /// <summary>内容根 `CAResources` 或归属根的绝对路径（主线程解析；提供者只读它做查询）。</summary>
        internal string ContentRoot = string.Empty;
        /// <summary>ASSET-06：工程根（含可选 AssetArtifacts.json）。</summary>
        internal string ProjectRoot = string.Empty;
        /// <summary>ASSET-06：源根目录 CAResources（稀疏无源工程可不存在）。</summary>
        internal string SourceRoot = string.Empty;
        /// <summary>ASSET-06：有效运行时资产根 CAAssets。</summary>
        internal string AssetRoot = string.Empty;
        /// <summary>ASSET-06：可选只读缓存探测句柄（仅查询本地/已配置缓存状态）。</summary>
        internal Assets.IArtifactCacheBackend ArtifactCacheBackend;
    }

    /// <summary>
    /// 一条资产详情（PROTOCOL.md 2.7）：通用字段 `path` / `kind` / `exists`，文件类附 `sizeBytes` /
    /// `modifiedUtc`，虚拟模块附 `library` / `sourcePath` / `sourceExists`，ASSET-06 清单产物纯加法附
    /// `assetGuid` / `sourceState` / `cacheStatus` / `productPath` / `productExists` / `importHash` /
    /// `importerId` / `readOnlyHint`。JSON 形状由这里的 <see cref="ToJson"/> 决定，三侧镜像按字段名逐字对齐。
    /// </summary>
    internal sealed class AssetDetails
    {
        internal string Path = string.Empty;
        internal string Kind = string.Empty;
        internal bool Exists;
        internal long? SizeBytes;
        internal DateTime? ModifiedUtc;
        internal string Library;
        internal string SourcePath;
        internal bool? SourceExists;
        internal string AssetGuid;
        internal string SourceState;
        internal string CacheStatus;
        internal string ProductPath;
        internal bool? ProductExists;
        internal string ImportHash;
        internal string ImporterId;
        internal string ReadOnlyHint;
        internal Dictionary<string, object> ImportSettings;

        internal Dictionary<string, object> ToJson()
        {
            var json = new Dictionary<string, object>
            {
                ["path"] = Path,
                ["kind"] = Kind,
                ["exists"] = Exists,
            };
            if (SizeBytes.HasValue)
            {
                json["sizeBytes"] = SizeBytes.Value;
            }
            if (ModifiedUtc.HasValue)
            {
                // ISO 8601 UTC（"O" 往返格式）：与 PROTOCOL.md 2.7 的 modifiedUtc 约定一致。
                json["modifiedUtc"] = ModifiedUtc.Value.ToUniversalTime().ToString("O", CultureInfo.InvariantCulture);
            }
            if (!string.IsNullOrEmpty(Library))
            {
                json["library"] = Library;
            }
            if (!string.IsNullOrEmpty(SourcePath))
            {
                json["sourcePath"] = SourcePath;
            }
            if (SourceExists.HasValue)
            {
                json["sourceExists"] = SourceExists.Value;
            }
            if (!string.IsNullOrEmpty(AssetGuid))
            {
                json["assetGuid"] = AssetGuid;
            }
            if (!string.IsNullOrEmpty(SourceState))
            {
                json["sourceState"] = SourceState;
            }
            if (!string.IsNullOrEmpty(CacheStatus))
            {
                json["cacheStatus"] = CacheStatus;
            }
            if (!string.IsNullOrEmpty(ProductPath))
            {
                json["productPath"] = ProductPath;
            }
            if (ProductExists.HasValue)
            {
                json["productExists"] = ProductExists.Value;
            }
            if (!string.IsNullOrEmpty(ImportHash))
            {
                json["importHash"] = ImportHash;
            }
            if (!string.IsNullOrEmpty(ImporterId))
            {
                json["importerId"] = ImporterId;
            }
            if (!string.IsNullOrEmpty(ReadOnlyHint))
            {
                json["readOnlyHint"] = ReadOnlyHint;
            }
            if (ImportSettings != null && ImportSettings.Count > 0)
            {
                json["importSettings"] = ImportSettings;
            }
            return json;
        }
    }

    /// <summary>
    /// 显示提供者：把一个资产投影成显示条目列表，并按自己的语义回答**详情**。默认实现只产一条且答 stat；
    /// 程序集展开 / 衍生物归组在这里产出多个条目（`path` 保持稳定标识），详情也由同一提供者回答 ——
    /// 后端只按 kind 找提供者转发，**不出现按 kind 分派字段的开关**。
    /// </summary>
    internal interface IDisplayProvider
    {
        IReadOnlyList<AssetEntry> Describe(AssetContext context);

        /// <summary>
        /// 回答一条详情请求；返回 null = 该提供者无法回答（后端转 `E_ASSET_DETAILS`，不静默造字段）。
        /// </summary>
        AssetDetails DescribeDetails(AssetDetailsContext context);
    }

    /// <summary>默认提供者：一文件一条目（`path` = 相对内容根路径、`kind` = 种类映射读数），详情答 stat。</summary>
    internal sealed class DefaultFileDisplayProvider : IDisplayProvider
    {
        internal static readonly DefaultFileDisplayProvider Shared = new DefaultFileDisplayProvider();

        public IReadOnlyList<AssetEntry> Describe(AssetContext context)
        {
            if (context == null || string.IsNullOrEmpty(context.RelativePath))
            {
                return Array.Empty<AssetEntry>();
            }
            var entry = new AssetEntry
            {
                Path = context.RelativePath,
                Kind = context.Kind,
            };
            return new[] { entry };
        }

        public AssetDetails DescribeDetails(AssetDetailsContext context)
        {
            if (context == null || !AssetDisplayProviders.IsSafeRelativePath(context.Path) ||
                string.IsNullOrEmpty(context.ContentRoot))
            {
                return null;
            }
            string fullPath = Path.Combine(context.ContentRoot,
                context.Path.Replace('/', Path.DirectorySeparatorChar));
            var info = new FileInfo(fullPath);
            if (!info.Exists)
            {
                // 真实文件不存在 = 非法/不存在的详情请求（PROTOCOL.md 2.7：不得用 exists:false 冒充）。
                return null;
            }
            var details = new AssetDetails
            {
                Path = context.Path,
                Kind = string.IsNullOrEmpty(context.Kind) ? AssetDisplayProviders.FileKind : context.Kind,
                Exists = true,
                SizeBytes = info.Length,
                ModifiedUtc = info.LastWriteTimeUtc,
            };
            ArtifactDisplayProvider.TryAttachManifestMetadata(details, context, bySourcePath: true);
            return details;
        }
    }

    /// <summary>
    /// 稀疏无源导入产物显示提供者（ASSET-06 D5）：回答 `texture-artifact` / `mesh-artifact` /
    /// `audio-artifact` / `artifact-readonly` 的 `asset-details`。
    /// 仅对 `<project>/AssetArtifacts.json` 中真实登记的条目允许返回 `exists: false`（`product-missing`）；
    /// 未登记或非法路径一律返回 null（由服务转 `E_ASSET_DETAILS`）。
    /// </summary>
    internal sealed class ArtifactDisplayProvider : IDisplayProvider
    {
        internal static readonly ArtifactDisplayProvider Shared = new ArtifactDisplayProvider();

        public IReadOnlyList<AssetEntry> Describe(AssetContext context)
        {
            if (context == null || string.IsNullOrEmpty(context.RelativePath))
                return Array.Empty<AssetEntry>();
            return new[] { new AssetEntry { Path = context.RelativePath, Kind = context.Kind } };
        }

        public AssetDetails DescribeDetails(AssetDetailsContext context)
        {
            if (context == null || !AssetDisplayProviders.IsSafeRelativePath(context.Path) ||
                string.IsNullOrWhiteSpace(context.ProjectRoot) ||
                !Assets.AssetArtifactManifest.Exists(context.ProjectRoot))
            {
                return null;
            }
            if (!Assets.AssetArtifactManifest.TryLoad(context.ProjectRoot, out var manifest, out _, out _))
                return null;

            var entry = manifest.FindByProductPath(context.Path);
            if (entry == null) return null;

            string assetRoot = !string.IsNullOrWhiteSpace(context.AssetRoot) ? context.AssetRoot : context.ContentRoot;
            string prodFull = !string.IsNullOrWhiteSpace(assetRoot)
                ? Path.Combine(assetRoot, entry.ProductPath.Replace('/', Path.DirectorySeparatorChar))
                : string.Empty;
            bool prodExists = !string.IsNullOrEmpty(prodFull) && File.Exists(prodFull);
            FileInfo prodInfo = prodExists ? new FileInfo(prodFull) : null;
            bool srcExists = Assets.AssetArtifactManifest.SourceExists(context.ProjectRoot, entry);

            var details = new AssetDetails
            {
                Path = context.Path,
                Kind = context.Kind,
                Exists = prodExists,
                SizeBytes = prodInfo?.Length,
                ModifiedUtc = prodInfo?.LastWriteTimeUtc,
            };
            PopulateFromEntry(details, entry, srcExists, prodExists, context.ArtifactCacheBackend);
            return details;
        }

        internal static void TryAttachManifestMetadata(AssetDetails details, AssetDetailsContext context, bool bySourcePath)
        {
            if (details == null || context == null || string.IsNullOrWhiteSpace(context.ProjectRoot) ||
                !Assets.AssetArtifactManifest.Exists(context.ProjectRoot))
                return;
            if (!Assets.AssetArtifactManifest.TryLoad(context.ProjectRoot, out var manifest, out _, out _))
                return;
            var entry = bySourcePath
                ? manifest.FindBySourcePath(context.Path) ?? manifest.FindByProductPath(context.Path)
                : manifest.FindByProductPath(context.Path);
            if (entry == null) return;

            string assetRoot = !string.IsNullOrWhiteSpace(context.AssetRoot) ? context.AssetRoot : context.ContentRoot;
            string prodFull = !string.IsNullOrWhiteSpace(assetRoot)
                ? Path.Combine(assetRoot, entry.ProductPath.Replace('/', Path.DirectorySeparatorChar))
                : string.Empty;
            bool prodExists = !string.IsNullOrEmpty(prodFull) && File.Exists(prodFull);
            bool srcExists = Assets.AssetArtifactManifest.SourceExists(context.ProjectRoot, entry);
            PopulateFromEntry(details, entry, srcExists, prodExists, context.ArtifactCacheBackend);
            TryAttachSourceImportSettings(details, context, entry.SourcePath);
        }

        private static void TryAttachSourceImportSettings(AssetDetails details, AssetDetailsContext context, string sourceRelPath)
        {
            if (details == null || context == null || string.IsNullOrWhiteSpace(context.ContentRoot) ||
                string.IsNullOrWhiteSpace(sourceRelPath))
                return;
            string ext = Path.GetExtension(sourceRelPath);
            if (!ext.Equals(".glb", StringComparison.OrdinalIgnoreCase) &&
                !ext.Equals(".gltf", StringComparison.OrdinalIgnoreCase) &&
                !ext.Equals(".obj", StringComparison.OrdinalIgnoreCase))
                return;
            try
            {
                string srcFull = Path.Combine(context.ContentRoot, sourceRelPath.Replace('/', Path.DirectorySeparatorChar));
                string metaFull = srcFull + ".meta";
                if (!File.Exists(metaFull))
                    return;
                var ms = Assets.Importers.ModelImportSettings.ReadFromMeta(metaFull);
                var dict = new Dictionary<string, object>
                {
                    ["importAsStatic"] = ms.ImportAsStatic,
                    ["importMeshes"] = ms.ImportMeshes,
                    ["importSkeleton"] = ms.ImportSkeleton,
                    ["importAnimations"] = ms.ImportAnimations,
                    ["importTextures"] = ms.ImportTextures,
                    ["scaleFactor"] = ms.ScaleFactor,
                };
                if (!string.IsNullOrWhiteSpace(ms.TargetSkeletonGuid))
                    dict["targetSkeletonGuid"] = ms.TargetSkeletonGuid;
                details.ImportSettings = dict;
            }
            catch (Exception) { }
        }

        private static void PopulateFromEntry(
            AssetDetails details,
            Assets.AssetArtifactEntry entry,
            bool srcExists,
            bool prodExists,
            Assets.IArtifactCacheBackend cacheBackend)
        {
            details.AssetGuid = entry.AssetGuid;
            details.SourcePath = entry.SourcePath;
            details.SourceExists = srcExists;
            details.ProductPath = entry.ProductPath;
            details.ProductExists = prodExists;
            details.ImportHash = entry.ImportHash;
            details.ImporterId = entry.ImporterId;
            details.SourceState = srcExists
                ? "with-source"
                : (prodExists ? "product-only" : "product-missing");
            details.CacheStatus = ProbeCacheStatus(entry, cacheBackend);
            if (!srcExists)
            {
                details.ReadOnlyHint = $"只读导入产物（缺失源文件 CAResources/{entry.SourcePath}，请拉取源文件后修改）";
            }
        }

        private static string ProbeCacheStatus(Assets.AssetArtifactEntry entry, Assets.IArtifactCacheBackend backend)
        {
            if (backend == null) return "unknown";
            var key = new Assets.ArtifactCacheKey(entry.Platform, entry.AssetGuid, entry.ImportHash);
            if (!key.IsValid()) return "unknown";
            try
            {
                return ProbeLocalCacheStatus(key, backend);
            }
            catch (Exception)
            {
                return "unavailable";
            }
        }

        private static string ProbeLocalCacheStatus(Assets.ArtifactCacheKey key, Assets.IArtifactCacheBackend backend)
        {
            // Avoid blocking the editor main thread with network probes inside synchronous asset-details;
            // unwrap CompositeArtifactCache and query fast local filesystem layers inline.
            if (backend is Assets.FileSystemArtifactCache fsCache)
                return fsCache.Exists(key, System.Threading.CancellationToken.None) ? "hit" : "miss";
            if (backend is Assets.CompositeArtifactCache composite)
            {
                string l1 = ProbeLocalCacheStatus(key, composite.Level1);
                if (l1 == "hit") return "hit";
                if (composite.Level2 != null)
                {
                    string l2 = ProbeLocalCacheStatus(key, composite.Level2);
                    if (l2 == "hit") return "hit";
                    if (l1 == "miss" && l2 == "unknown") return "miss";
                    if (l2 == "miss") return "miss";
                }
                return l1;
            }
            return "unknown";
        }
    }

    /// <summary>
    /// 按种类 + 路径注册的提供者表 + 扩展名到种类的映射（design D4 / editor-code-source-display D1）。
    ///
    /// 取用顺序：**精确 (kind, path) → 种类默认（path 空）→ 默认提供者**。没登记的种类落默认提供者；
    /// 未知扩展名落 `file` 种类而不是报错（资产根里出现新物时浏览器不该整体失败）。
    ///
    /// unified-content-resource-model D5：**产物按 kind 隐藏**（`IsProductKind`：shader-library / script /
    /// texture / mesh）—— 隐藏依据是种类，不是扩展名白名单；未知扩展名（.hdr/.fbx/.txt …）落 `file`
    /// 保留显示，MUST NOT 静默丢。
    /// </summary>
    internal static class AssetDisplayProviders
    {
        internal const string FileKind = "file";
        internal const string ShaderLibraryKind = "shader-library";
        internal const string CSharpScriptKind = "csharp-script";
        /// <summary>shLib 编译模块的虚拟子条目种类（asset-browser-v2 D3；path = 库文件名/源路径）。</summary>
        internal const string ShaderModuleKind = EditorProtocol.AssetKindShaderModule;
        /// <summary>脚本产物（`GameScripts.dll`）的种类：与 shLib 同级 —— 产物、不进树。</summary>
        internal const string ScriptKind = "script";
        internal const string TextureKind = "texture";
        internal const string MeshKind = "mesh";
        internal const string ModelKind = "model";
        internal const string SkeletonKind = "skeleton";
        internal const string AnimationKind = "animation";
        internal const string ResourceKind = "resource";
        internal const string TextureArtifactKind = EditorProtocol.AssetKindTextureArtifact;
        internal const string MeshArtifactKind = EditorProtocol.AssetKindMeshArtifact;
        internal const string AudioArtifactKind = EditorProtocol.AssetKindAudioArtifact;
        internal const string SkeletonArtifactKind = EditorProtocol.AssetKindSkeletonArtifact;
        internal const string AnimationArtifactKind = EditorProtocol.AssetKindAnimationArtifact;
        internal const string ArtifactReadonlyKind = EditorProtocol.AssetKindArtifactReadonly;

        internal static bool IsArtifactKind(string kind) =>
            kind == TextureArtifactKind || kind == MeshArtifactKind ||
            kind == AudioArtifactKind || kind == SkeletonArtifactKind ||
            kind == AnimationArtifactKind || kind == ArtifactReadonlyKind;

        internal static string ArtifactKindForExtension(string extension)
        {
            string ext = (extension ?? string.Empty).ToLowerInvariant();
            return ext switch
            {
                ".tex" => TextureArtifactKind,
                ".mesh" => MeshArtifactKind,
                ".skel" => SkeletonArtifactKind,
                ".anim" => AnimationArtifactKind,
                ".aud" => AudioArtifactKind,
                _ => ArtifactReadonlyKind,
            };
        }

        /// <summary>产物种类（unified-content-resource-model D5：不进源文件夹树）。</summary>
        private static readonly HashSet<string> s_productKinds = new HashSet<string>(StringComparer.Ordinal)
        {
            ShaderLibraryKind, ScriptKind, TextureKind, MeshKind,
        };

        /// <summary>种类默认提供者（`Register(kind, provider)`，path 空）。</summary>
        private static readonly Dictionary<string, IDisplayProvider> s_providers =
            new Dictionary<string, IDisplayProvider>(StringComparer.Ordinal);

        /// <summary>精确 (kind, path) 绑定。</summary>
        private static readonly Dictionary<(string Kind, string Path), IDisplayProvider> s_pathProviders =
            new Dictionary<(string Kind, string Path), IDisplayProvider>();

        /// <summary>注册显示资源：路径不一定出现在资产根枚举里（C# 的 dll 在 bin/），枚举时逐条引入。</summary>
        private static readonly List<DisplayResource> s_displayResources = new List<DisplayResource>();
        private static readonly HashSet<(string Kind, string Path)> s_displayResourceKeys =
            new HashSet<(string Kind, string Path)>();

        /// <summary>一条注册显示资源（种类 + 路径 + 提供者）。</summary>
        internal sealed class DisplayResource
        {
            internal string Kind = string.Empty;
            internal string Path = string.Empty;
            internal IDisplayProvider Provider;
        }

        // 种类映射：键是扩展名的小写形式（比对时不区分大小写，`.shLib` / `.SHLIB` 同一种）。
        // 产物：.shLib（着色器库）/ .dll（脚本程序集）/ .tex（贴图）/ .mesh（网格）—— 由 IsProductKind 隐藏。
        // 源：.cs → csharp-source、.slang → shader-source（.slang 在内容根里就是源文件叶子，直接枚举得到）；
        // 其余（.res 数据型资产，以及 .hdr/.fbx/.hlsl/.hslang/.txt 这类未知/未归类的）落 file 保留。
        private static readonly Dictionary<string, string> s_kinds =
            new Dictionary<string, string>(StringComparer.Ordinal)
            {
                [".shlib"] = ShaderLibraryKind,
                [".dll"] = ScriptKind,
                [".tex"] = TextureKind,
                [".mesh"] = MeshKind,
                [".skel"] = SkeletonKind,
                [".anim"] = AnimationKind,
                [".gltf"] = ModelKind,
                [".glb"] = ModelKind,
                [".res"] = ResourceKind,
                [".aud"] = "audio",
                [".cs"] = EditorProtocol.AssetKindCSharpSource,
                [".slang"] = EditorProtocol.AssetKindShaderSource,
            };

        /// <summary>该种类是不是**产物**（不进源文件夹树；见 D5）。</summary>
        internal static bool IsProductKind(string kind)
        {
            return !string.IsNullOrEmpty(kind) && s_productKinds.Contains(kind);
        }

        /// <summary>按种类登记提供者（等价于 path 空的种类默认；v2 的程序集 / 缩略图提供者从这里注册）。</summary>
        internal static void Register(string kind, IDisplayProvider provider)
        {
            Register(kind, string.Empty, provider);
        }

        /// <summary>
        /// 按种类 + 路径登记提供者（path 空＝种类默认）。同键再登记 = 替换；字符串按序数比对
        /// （Windows 侧路径已由枚举/注册点统一成正斜杠形式）。
        /// </summary>
        internal static void Register(string kind, string path, IDisplayProvider provider)
        {
            if (string.IsNullOrEmpty(kind) || provider == null)
            {
                return;
            }
            string keyPath = NormalizeProviderPath(path);
            if (keyPath.Length == 0)
            {
                s_providers[kind] = provider;
                return;
            }
            s_pathProviders[(kind, keyPath)] = provider;
        }

        /// <summary>
        /// 注册一个「显示资源」：既按精确 (kind, path) 绑定提供者，又登记进枚举引入表 —— 该路径即使不在
        /// 资产根里（dll 在 bin/），浏览器也会额外对它调 Describe 引入条目。同键重复注册只算一次。
        /// </summary>
        internal static void RegisterDisplayResource(string kind, string path, IDisplayProvider provider)
        {
            if (string.IsNullOrEmpty(kind) || string.IsNullOrEmpty(path) || provider == null)
            {
                return;
            }
            string keyPath = NormalizeProviderPath(path);
            if (keyPath.Length == 0)
            {
                return;
            }
            Register(kind, keyPath, provider);
            if (!s_displayResourceKeys.Add((kind, keyPath)))
            {
                return;
            }
            s_displayResources.Add(new DisplayResource { Kind = kind, Path = keyPath, Provider = provider });
        }

        /// <summary>枚举时要额外引入的注册显示资源（按注册顺序）。</summary>
        internal static IReadOnlyList<DisplayResource> DisplayResources => s_displayResources;

        /// <summary>取该种类 + 路径的提供者：精确 (kind,path) → 种类默认 → 默认提供者。</summary>
        internal static IDisplayProvider Resolve(string kind, string path)
        {
            if (!string.IsNullOrEmpty(kind))
            {
                if (IsArtifactKind(kind))
                {
                    return ArtifactDisplayProvider.Shared;
                }
                string keyPath = NormalizeProviderPath(path);
                if (keyPath.Length != 0 &&
                    s_pathProviders.TryGetValue((kind, keyPath), out IDisplayProvider exact))
                {
                    return exact;
                }
                if (s_providers.TryGetValue(kind, out IDisplayProvider byKind))
                {
                    return byKind;
                }
            }
            return DefaultFileDisplayProvider.Shared;
        }

        /// <summary>取该种类的提供者（path 空）：精确→种类默认→默认提供者链的退化形态。</summary>
        internal static IDisplayProvider Resolve(string kind)
        {
            return Resolve(kind, string.Empty);
        }

        /// <summary>扩展名 → 种类；未知扩展名（含没有扩展名）落 `file`。</summary>
        internal static string KindOf(string extension)
        {
            if (string.IsNullOrEmpty(extension))
            {
                return FileKind;
            }
            string key = extension.ToLowerInvariant();
            return s_kinds.TryGetValue(key, out string kind) ? kind : FileKind;
        }

        private static string NormalizeProviderPath(string path)
        {
            if (string.IsNullOrEmpty(path))
            {
                return string.Empty;
            }
            string normalized = path.Replace('\\', '/');
            while (normalized.StartsWith("./", StringComparison.Ordinal))
            {
                normalized = normalized.Substring(2);
            }
            return normalized.Trim('/');
        }

        /// <summary>
        /// 详情请求的路径安全判据（PROTOCOL.md 2.7「路径非法」）：必须是相对路径 —— 非空、不是绝对路径、
        /// 无盘符冒号 / 反斜杠、无 `.`/`..` 空段。提供者据此拒绝越界路径，不把文件系统查询打到内容根之外。
        /// </summary>
        internal static bool IsSafeRelativePath(string path)
        {
            if (string.IsNullOrEmpty(path) || path[0] == '/' || path.IndexOf(':') >= 0 ||
                path.IndexOf('\\') >= 0)
            {
                return false;
            }
            foreach (char ch in path)
            {
                if (ch < 0x20 || ch > 0x7E)
                {
                    return false;
                }
            }
            string[] segments = path.Split('/');
            foreach (string segment in segments)
            {
                if (segment.Length == 0 || segment == "." || segment == "..")
                {
                    return false;
                }
            }
            return true;
        }
    }

    /// <summary>
    /// 源显示的门控与**生产注册点**（editor-code-source-display D1 / D4；unified-content-resource-model D4 / D6）。
    ///
    /// 门控 `CASCADED_EDITOR_SOURCE_DISPLAY=off`（默认 on，登记 CSharpHost/README）：off 时**不做任何源显示
    /// 注册**（不扫 shLib、不产 shader-source-missing、不产略去标记；内容根里的源文件叶子照旧由枚举得到）。
    ///
    /// 生产注册点**钉死真实路径**：`(shader-library, "VulkanShaderLibrary.shLib")` /
    /// `(shader-library, "D3D12ShaderLibrary.shLib")` 绑 `ShaderSourceDisplayProvider`（shLib 在资源根，
    /// 源映射写相对内容根的 path）；`(csharp-script, "GameScripts.dll")` 作为注册显示资源引入 ——
    /// unified-content-resource-model D4：游戏程序集取代旧的 `Scripting.Managed.dll`，引擎 .cs 不再显示。
    /// </summary>
    internal static class EditorSourceDisplay
    {
        internal const string OffValue = "off";
        internal const string VulkanShaderLibraryPath = "VulkanShaderLibrary.shLib";
        internal const string D3D12ShaderLibraryPath = "D3D12ShaderLibrary.shLib";
        /// <summary>注册的 C# 显示资源路径：**游戏程序集**（unified-content-resource-model D4）。</summary>
        internal const string CSharpAssemblyPath = "GameScripts.dll";

        private static bool s_providersInstalled;

        /// <summary>开关读数：默认 on；只有值等于 `off`（不区分大小写）才关。每次枚举都会重读。</summary>
        internal static bool Enabled =>
            !string.Equals(Environment.GetEnvironmentVariable("CASCADED_EDITOR_SOURCE_DISPLAY"), OffValue,
                StringComparison.OrdinalIgnoreCase);

        /// <summary>
        /// 按当前开关注册源显示（幂等）。off 时什么都不注册并返回 false —— 之后即使把开关翻回 on 也不会有
        /// 半注册状态（注册全部集中在一次调用里）。
        /// </summary>
        internal static bool EnsureRegistered()
        {
            if (!Enabled)
            {
                return false;
            }
            if (s_providersInstalled)
            {
                return true;
            }
            s_providersInstalled = true;
            // 三个源显示资源都走**注册显示资源**（不只是精确 (kind,path) 绑定）：
            // 旧模型里 shLib 在资产根里、会被枚举到，精确绑定就能命中；unified-content-resource-model 起枚举根
            // 换成内容根 CAResources，shLib 是 ② 产物、不进树 —— 不注册成显示资源的话，枚举根本不会调它们的
            // Describe，`shader-source` / `shader-source-missing` 一条都不会产出（实测：TestCodeSourceDisplay
            // 条目数 6 ≠ 7 就是这条）。注册显示资源的语义正是「该路径不在枚举范围里也额外调 Describe」。
            AssetDisplayProviders.RegisterDisplayResource(AssetDisplayProviders.ShaderLibraryKind,
                VulkanShaderLibraryPath, ShaderSourceDisplayProvider.Shared);
            AssetDisplayProviders.RegisterDisplayResource(AssetDisplayProviders.ShaderLibraryKind,
                D3D12ShaderLibraryPath, ShaderSourceDisplayProvider.Shared);
            AssetDisplayProviders.RegisterDisplayResource(AssetDisplayProviders.CSharpScriptKind, CSharpAssemblyPath,
                CSharpSourceDisplayProvider.Shared);
            // asset-browser-v2 1.1：模块条目的详情也归 shader 提供者回答。按 kind 注册（path 空）后，
            // `asset-details` 的「按 kind 找提供者」路由就能找到它 —— 后端不需要认识 shader-module。
            AssetDisplayProviders.Register(EditorProtocol.AssetKindShaderModule, ShaderSourceDisplayProvider.Shared);
            return true;
        }
    }
}
