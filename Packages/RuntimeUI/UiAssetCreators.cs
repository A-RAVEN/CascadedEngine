using System;
using System.Collections.Generic;
using System.Text;
using Scripting.Managed.Assets;

namespace Cascaded.RuntimeUI;

/// <summary>
/// 向编辑器资产浏览器注册 .rml 文档与 .rcss 样式表创建模板。
/// 由选用 Packages/RuntimeUI 的工程在 RegisterSceneComponents 中显式调用。
/// </summary>
public static class UiAssetCreators
{
    public const string RmlTypeId = "runtimeui.rml-document";
    public const string RcssTypeId = "runtimeui.rcss-stylesheet";

    private static readonly UTF8Encoding Utf8NoBom = new(false);

    public static IReadOnlyList<IAssetCreator> Creators { get; } = new IAssetCreator[]
    {
        new RmlDocumentCreator(),
        new RcssStylesheetCreator(),
    };

    public static void Register()
    {
        foreach (var creator in Creators)
            TryRegister(creator);
    }

    public static void Unregister()
    {
        AssetTypeCapabilities.Unregister(RmlTypeId);
        AssetTypeCapabilities.Unregister(RcssTypeId);
    }

    private static void TryRegister(IAssetCreator creator)
    {
        try
        {
            AssetTypeCapabilities.Register(creator);
        }
        catch (ArgumentException)
        {
            // Idempotent when called multiple times within the same non-staged test process.
        }
    }

    private sealed class RmlDocumentCreator : IAssetCreator
    {
        public AssetCreatorDescriptor Descriptor { get; } = new(
            TypeId: RmlTypeId,
            Menu: "UI / RML Document",
            Category: "UI",
            Icon: "code",
            Extension: ".rml",
            DefaultName: "NewScreen",
            IsDirectory: false,
            TargetRoot: AssetTargetRoot.RuntimeAssets,
            IdentityStorage: AssetIdentityStorageMode.None);

        public byte[] CreateContent(AssetCreationContext context)
        {
            string title = string.IsNullOrWhiteSpace(context.LeafName) ? "NewScreen" : context.LeafName;
            string rml =
                "<rml>\n" +
                "<head>\n" +
                $"    <title>{title}</title>\n" +
                "    <style>\n" +
                "        body { margin: 0; padding: 16px; width: 100%; height: 100%; pointer-events: none; font-size: 16px; color: #f2f6ff; }\n" +
                "        .panel { pointer-events: auto; display: inline-block; padding: 12px 16px; background-color: rgba(18, 24, 34, 210); border-radius: 6px; border: 1px rgba(120, 170, 255, 110); }\n" +
                "    </style>\n" +
                "</head>\n" +
                "<body>\n" +
                $"    <div class=\"panel\">{title}</div>\n" +
                "</body>\n" +
                "</rml>\n";
            return Utf8NoBom.GetBytes(rml);
        }
    }

    private sealed class RcssStylesheetCreator : IAssetCreator
    {
        public AssetCreatorDescriptor Descriptor { get; } = new(
            TypeId: RcssTypeId,
            Menu: "UI / RCSS Stylesheet",
            Category: "UI",
            Icon: "code",
            Extension: ".rcss",
            DefaultName: "NewStyle",
            IsDirectory: false,
            TargetRoot: AssetTargetRoot.RuntimeAssets,
            IdentityStorage: AssetIdentityStorageMode.None);

        public byte[] CreateContent(AssetCreationContext context)
        {
            string css =
                $"/* {context.LeafName}.rcss — RmlUi 6.0 Stylesheet */\n" +
                "body {\n" +
                "    margin: 0;\n" +
                "    padding: 0;\n" +
                "    width: 100%;\n" +
                "    height: 100%;\n" +
                "    pointer-events: none;\n" +
                "    font-size: 15px;\n" +
                "    color: #eef4ff;\n" +
                "}\n\n" +
                ".panel {\n" +
                "    pointer-events: auto;\n" +
                "    background-color: rgba(16, 22, 32, 220);\n" +
                "    border-radius: 8px;\n" +
                "    border: 1px rgba(120, 170, 255, 120);\n" +
                "    padding: 12px 16px;\n" +
                "}\n";
            return Utf8NoBom.GetBytes(css);
        }
    }
}
