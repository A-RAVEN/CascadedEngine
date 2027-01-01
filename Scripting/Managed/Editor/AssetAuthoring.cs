using System;
using System.Collections.Generic;
using System.Linq;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Editor;

internal static class AssetAuthoring
{
    internal static object Execute(EditorClient client, EditorCommand command, string assetRoot, string sourceRoot, bool splitRoots)
    {
        var (generation, items, extensions) = GeneratedAssetCodec.MenuSnapshot();
        string PickRoot(string relativePath) => splitRoots
            ? EditorService.ResolveOwningRoot(assetRoot, sourceRoot, relativePath, preferAssets: true)
            : sourceRoot;

        switch (command.AssetAction)
        {
            case "catalog":
            {
                var labels = new Dictionary<string, string>();
                foreach (var key in command.Paths)
                {
                    if (!items.Any(c => key.EndsWith(c.Extension, StringComparison.OrdinalIgnoreCase))) continue;
                    try
                    {
                        var codec = AssetDatabase.DescribeSource(PickRoot(key), key);
                        if (codec.Menu != null) labels[key] = codec.Id;
                    }
                    catch (Exception) { /* Keep malformed files visible. Select reports the specific error. */ }
                }
                var merged = new List<object>();
                foreach (var (creator, source) in AssetTypeCapabilities.Snapshot())
                {
                    var d = creator.Descriptor;
                    merged.Add(new
                    {
                        typeId = d.TypeId,
                        version = 1,
                        extension = d.Extension,
                        menu = d.Menu,
                        icon = d.Icon,
                        category = d.Category,
                        defaultName = d.DefaultName,
                        isDirectory = d.IsDirectory,
                        targetRoot = d.TargetRoot == AssetTargetRoot.SourceFiles ? "source" : "assets",
                        source,
                    });
                }
                foreach (var c in items)
                {
                    merged.Add(new
                    {
                        typeId = c.Id,
                        version = c.Version,
                        extension = c.Extension,
                        menu = c.Menu,
                        icon = c.Icon ?? "◇",
                        category = "项目资产",
                        defaultName = "NewAsset",
                        isDirectory = false,
                        targetRoot = "assets",
                        source = "declared",
                    });
                }
                return new
                {
                    generation,
                    extensions,
                    items = merged,
                    labels,
                };
            }
            case "create":
            {
                string targetRoot = sourceRoot;
                bool autoCreateParent = false;
                if (splitRoots)
                {
                    var creator = AssetTypeCapabilities.Find(command.TypeId, out _);
                    if (creator != null)
                    {
                        if (creator.Descriptor.IsDirectory)
                        {
                            targetRoot = string.IsNullOrWhiteSpace(command.Directory)
                                ? assetRoot
                                : EditorService.ResolveOwningRoot(assetRoot, sourceRoot, command.Directory, preferAssets: true);
                        }
                        else
                        {
                            targetRoot = creator.Descriptor.TargetRoot == AssetTargetRoot.SourceFiles ? sourceRoot : assetRoot;
                        }
                    }
                    else
                    {
                        // Declared [GameAsset] (.mat / .cue / .mix) belongs in CAAssets.
                        targetRoot = assetRoot;
                    }
                    // If user right-clicked a folder that exists in the sibling root, allow creating the matching folder in targetRoot.
                    if (!string.IsNullOrWhiteSpace(command.Directory))
                    {
                        string dirRel = command.Directory.Replace('/', System.IO.Path.DirectorySeparatorChar);
                        string siblingRoot = ReferenceEquals(targetRoot, assetRoot) ? sourceRoot : assetRoot;
                        if (System.IO.Directory.Exists(System.IO.Path.Combine(siblingRoot, dirRel)))
                            autoCreateParent = true;
                    }
                }
                string created = ImGuiEditorShell.CreateAsset(targetRoot, command, autoCreateParent);
                return new { path = created };
            }
            case "rename":
            {
                string renamed = ImGuiEditorShell.RenameAsset(PickRoot(command.DetailPath), command.DetailPath, command.NewName);
                return new { path = renamed };
            }
            case "move":
            {
                string ownerRoot = PickRoot(command.DetailPath);
                if (splitRoots && !string.IsNullOrWhiteSpace(command.Directory))
                {
                    string dirRel = command.Directory.Replace('/', System.IO.Path.DirectorySeparatorChar);
                    string siblingRoot = string.Equals(ownerRoot, assetRoot, StringComparison.OrdinalIgnoreCase) ? sourceRoot : assetRoot;
                    string targetDirInOwner = System.IO.Path.Combine(ownerRoot, dirRel);
                    if (!System.IO.Directory.Exists(targetDirInOwner) &&
                        System.IO.Directory.Exists(System.IO.Path.Combine(siblingRoot, dirRel)))
                        System.IO.Directory.CreateDirectory(targetDirInOwner);
                }
                string moved = ImGuiEditorShell.MoveAsset(ownerRoot, command.DetailPath, command.Directory);
                return new { path = moved };
            }
            case "delete":
            {
                ImGuiEditorShell.DeleteAsset(PickRoot(command.DetailPath), command.DetailPath);
                return new { path = command.DetailPath };
            }
            case "reveal":
            {
                var (absPath, revealed) = ImGuiEditorShell.RevealAsset(PickRoot(command.DetailPath), command.DetailPath);
                return new { path = absPath, revealed };
            }
            case "drag":
                if (generation != command.Generation || !ImGuiEditorShell.EmbeddedAssetPanel)
                    throw new InvalidOperationException("未启用或失效的拖动");
                // Preserve the asset's ACTUAL owning root (CAAssets for .scene/.mesh/.skel/.anim, CAResources for .obj/.glb in split-root projects);
                // ImGuiEditorShell.Drag pairs it with project identity for the cross-panel ticket handshake.
                string dragOwnerRoot = PickRoot(command.DetailPath);
                return ImGuiEditorShell.Drag(client, command, dragOwnerRoot);
            case "select":
                if (command.Sequence <= client.AssetSequence || generation != command.Generation)
                    throw new InvalidOperationException("资产选择已过期");
                client.AssetSequence = command.Sequence;
                string type = ImGuiEditorShell.InspectAsset(PickRoot(command.DetailPath), command.DetailPath);
                return new { path = command.DetailPath, typeId = type, sequence = command.Sequence };
            case "reimport-artifact":
                return ExecuteReimportArtifact(command.DetailPath, assetRoot, sourceRoot);
            case "sync-artifact":
                return ExecuteSyncArtifact(command.DetailPath, command.Force, assetRoot, sourceRoot);
            case "extract-subasset":
                return ExecuteExtractSubAsset(command.DetailPath, command.Directory, command.NewName ?? command.LeafName, assetRoot, sourceRoot);
            default:
                throw new InvalidOperationException("此资产操作未启用");
        }
    }

