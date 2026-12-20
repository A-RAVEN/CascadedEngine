using System;
using System.Collections.Generic;
using System.IO;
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
                return new
                {
                    generation, extensions,
                    items = items.Select(c => new { typeId = c.Id, version = c.Version, extension = c.Extension,
                        menu = c.Menu, icon = c.Icon ?? "◇" }),
                    labels
                };
            case "create":
                string created = AssetDatabase.Current.CreateDeclared(root, command.Directory, command.LeafName,
                    command.Generation, command.TypeId);
                return new { path = created };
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
