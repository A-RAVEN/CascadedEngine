using System;
using System.Collections.Generic;
using System.Linq;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Editor;

internal static class AssetAuthoring
{
    internal static object Execute(EditorClient client, EditorCommand command, string root)
    {
        var (generation, items, extensions) = GeneratedAssetCodec.MenuSnapshot();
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
                        var codec = AssetDatabase.DescribeSource(root, key);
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
                string created = ImGuiEditorShell.CreateAsset(root, command);
                return new { path = created };
            }
            case "rename":
            {
                string renamed = ImGuiEditorShell.RenameAsset(root, command.DetailPath, command.NewName);
                return new { path = renamed };
            }
            case "move":
            {
                string moved = ImGuiEditorShell.MoveAsset(root, command.DetailPath, command.Directory);
                return new { path = moved };
            }
            case "delete":
            {
                ImGuiEditorShell.DeleteAsset(root, command.DetailPath);
                return new { path = command.DetailPath };
            }
            case "reveal":
            {
                var (absPath, revealed) = ImGuiEditorShell.RevealAsset(root, command.DetailPath);
                return new { path = absPath, revealed };
            }
            case "drag":
                if (generation != command.Generation || !ImGuiEditorShell.EmbeddedAssetPanel)
                    throw new InvalidOperationException("未启用或失效的拖动");
                return ImGuiEditorShell.Drag(client, command, root);
            case "select":
                if (command.Sequence <= client.AssetSequence || generation != command.Generation)
                    throw new InvalidOperationException("资产选择已过期");
                client.AssetSequence = command.Sequence;
                string type = ImGuiEditorShell.InspectAsset(root, command.DetailPath);
                return new { path = command.DetailPath, typeId = type, sequence = command.Sequence };
            default:
                throw new InvalidOperationException("此资产操作未启用");
        }
    }
}