    private static string ResolveProjectRootForAction(string assetRoot, string sourceRoot)
    {
        string envProj = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT");
        if (!string.IsNullOrWhiteSpace(envProj) && System.IO.Directory.Exists(envProj))
            return System.IO.Path.TrimEndingDirectorySeparator(System.IO.Path.GetFullPath(envProj));
        string probe = !string.IsNullOrWhiteSpace(sourceRoot) ? sourceRoot : assetRoot;
        return !string.IsNullOrWhiteSpace(probe)
            ? System.IO.Path.GetDirectoryName(System.IO.Path.TrimEndingDirectorySeparator(System.IO.Path.GetFullPath(probe)))
            : string.Empty;
    }

    internal static object ExecuteReimportArtifact(string rawPath, string assetRoot, string sourceRoot, EditorAssetReimporter reimporterOverride = null, bool? playBusyOverride = null)
    {
        if (playBusyOverride ?? ImGuiEditorShell.IsPlayBusy)
            throw new InvalidOperationException("试玩期间不可重新导入资产");
        if (string.IsNullOrWhiteSpace(rawPath) || !AssetDisplayProviders.IsSafeRelativePath(rawPath))
            throw new InvalidOperationException($"非法资产路径：{rawPath}");

        string normPath = rawPath.Trim().Replace('\\', '/');
        string projectRoot = ResolveProjectRootForAction(assetRoot, sourceRoot);
        AssetArtifactEntry manifestEntry = null;
        if (!string.IsNullOrWhiteSpace(projectRoot) && AssetArtifactManifest.Exists(projectRoot) &&
            AssetArtifactManifest.TryLoad(projectRoot, out var manifest, out _, out _))
        {
            manifestEntry = manifest.FindByProductPath(normPath) ?? manifest.FindBySourcePath(normPath);
        }

        string sourceRel = manifestEntry != null ? manifestEntry.SourcePath : normPath;
        if (manifestEntry != null && !AssetArtifactManifest.SourceExists(projectRoot, manifestEntry))
        {
            throw new InvalidOperationException(
                $"只读导入产物 \"{manifestEntry.ProductPath}\" 无法本地重新导入：本地缺少源文件 CAResources/{manifestEntry.SourcePath}，请先拉取源文件后再执行重新导入");
        }

        if (string.IsNullOrWhiteSpace(sourceRoot) ||
            !System.IO.File.Exists(System.IO.Path.Combine(sourceRoot, sourceRel.Replace('/', System.IO.Path.DirectorySeparatorChar))))
        {
            throw new InvalidOperationException($"找不到可重新导入的源文件：CAResources/{sourceRel}");
        }

        string ext = System.IO.Path.GetExtension(sourceRel);
        if (AssetTypeCapabilities.FindReimporterForExtension(ext) == null)
            throw new InvalidOperationException($"没有为源文件后缀 {ext} 注册自动重导入器：{sourceRel}");

        var reimporter = reimporterOverride ?? EditorService.AssetReimporter;
        if (reimporter == null)
            throw new InvalidOperationException("资产重导器未就绪");

        reimporter.RequestReimportSource(sourceRel);
        return new { path = normPath, message = $"已提交后台重新导入：{sourceRel}" };
    }

