using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;
using Scripting.Generated.Bindings.ResourceManagement;
using Scripting.Managed.Assets.Importers;

namespace Scripting.Managed.Assets;

/// <summary>
/// 持久强类型资源引用：兼容旧版纯相对路径字符串与 Godot 4 风格双写 { guid, path } 对象。
/// default 表示空引用。
/// </summary>
public readonly record struct AssetRef<T> where T : ResourceBase
{
    public string Key { get; }
    public string Guid { get; }
    public bool IsEmpty => Key == null && Guid == null;

    public AssetRef(string key) : this(key, null) { }

    public AssetRef(string key, string guid)
    {
        AssetDatabase.CheckReferenceKey(key);
        Key = key;
        Guid = string.IsNullOrEmpty(guid) ? null : AssetMeta.NormalizeGuid(guid);
    }

    public static AssetRef<T> FromKey(string key)
    {
        try { return new(key); }
        catch (ArgumentException e) { throw new JsonException(e.Message, e); }
    }

    public static AssetRef<T> FromKeyAndGuid(string key, string guid)
    {
        try { return new(key, guid); }
        catch (ArgumentException e) { throw new JsonException(e.Message, e); }
    }

    public static AssetRef<T> FromJson(ref Utf8JsonReader reader)
    {
        if (reader.TokenType == JsonTokenType.Null) return default;
        if (reader.TokenType == JsonTokenType.String) return FromKey(reader.GetString());
        if (reader.TokenType != JsonTokenType.StartObject)
            throw new JsonException("Expected asset reference string, object, or null.");

        string guid = null;
        string path = null;
        bool seenGuid = false, seenPath = false;
        while (reader.Read() && reader.TokenType == JsonTokenType.PropertyName)
        {
            string prop = reader.GetString();
            if (!reader.Read()) throw new JsonException("Incomplete asset reference object.");
            switch (prop)
            {
                case "guid" when !seenGuid:
                    if (reader.TokenType != JsonTokenType.Null && reader.TokenType != JsonTokenType.String)
                        throw new JsonException("Asset reference guid must be string or null.");
                    guid = reader.TokenType == JsonTokenType.Null ? null : reader.GetString();
                    seenGuid = true;
                    break;
                case "path" when !seenPath:
                    if (reader.TokenType != JsonTokenType.Null && reader.TokenType != JsonTokenType.String)
                        throw new JsonException("Asset reference path must be string or null.");
                    path = reader.TokenType == JsonTokenType.Null ? null : reader.GetString();
                    seenPath = true;
                    break;
                default:
                    throw new JsonException($"Unexpected or duplicate asset reference property '{prop}'.");
            }
        }
        if (reader.TokenType != JsonTokenType.EndObject)
            throw new JsonException("Incomplete asset reference object.");
        if (string.IsNullOrEmpty(guid) && string.IsNullOrEmpty(path))
            throw new JsonException("Asset reference object requires guid or path.");
        return FromKeyAndGuid(path, guid);
    }

    public static AssetRef<T> FromJsonElement(JsonElement element)
    {
        if (element.ValueKind == JsonValueKind.Null) return default;
        if (element.ValueKind == JsonValueKind.String) return FromKey(element.GetString());
        if (element.ValueKind != JsonValueKind.Object)
            throw new JsonException("Expected asset reference string, object, or null.");

        string guid = null;
        string path = null;
        bool seenGuid = false, seenPath = false;
        foreach (var prop in element.EnumerateObject())
        {
            switch (prop.Name)
            {
                case "guid" when !seenGuid:
                    if (prop.Value.ValueKind != JsonValueKind.Null && prop.Value.ValueKind != JsonValueKind.String)
                        throw new JsonException("Asset reference guid must be string or null.");
                    guid = prop.Value.ValueKind == JsonValueKind.Null ? null : prop.Value.GetString();
                    seenGuid = true;
                    break;
                case "path" when !seenPath:
                    if (prop.Value.ValueKind != JsonValueKind.Null && prop.Value.ValueKind != JsonValueKind.String)
                        throw new JsonException("Asset reference path must be string or null.");
                    path = prop.Value.ValueKind == JsonValueKind.Null ? null : prop.Value.GetString();
                    seenPath = true;
                    break;
                default:
                    throw new JsonException($"Unexpected or duplicate asset reference property '{prop.Name}'.");
            }
        }
        if (string.IsNullOrEmpty(guid) && string.IsNullOrEmpty(path))
            throw new JsonException("Asset reference object requires guid or path.");
        return FromKeyAndGuid(path, guid);
    }

    public void WriteJson(Utf8JsonWriter writer)
    {
        if (IsEmpty)
        {
            writer.WriteNullValue();
            return;
        }
        if (string.IsNullOrEmpty(Guid))
        {
            writer.WriteStringValue(Key);
            return;
        }
        writer.WriteStartObject();
        writer.WriteString("guid", Guid);
        if (Key != null) writer.WriteString("path", Key);
        writer.WriteEndObject();
    }
}

