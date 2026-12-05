// editor-code-source-display 2.1 / 5.3：shader-library 的源显示提供者（design D2 / D3 / D5）。
//
// 契约（AssetDisplay.cs）：提供者**纯投影** —— 不碰文件系统、不调门面。shLib 字节里的源路径串由主线程
// （EditorService）读出来、映射到**内容根** `CAResources/<源路径>.slang`，源文件是否存在也在那里填进
// `AssetContext.SourceFiles`；这里只把这些信息投影成 {path, kind} 条目。
// unified-content-resource-model D6：path 一律相对内容根（`Shaders/Alpha.slang`），不再带 `CAResources/` 前缀。
//
// 本提供者**不产 shLib 自身条目**：代码型资产只显源文件（用户裁定「隐程序集显源」）。缺源文件的历史路径
// 仍产条目（kind=shader-source-missing），不静默跳过；两个 shLib 的源条目由 `EnumerateAssets` 按 path 去重。
//
// asset-browser-v2 D3（纯加法）：在源条目之外**新增**每个编译模块一条虚拟子条目
//（`path` = `<库文件名>/<源路径>`、`kind` = shader-module）。平铺源条目与缺源条目一律不动；不产库文件条目
//（库目录由前端按 path 前缀派生）。详情也由本提供者回答（library / sourcePath / sourceExists）。
using System;
using System.Collections.Generic;
using System.IO;

namespace Scripting.Managed.Editor
{
    /// <summary>
    /// shader-library → shader-source 条目：`path` = 相对**内容根**（`Shaders/FinalBlit.slang`）、
    /// `kind` = shader-source；源文件不存在时 `kind` = shader-source-missing（条目仍产出）。
    /// </summary>
    internal sealed class ShaderSourceDisplayProvider : IDisplayProvider
    {
        internal static readonly ShaderSourceDisplayProvider Shared = new ShaderSourceDisplayProvider();

        public IReadOnlyList<AssetEntry> Describe(AssetContext context)
        {
            if (context == null || context.SourceFiles == null || context.SourceFiles.Count == 0)
            {
                return Array.Empty<AssetEntry>();
            }
            var entries = new List<AssetEntry>(context.SourceFiles.Count * 2);
            foreach (AssetSourceFile source in context.SourceFiles)
            {
                if (source == null || string.IsNullOrEmpty(source.Path))
                {
                    continue;
                }
                // 缺源的历史路径用 kind 变体表达（PROTOCOL.md 2.6）：仍产条目，调用方从 path 就能看到略去了什么。
                entries.Add(new AssetEntry
                {
                    Path = source.Path,
                    Kind = source.Exists
                        ? EditorProtocol.AssetKindShaderSource
                        : EditorProtocol.AssetKindShaderSourceMissing,
                });
                // asset-browser-v2 D3：模块虚拟子条目（纯加法）。库文件名取注册路径（context.RelativePath
                // = `VulkanShaderLibrary.shLib`），源路径与平铺源条目同一基准（相对内容根）。
                if (!string.IsNullOrEmpty(context.RelativePath))
                {
                    entries.Add(new AssetEntry
                    {
                        Path = context.RelativePath + "/" + source.Path,
                        Kind = EditorProtocol.AssetKindShaderModule,
                    });
                }
            }
            return entries;
        }

        /// <summary>
        /// 模块条目的详情（PROTOCOL.md 2.7）：`path` = `<库文件名>/<源路径>`，回答所属库、源路径与源存在性。
        /// 虚拟路径不对应磁盘文件，所以不给 sizeBytes / modifiedUtc；`exists` = 源文件是否存在。
        /// path 形状不对 / 源路径越界 → null（后端转 `E_ASSET_DETAILS`）。
        /// </summary>
        public AssetDetails DescribeDetails(AssetDetailsContext context)
        {
            if (context == null || context.Kind != EditorProtocol.AssetKindShaderModule)
            {
                return null;
            }
            int slash = context.Path.IndexOf('/');
            if (slash <= 0 || slash == context.Path.Length - 1)
            {
                return null;
            }
            string library = context.Path.Substring(0, slash);
            string sourcePath = context.Path.Substring(slash + 1);
            if (!library.EndsWith(".shLib", StringComparison.OrdinalIgnoreCase) ||
                !AssetDisplayProviders.IsSafeRelativePath(sourcePath))
            {
                return null;
            }
            bool sourceExists = false;
            if (!string.IsNullOrEmpty(context.ContentRoot))
            {
                sourceExists = File.Exists(Path.Combine(context.ContentRoot,
                    sourcePath.Replace('/', Path.DirectorySeparatorChar)));
            }
            return new AssetDetails
            {
                Path = context.Path,
                Kind = EditorProtocol.AssetKindShaderModule,
                Exists = sourceExists,
                Library = library,
                SourcePath = sourcePath,
                SourceExists = sourceExists,
            };
        }
    }
}
