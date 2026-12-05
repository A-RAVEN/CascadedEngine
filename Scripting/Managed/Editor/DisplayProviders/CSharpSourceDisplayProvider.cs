// editor-code-source-display 2.2 / 5.3：csharp-script 的源显示提供者（design D2 / D3 / D5）。
//
// 契约（AssetDisplay.cs）：提供者**纯投影** —— 不碰文件系统、不调门面。dll 元数据不存源路径，所以
// **内容根 CAResources 里用户 `*.cs`** 的扫描（排除 `obj/` / `bin/`）由主线程（EditorService）做完，
// 源文件列表在那里填进 `AssetContext.SourceFiles`；这里只投影成 {path, kind} 条目。
// unified-content-resource-model D2 / D6：扫描根从 `Scripting/` 换成内容根，path 一律相对内容根
//（`Game/GameEntry.cs`，删「相对工程根」基准）；引擎 .cs 留在 `Scripting/Managed`，不显示。
//
// 本提供者**不产 dll 自身条目**（「隐程序集显源」）。128 个生成绑定源（`out/build/<preset>/codegen/bindings`）
// 是引擎构建产物、不在内容根里，本批不显示，但**明示略去 + 给取回目录**：主线程把该目录（相对工程根）
// 填进 `AssetContext.OmittedSourceDirectories`，这里投影成 `kind`=source-omitted 的标记条目，不静默隐藏
//（PROTOCOL.md 2.6）。
using System;
using System.Collections.Generic;

namespace Scripting.Managed.Editor
{
    /// <summary>
    /// csharp-script → csharp-source 条目：`path` = 相对**内容根**（`Game/GameEntry.cs`）、
    /// `kind` = csharp-source；另产一条 source-omitted 标记条目承载「生成绑定源已略去」的取回目录。
    /// </summary>
    internal sealed class CSharpSourceDisplayProvider : IDisplayProvider
    {
        internal static readonly CSharpSourceDisplayProvider Shared = new CSharpSourceDisplayProvider();

        public IReadOnlyList<AssetEntry> Describe(AssetContext context)
        {
            if (context == null)
            {
                return Array.Empty<AssetEntry>();
            }
            var entries = new List<AssetEntry>();
            if (context.SourceFiles != null)
            {
                foreach (AssetSourceFile source in context.SourceFiles)
                {
                    if (source == null || string.IsNullOrEmpty(source.Path))
                    {
                        continue;
                    }
                    entries.Add(new AssetEntry
                    {
                        Path = source.Path,
                        Kind = EditorProtocol.AssetKindCSharpSource,
                    });
                }
            }
            if (context.OmittedSourceDirectories != null)
            {
                foreach (string directory in context.OmittedSourceDirectories)
                {
                    if (string.IsNullOrEmpty(directory))
                    {
                        continue;
                    }
                    entries.Add(new AssetEntry
                    {
                        Path = directory,
                        Kind = EditorProtocol.AssetKindSourceOmitted,
                    });
                }
            }
            return entries;
        }

        /// <summary>
        /// 详情（PROTOCOL.md 2.7）：`csharp-source` 是真实文件 → 交给默认提供者答 stat；
        /// `source-omitted` 是取回目录标记（不是文件）→ 本提供者不回答（后端转 `E_ASSET_DETAILS`）。
        /// </summary>
        public AssetDetails DescribeDetails(AssetDetailsContext context)
        {
            if (context == null || context.Kind != EditorProtocol.AssetKindCSharpSource)
            {
                return null;
            }
            return DefaultFileDisplayProvider.Shared.DescribeDetails(context);
        }
    }
}
