using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed.Assets;

public enum AssetTargetRoot
{
    RuntimeAssets = 0,
    SourceFiles = 1,
}

public sealed record AssetCreatorDescriptor(
    string TypeId,
    string Menu,
    string Category,
    string Icon,
    string Extension,
    string DefaultName,
    bool IsDirectory = false,
    AssetTargetRoot TargetRoot = AssetTargetRoot.RuntimeAssets)
{
    public AssetCreatorDescriptor(
        string TypeId,
        string Menu,
        string Category,
        string Icon,
        string Extension,
        string DefaultName,
        bool IsDirectory)
        : this(TypeId, Menu, Category, Icon, Extension, DefaultName, IsDirectory, AssetTargetRoot.RuntimeAssets)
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

    private static readonly object Gate = new();
    private static readonly List<IAssetCreator> Builtins = new()
    {
        new FolderCreator(),
        new CSharpScriptCreator(),
        new SceneCreator(),
        new ShaderCreator(),
    };
    private static readonly Dictionary<string, CustomRegistration> Custom = new(StringComparer.Ordinal);
    private static readonly Dictionary<long, Dictionary<string, IAssetCreator>> Staged = new();

    private sealed class StageScope : IDisposable
    {
        private readonly long m_owner;
        private bool m_disposed;
        internal StageScope(long owner) => m_owner = owner;
        public void Dispose()
        {
            if (m_disposed) return;
            m_disposed = true;
            lock (Gate) Staged.Remove(m_owner);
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
        if (d.IsDirectory)
        {
            if (!string.IsNullOrEmpty(d.Extension))
                throw new ArgumentException($"目录创建器 {d.TypeId} 的 Extension 必须为空", nameof(creator));
        }
        else
        {
            if (string.IsNullOrWhiteSpace(d.Extension) || !d.Extension.StartsWith('.') || d.Extension.Length < 2 ||
                d.Extension.IndexOfAny(new[] { '/', '\\', ' ', ':', '*', '?', '"', '<', '>', '|' }) >= 0)
                throw new ArgumentException($"创建器 {d.TypeId} 的 Extension 非法：{d.Extension}", nameof(creator));
        }
        lock (Gate)
        {
            if (Builtins.Any(b => string.Equals(b.Descriptor.TypeId, d.TypeId, StringComparison.Ordinal)))
                throw new ArgumentException($"重复注册的资产创建器 TypeId：{d.TypeId}", nameof(creator));
            if (owner > 0 && Staged.TryGetValue(owner, out var staged))
            {
                if (staged.ContainsKey(d.TypeId))
                    throw new ArgumentException($"重复注册的资产创建器 TypeId：{d.TypeId}", nameof(creator));
                staged[d.TypeId] = creator;
                return;
            }
            if (Custom.ContainsKey(d.TypeId))
                throw new ArgumentException($"重复注册的资产创建器 TypeId：{d.TypeId}", nameof(creator));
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
        }
        return new StageScope(ownerInstance);
    }

    internal static void ActivateStage(long newOwnerInstance, long previousOwnerInstance)
    {
        lock (Gate)
        {
            if (previousOwnerInstance > 0)
            {
                var oldKeys = Custom.Where(kv => kv.Value.OwnerInstance == previousOwnerInstance).Select(kv => kv.Key).ToList();
                foreach (string key in oldKeys) Custom.Remove(key);
            }
            if (newOwnerInstance > 0 && Staged.TryGetValue(newOwnerInstance, out var staged))
            {
                Staged.Remove(newOwnerInstance);
                foreach (var kv in staged)
                {
                    if (Custom.ContainsKey(kv.Key))
                        throw new InvalidOperationException($"激活脚本资产创建器冲突：{kv.Key}");
                }
                foreach (var kv in staged)
                {
                    Custom[kv.Key] = new CustomRegistration(kv.Value, newOwnerInstance);
                }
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
            var toRemove = Custom.Where(kv => kv.Value.OwnerInstance == ownerInstance).Select(kv => kv.Key).ToList();
            foreach (string key in toRemove) Custom.Remove(key);
        }
    }

    internal static void ClearCustom()
    {
        lock (Gate)
        {
            Custom.Clear();
            Staged.Clear();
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
            TargetRoot: AssetTargetRoot.SourceFiles);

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

    private sealed class SceneCreator : IAssetCreator
    {
        private static readonly UTF8Encoding Utf8NoBom = new(false);

        public AssetCreatorDescriptor Descriptor { get; } = new(
            TypeId: "builtin.scene",
            Menu: "场景",
            Category: "场景",
            Icon: "scene",
            Extension: ".scene",
            DefaultName: "NewScene",
            IsDirectory: false);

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
            TargetRoot: AssetTargetRoot.SourceFiles);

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
