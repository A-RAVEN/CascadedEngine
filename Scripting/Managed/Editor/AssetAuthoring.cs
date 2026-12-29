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
                return ImGuiEditorShell.Drag(client, command, PickRoot(command.DetailPath));
            case "select":
                if (command.Sequence <= client.AssetSequence || generation != command.Generation)
                    throw new InvalidOperationException("资产选择已过期");
                client.AssetSequence = command.Sequence;
                string type = ImGuiEditorShell.InspectAsset(PickRoot(command.DetailPath), command.DetailPath);
                return new { path = command.DetailPath, typeId = type, sequence = command.Sequence };
            default:
                throw new InvalidOperationException("此资产操作未启用");
        }
    }
}