    internal static object ExecuteSyncArtifact(string rawPath, bool force, string assetRoot, string sourceRoot, EditorAssetReimporter reimporterOverride = null, bool? playBusyOverride = null)
    {
        if (playBusyOverride ?? ImGuiEditorShell.IsPlayBusy)
            throw new InvalidOperationException("试玩期间不可拉取同步资产");
        if (string.IsNullOrWhiteSpace(rawPath) || !AssetDisplayProviders.IsSafeRelativePath(rawPath))
            throw new InvalidOperationException($"非法资产路径：{rawPath}");

        string normPath = rawPath.Trim().Replace('\\', '/');
        string projectRoot = ResolveProjectRootForAction(assetRoot, sourceRoot);
        if (string.IsNullOrWhiteSpace(projectRoot) || !AssetArtifactManifest.Exists(projectRoot))
            throw new InvalidOperationException("当前工程未包含 AssetArtifacts.json 清单，无法从产物缓存拉取");

        var manifest = AssetArtifactManifest.Load(projectRoot);
        var entry = manifest.FindByProductPath(normPath) ?? manifest.FindBySourcePath(normPath);
        if (entry == null)
            throw new InvalidOperationException($"AssetArtifacts.json 中未登记该导入产物：{normPath}");

        var reimporter = reimporterOverride ?? EditorService.AssetReimporter;
        if (reimporter == null)
            throw new InvalidOperationException("资产缓存水合器未就绪");

        reimporter.RequestSyncArtifact(entry.ProductPath, force);
        return new { path = entry.ProductPath, message = $"已提交后台缓存拉取：{entry.ProductPath}" };
    }

    /// <summary>
    /// 提取受管子资产为独立可编辑用户副本（ANIM-01 D5）：
    /// 复制到受管 `.imported/` 目录之外的 `CAAssets/` 路径，绝不登记进 `AssetArtifacts.json`，
    /// 后续源重导或 I2 差集清理永不覆盖或删除该副本。
    /// </summary>
    internal static object ExecuteExtractSubAsset(
        string rawSubProductPath,
        string targetDirectory,
        string targetFileName,
        string assetRoot,
        string sourceRoot)
    {
        if (string.IsNullOrWhiteSpace(rawSubProductPath) || !AssetDisplayProviders.IsSafeRelativePath(rawSubProductPath))
            throw new InvalidOperationException($"非法子资产路径：{rawSubProductPath}");

        string normSrc = rawSubProductPath.Trim().Replace('\\', '/');
        string srcFull = AssetDatabase.AuthoringPath(assetRoot, normSrc);
        if (!System.IO.File.Exists(srcFull))
            throw new System.IO.FileNotFoundException($"找不到要提取的子资产：{normSrc}", srcFull);

        string srcExt = System.IO.Path.GetExtension(normSrc);
        string defaultLeaf = System.IO.Path.GetFileNameWithoutExtension(normSrc);
        string leaf = string.IsNullOrWhiteSpace(targetFileName) ? defaultLeaf : targetFileName.Trim();
        if (!string.IsNullOrEmpty(srcExt) && !leaf.EndsWith(srcExt, StringComparison.OrdinalIgnoreCase))
            leaf += srcExt;

        string destDir;
        if (!string.IsNullOrWhiteSpace(targetDirectory))
        {
            destDir = targetDirectory.Trim().Replace('\\', '/').Trim('/');
        }
        else
        {
            int importedIdx = normSrc.IndexOf("/.imported/", StringComparison.OrdinalIgnoreCase);
            if (importedIdx >= 0)
                destDir = normSrc[..importedIdx];
            else if (normSrc.StartsWith(".imported/", StringComparison.OrdinalIgnoreCase))
                destDir = string.Empty;
            else
                destDir = System.IO.Path.GetDirectoryName(normSrc)?.Replace('\\', '/') ?? string.Empty;
        }

        foreach (string seg in destDir.Split('/', StringSplitOptions.RemoveEmptyEntries))
        {
            if (seg.Equals(".imported", StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("提取独立副本的目标目录不能位于受管 .imported/ 内");
        }

        string destRel = string.IsNullOrEmpty(destDir) ? leaf : $"{destDir}/{leaf}";
        string destFull = AssetDatabase.AuthoringPath(assetRoot, destRel);
        if (System.IO.File.Exists(destFull) || System.IO.Directory.Exists(destFull))
        {
            string stem = System.IO.Path.GetFileNameWithoutExtension(leaf);
            int idx = 1;
            do
            {
                string candLeaf = $"{stem}_Copy{idx++}{srcExt}";
                destRel = string.IsNullOrEmpty(destDir) ? candLeaf : $"{destDir}/{candLeaf}";
                destFull = AssetDatabase.AuthoringPath(assetRoot, destRel);
            } while (System.IO.File.Exists(destFull) || System.IO.Directory.Exists(destFull));
        }

        string parentFull = System.IO.Path.GetDirectoryName(destFull);
        if (!string.IsNullOrEmpty(parentFull))
            System.IO.Directory.CreateDirectory(parentFull);

        byte[] bytes = System.IO.File.ReadAllBytes(srcFull);
        AssetMeta.WriteBytesAtomic(destFull, bytes);
        return new { path = destRel, sourceSubAsset = normSrc, message = $"已提取独立副本：{destRel}" };
    }
}
