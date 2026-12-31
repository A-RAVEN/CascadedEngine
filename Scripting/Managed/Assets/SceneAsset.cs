using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Scripting.Generated.Bindings.ResourceManagement;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed.Assets;

public sealed class SceneAsset : ResourceBase
{
    public const string TypeName = "SceneAsset";
    private readonly byte[] snapshot;
    public IReadOnlyList<string> MeshPaths { get; }
    public IReadOnlyList<string> ShaderPaths { get; }

    public SceneAsset() : this(SceneModel.Create(string.Empty)) { }

    internal SceneAsset(SceneModel scene) : this(SceneCodec.Encode(scene)) { }

    private SceneAsset(byte[] bytes) : this(SceneCodec.Decode(bytes, TypeName), bytes) { }

    private SceneAsset(SceneModel scene, byte[] bytes)
    {
        if (GameAssembly.Components is { } components) scene.ValidateComponents(components);
        snapshot = bytes;
        var renderers = scene.Entities.Select(e => e.MeshRenderer).Where(r => r != null).ToArray();
        MeshPaths = Array.AsReadOnly(renderers.Select(r => r.MeshPath).Where(p => p != null).Distinct().ToArray());
        ShaderPaths = Array.AsReadOnly(renderers.Select(r => r.ShaderPath).Distinct().ToArray());
    }

    internal static SceneAsset Parse(byte[] bytes, string key, string resolveRoot = null)
    {
        try
        {
            var scene = SceneCodec.Decode(bytes, key);
            if (!string.IsNullOrWhiteSpace(resolveRoot) && Directory.Exists(resolveRoot))
            {
                bool hasGuidRefs = scene.Entities.Any(e =>
                    e?.MeshRenderer != null &&
                    (!string.IsNullOrEmpty(e.MeshRenderer.MeshGuid) || !string.IsNullOrEmpty(e.MeshRenderer.ShaderGuid)));
                if (hasGuidRefs)
                {
                    try
                    {
                        SceneCodec.ResolveAssetReferences(scene, resolveRoot);
                        return new SceneAsset(scene, SceneCodec.Encode(scene));
                    }
                    catch (Exception)
                    {
                        // Keep raw scene bytes when identity index cannot be built (e.g. partial test root).
                    }
                }
            }
            return new SceneAsset(scene, bytes);
        }
        catch (SceneFormatException e) { throw new AssetFormatException(key, e.Message, e); }
    }

    public SceneModel Instantiate()
    {
        var scene = SceneCodec.Decode(snapshot, TypeName);
        if (GameAssembly.Components is { } components) scene.ValidateComponents(components);
        return scene;
    }
    public override byte[] Serialize() => (byte[])snapshot.Clone();
}

internal sealed class SceneAssetFactory : AssetFactoryBase
{
    public override string GetResourceType() => SceneAsset.TypeName;
    public override ResourceBase Create()
    {
        var asset = TakePrepared(SceneAsset.TypeName) ?? new SceneAsset();
        Enqueue(asset);
        return asset;
    }
}
