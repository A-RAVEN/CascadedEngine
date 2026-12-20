using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;
using Scripting.Generated.Bindings.ResourceManagement;
using Scripting.Managed.Assets.Importers;

namespace Scripting.Managed.Assets;

/// <summary>Persistent content-relative source key. default means no reference.</summary>
public readonly record struct AssetRef<T> where T : ResourceBase
{
    public string Key { get; }
    public bool IsEmpty => Key == null;

    public AssetRef(string key)
    {
        AssetDatabase.CheckReferenceKey(key);
        Key = key;
    }

    public static AssetRef<T> FromKey(string key)
    {
        try { return new(key); }
        catch (ArgumentException e) { throw new JsonException(e.Message, e); }
    }
}

public sealed partial class AssetDatabase
{
    // A probe never mutates the registry. Validate both sides even when a runtime reader is alive.
    private ResourceBase ReadReference(string root, string key, string expected)
    {
        if (key == null) throw new InvalidOperationException("引用为空");
        var source = AuthoringPath(root, key);
        if (!File.Exists(source)) throw new FileNotFoundException("源文件缺失 " + key);
        bool png = key.EndsWith(TextureImport.SourceExtension, StringComparison.OrdinalIgnoreCase);
        bool texture = expected == Texture2DFactory.TypeName;
        string product = AuthoringPath(m_registry.GetResourceRootPath(), png ? TextureImport.ProductKey(key) : key);
        var bytes = ReadAllBytes(key, source);
        if (png)
        {
            if (!texture) throw new InvalidDataException($"期望 {expected}，实际 Texture2D");
            if (!File.Exists(product)) throw new FileNotFoundException("纹理尚未导入 " + key);
            return TextureImport.ReadProduct(key, bytes, ReadAllBytes(key, product));
        }

        ResourceBase Read(byte[] input)
        {
            var actual = GeneratedAssetCodec.ReadHeader(input, key);
            if (actual.Id != expected)
                throw new InvalidDataException($"期望 {expected}，实际 {actual.Id}");
            if (actual.Extension != null && !key.EndsWith(actual.Extension, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException($"后缀与 {actual.Id} 不符");
            return GeneratedAssetCodec.Decode(input, key);
        }
        var original = Read(bytes);
        if (!File.Exists(product)) throw new FileNotFoundException("缺少资产产物 " + key);
        return source == product ? original : Read(ReadAllBytes(key, product));
    }

    public void ValidateReference(string contentRoot, string key, string expected)
    {
        lock (SceneIO) ReadReference(contentRoot, key, expected);
    }

    public IReadOnlyList<string> ReferenceChoices(string contentRoot, string expected)
    {
        string suffix = expected == Texture2DFactory.TypeName ? TextureImport.SourceExtension :
            GeneratedAssetCodec.Find(expected)?.Extension;
        var keys = new List<string>();
        var options = new EnumerationOptions { RecurseSubdirectories = true,
            AttributesToSkip = FileAttributes.ReparsePoint, IgnoreInaccessible = true };
        foreach (string file in Directory.EnumerateFiles(contentRoot, "*", options))
        {
            if (suffix != null && !file.EndsWith(suffix, StringComparison.OrdinalIgnoreCase)) continue;
            var key = Path.GetRelativePath(contentRoot, file).Replace('\\', '/');
            try { ValidateReference(contentRoot, key, expected); keys.Add(key); }
            catch (Exception) { /* A stale candidate is not selectable. Assignment always revalidates. */ }
        }
        keys.Sort(StringComparer.Ordinal);
        return keys;
    }

    /// <summary>Explicit I/O boundary. Game data reuses its current registration, textures are CATX snapshots.</summary>
    public T Prepare<T>(string contentRoot, AssetRef<T> reference) where T : ResourceBase
    {
        lock (SceneIO)
        {
            string key = reference.Key;
            bool texture = typeof(T) == typeof(Texture2D);
            string id = texture ? Texture2DFactory.TypeName : GeneratedAssetCodec.IdFor(typeof(T));
            var value = ReadReference(contentRoot, key, id);
            if (texture) return (T)value;
            if (m_registry.HasResource(key))
                return GetLoadedGameResource(key) as T ?? throw new InvalidDataException($"登记不是 {id} {key}");
            EnsureFactory(id);
            return (T)AssetFactoryBase.WithPrepared(id, value, () => CreateRegistered(id, key));
        }
    }
}