public sealed partial class AssetDatabase
{
    internal static string ResolveGuidLookupRoot(string assetOrContentRoot)
    {
        if (string.IsNullOrWhiteSpace(assetOrContentRoot)) return assetOrContentRoot;
        try
        {
            string full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(assetOrContentRoot));
            string envProject = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT");
            if (!string.IsNullOrWhiteSpace(envProject) && AssetArtifactManifest.Exists(envProject))
            {
                // Headless runs mirror CAAssets to a temp folder, while AssetArtifacts.json lives in projectRoot.
                if (string.Equals(Path.GetFileName(full), AssetArtifactManifest.AssetRootName, StringComparison.OrdinalIgnoreCase) &&
                    !AssetArtifactManifest.Exists(Path.GetDirectoryName(full) ?? string.Empty))
                    return Path.TrimEndingDirectorySeparator(Path.GetFullPath(envProject));
            }
            return full;
        }
        catch (Exception)
        {
            return assetOrContentRoot;
        }
    }

    public AssetReferenceResolution ResolveReference(string contentRoot, string key, string guid = null)
    {
        lock (SceneIO)
        {
            if (string.IsNullOrWhiteSpace(key) && string.IsNullOrWhiteSpace(guid))
                return new AssetReferenceResolution(AssetReferenceResolutionKind.Empty, null, null, null, null);
            var index = BuildGuidLookupIndex(contentRoot);
            return !string.IsNullOrEmpty(index.AssetRoot) &&
                   string.Equals(Path.GetFileName(Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot))),
                       AssetArtifactManifest.AssetRootName, StringComparison.OrdinalIgnoreCase)
                ? index.ResolveRuntimeAsset(guid, key)
                : index.Resolve(guid, key);
        }
    }

    private static AssetIdentityIndex BuildGuidLookupIndex(string root)
    {
        string full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(root));
        string leaf = Path.GetFileName(full);
        if (string.Equals(leaf, AssetArtifactManifest.AssetRootName, StringComparison.OrdinalIgnoreCase) ||
            string.Equals(leaf, AssetArtifactManifest.ContentRootName, StringComparison.OrdinalIgnoreCase))
        {
            string parent = Path.GetDirectoryName(full);
            if (!string.IsNullOrWhiteSpace(parent) && AssetArtifactManifest.Exists(parent))
                return AssetIdentityIndex.BuildForProject(parent);
        }
        if (AssetArtifactManifest.Exists(full))
            return AssetIdentityIndex.BuildForProject(full);
        return AssetIdentityIndex.Build(full);
    }

    private string ResolveEffectiveKey(string root, string key, string guid, bool preferRuntimeAsset = false)
    {
        if (string.IsNullOrEmpty(guid))
        {
            if (key == null) throw new InvalidOperationException("引用为空");
            return key;
        }
        var index = BuildGuidLookupIndex(root);
        var resolution = preferRuntimeAsset && !string.IsNullOrEmpty(index.AssetRoot)
            ? index.ResolveRuntimeAsset(guid, key)
            : index.Resolve(guid, key);
        if (resolution.Kind == AssetReferenceResolutionKind.Missing && !string.IsNullOrEmpty(index.AssetRoot))
            resolution = index.ResolveRuntimeAsset(guid, key);
        return resolution.Kind switch
        {
            AssetReferenceResolutionKind.ResolvedByGuid => resolution.ResolvedPath,
            AssetReferenceResolutionKind.ResolvedByPathFallback => resolution.ResolvedPath,
            AssetReferenceResolutionKind.Conflict => throw new InvalidDataException(resolution.Diagnostic),
            _ => throw new FileNotFoundException(resolution.Diagnostic ?? ("源文件缺失 " + (key ?? guid))),
        };
    }

    private static string BinaryExtensionForExpected(string expected) => expected switch
    {
        MeshFactory.TypeName => ".mesh",
        SkeletonFactory.TypeName => ".skel",
        AnimationClipFactory.TypeName => ".anim",
        _ => null,
    };

    // A probe never mutates the registry. Validate both sides even when a runtime reader is alive.
    private ResourceBase ReadReference(string root, string key, string expected, out string resolvedKey, string guid = null)
    {
        bool texture = expected == Texture2DFactory.TypeName;
        string binaryExt = BinaryExtensionForExpected(expected);
        string lookupRoot = root;
        bool sourcelessTexture = false;
        if (binaryExt != null)
        {
            string assetRoot = m_registry.GetResourceRootPath();
            string resolveBase = !string.IsNullOrWhiteSpace(root) ? root : assetRoot;
            resolvedKey = ResolveEffectiveKey(resolveBase, key, guid, preferRuntimeAsset: true);
            if (!resolvedKey.EndsWith(binaryExt, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException($"期望 {expected}（{binaryExt}），实际路径：{resolvedKey}");
            string productFull = AuthoringPath(assetRoot, resolvedKey);
            if (!File.Exists(productFull))
                throw new FileNotFoundException($"二进制资产产物缺失 {resolvedKey}");
            byte[] binBytes = ReadAllBytes(resolvedKey, productFull);
            return expected switch
            {
                MeshFactory.TypeName => Mesh.ParseMesh(binBytes, resolvedKey),
                SkeletonFactory.TypeName => Skeleton.Parse(binBytes, resolvedKey),
                AnimationClipFactory.TypeName => AnimationClip.Parse(binBytes, resolvedKey),
                _ => throw new InvalidDataException($"未知二进制资产类型：{expected}"),
            };
        }
        if (texture && !string.IsNullOrWhiteSpace(root))
        {
            string trimmed = Path.TrimEndingDirectorySeparator(root);
            if (string.Equals(Path.GetFileName(trimmed), "CAAssets", StringComparison.OrdinalIgnoreCase))
            {
                string sibling = Path.Combine(Path.GetDirectoryName(trimmed) ?? trimmed, "CAResources");
                if (Directory.Exists(sibling)) lookupRoot = sibling;
                else sourcelessTexture = true;
            }
        }
        resolvedKey = ResolveEffectiveKey(lookupRoot, key, guid, preferRuntimeAsset: sourcelessTexture || !texture);
        if (texture && (sourcelessTexture || resolvedKey.EndsWith(TextureImport.ProductExtension, StringComparison.OrdinalIgnoreCase)))
        {
            string texRel = resolvedKey.EndsWith(TextureImport.SourceExtension, StringComparison.OrdinalIgnoreCase)
                ? TextureImport.ProductKey(resolvedKey)
                : resolvedKey;
            string texProduct = AuthoringPath(m_registry.GetResourceRootPath(), texRel);
            if (!File.Exists(texProduct)) throw new FileNotFoundException("纹理产物缺失 " + texRel);
            var parsed = Texture2D.Parse(ReadAllBytes(texRel, texProduct), texRel);
            return new Texture2D { Width = parsed.Width, Height = parsed.Height, Format = parsed.Format, Pixels = parsed.Pixels };
        }
        var source = AuthoringPath(lookupRoot, resolvedKey);
        if (!File.Exists(source))
        {
            // Sourceless sparse fallback for .tex when CAResources/<png> is absent but CAAssets/<tex> exists.
            if (texture && resolvedKey.EndsWith(TextureImport.SourceExtension, StringComparison.OrdinalIgnoreCase))
            {
                string texRel = TextureImport.ProductKey(resolvedKey);
                string texProduct = AuthoringPath(m_registry.GetResourceRootPath(), texRel);
                if (File.Exists(texProduct))
                {
                    var parsed = Texture2D.Parse(ReadAllBytes(texRel, texProduct), texRel);
                    return new Texture2D { Width = parsed.Width, Height = parsed.Height, Format = parsed.Format, Pixels = parsed.Pixels };
                }
            }
            throw new FileNotFoundException("源文件缺失 " + resolvedKey);
        }
        bool png = resolvedKey.EndsWith(TextureImport.SourceExtension, StringComparison.OrdinalIgnoreCase);
        string product = AuthoringPath(m_registry.GetResourceRootPath(), png ? TextureImport.ProductKey(resolvedKey) : resolvedKey);
        var bytes = ReadAllBytes(resolvedKey, source);
        if (png)
        {
            if (!texture) throw new InvalidDataException($"期望 {expected}，实际 Texture2D");
            if (!File.Exists(product)) throw new FileNotFoundException("纹理尚未导入 " + resolvedKey);
            return TextureImport.ReadProduct(resolvedKey, bytes, ReadAllBytes(resolvedKey, product));
        }

        string currentKey = resolvedKey;
        ResourceBase Read(byte[] input)
        {
            var actual = GeneratedAssetCodec.ReadHeader(input, currentKey);
            if (actual.Id != expected)
                throw new InvalidDataException($"期望 {expected}，实际 {actual.Id}");
            if (actual.Extension != null && !currentKey.EndsWith(actual.Extension, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException($"后缀与 {actual.Id} 不符");
            return GeneratedAssetCodec.Decode(input, currentKey);
        }
        var original = Read(bytes);
        if (!File.Exists(product)) throw new FileNotFoundException("缺少资产产物 " + resolvedKey);
        return source == product ? original : Read(ReadAllBytes(resolvedKey, product));
    }

    public void ValidateReference(string contentRoot, string key, string expected, string guid = null)
    {
        lock (SceneIO) ReadReference(contentRoot, key, expected, out _, guid);
    }

    public IReadOnlyList<string> ReferenceChoices(string contentRoot, string expected)
    {
        string binaryExt = BinaryExtensionForExpected(expected);
        string scanRoot = binaryExt != null ? m_registry.GetResourceRootPath() : contentRoot;
        string suffix = binaryExt ?? (expected == Texture2DFactory.TypeName ? TextureImport.SourceExtension :
            GeneratedAssetCodec.Find(expected)?.Extension);
        var keys = new List<string>();
        if (string.IsNullOrWhiteSpace(scanRoot) || !Directory.Exists(scanRoot))
            return keys;
        var options = new EnumerationOptions { RecurseSubdirectories = true,
            AttributesToSkip = FileAttributes.ReparsePoint, IgnoreInaccessible = true };
        foreach (string file in Directory.EnumerateFiles(scanRoot, "*", options))
        {
            if (AssetMeta.IsMetaPath(file)) continue;
            if (suffix != null && !file.EndsWith(suffix, StringComparison.OrdinalIgnoreCase)) continue;
            var key = Path.GetRelativePath(scanRoot, file).Replace('\\', '/');
            if (AssetMeta.IsRestrictedSegmentPath(key)) continue;
            try { ValidateReference(contentRoot, key, expected); keys.Add(key); }
            catch (Exception) { /* A stale candidate is not selectable. Assignment always revalidates. */ }
        }
        keys.Sort(StringComparer.Ordinal);
        return keys;
    }

    /// <summary>Explicit I/O boundary. Game data reuses its current registration, binary assets return parsed snapshots.</summary>
    public T Prepare<T>(string contentRoot, AssetRef<T> reference) where T : ResourceBase
    {
        lock (SceneIO)
        {
            bool texture = typeof(T) == typeof(Texture2D);
            bool mesh = typeof(T) == typeof(Mesh);
            bool skeleton = typeof(T) == typeof(Skeleton);
            bool clip = typeof(T) == typeof(AnimationClip);
            string id = texture ? Texture2DFactory.TypeName :
                mesh ? MeshFactory.TypeName :
                skeleton ? SkeletonFactory.TypeName :
                clip ? AnimationClipFactory.TypeName :
                GeneratedAssetCodec.IdFor(typeof(T));
            var value = ReadReference(contentRoot, reference.Key, id, out string key, reference.Guid);
            if (texture || mesh || skeleton || clip) return (T)value;
            if (m_registry.HasResource(key))
                return GetLoadedGameResource(key) as T ?? throw new InvalidDataException($"登记不是 {id} {key}");
            EnsureFactory(id);
            return (T)AssetFactoryBase.WithPrepared(id, value, () => CreateRegistered(id, key));
        }
    }
}
