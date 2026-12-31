using System;
using System.Collections.Generic;
using System.IO;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed.Assets;

public sealed partial class AssetDatabase
{
    private static readonly object SceneIO = new();
    private static bool IsSceneKey(string key) =>
        string.Equals(Path.GetExtension(key), ".scene", StringComparison.OrdinalIgnoreCase);

    internal static string ContentPath(string root, string key)
    {
        if (string.IsNullOrWhiteSpace(root) || !MeshRenderer.ValidMeshPath(key))
            throw new AssetFormatException(key, "Expected a project-relative asset path");
        string current = Path.GetFullPath(root);
        foreach (string part in key.Replace('\\', '/').Split('/'))
        {
            if (part is "" or "." or "..") throw new AssetFormatException(key, "Invalid path component");
            current = Path.Combine(current, part);
            if ((File.Exists(current) || Directory.Exists(current)) &&
                (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
                throw new AssetFormatException(key, "Linked asset paths are unsupported");
        }
        return current;
    }

    private static string ScenePath(string root, string key) => IsSceneKey(key)
        ? ContentPath(root, key) : throw new AssetFormatException(key, "Expected .scene asset key");

    private SceneAsset PublishScene(string key, SceneAsset asset)
    {
        PrepareReplacement(SceneAsset.TypeName, key);
        return (SceneAsset)AssetFactoryBase.WithPrepared(SceneAsset.TypeName, asset,
            () => CreateRegistered(SceneAsset.TypeName, key));
    }

    public SceneAsset OpenScene(string contentRoot, string key)
    {
        lock (SceneIO)
        {
            string source = ScenePath(contentRoot, key);
            string product = ScenePath(m_registry.GetResourceRootPath(), key);
            if (string.Equals(source, product, StringComparison.OrdinalIgnoreCase)) return (SceneAsset)Load(key);
            byte[] bytes = ReadAllBytes(key, source);
            var asset = SceneAsset.Parse(bytes, key, ResolveGuidLookupRoot(contentRoot));
            if (File.Exists(product) && bytes.AsSpan().SequenceEqual(ReadAllBytes(key, product)))
                return PublishScene(key, asset);
            return CommitScene(key, asset, new[] { product });
        }
    }

    public SceneAsset SaveScene(string key, SceneModel scene, string contentRoot = null)
    {
        lock (SceneIO)
        {
            var asset = new SceneAsset(scene);
            string product = ScenePath(m_registry.GetResourceRootPath(), key);
            string source = contentRoot == null ? product : ScenePath(contentRoot, key);
            return CommitScene(key, asset, string.Equals(source, product, StringComparison.OrdinalIgnoreCase)
                ? new[] { product } : new[] { source, product });
        }
    }

    private SceneAsset CommitScene(string key, SceneAsset asset, string[] paths)
    {
        var staged = new List<(string Path, string Temp, string Backup)>();
        int committed = 0;
        try
        {
            byte[] bytes = asset.Serialize();
            foreach (string path in paths)
            {
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                string temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
                staged.Add((path, temp, File.Exists(path) ? temp + ".old" : null));
                File.WriteAllBytes(temp, bytes);
            }
            foreach (var file in staged)
            {
                if (file.Backup == null) File.Move(file.Temp, file.Path);
                else File.Replace(file.Temp, file.Path, file.Backup);
                committed++;
            }
            return PublishScene(key, asset);
        }
        catch
        {
            while (committed > 0)
            {
                var file = staged[--committed];
                if (file.Backup == null) File.Delete(file.Path);
                else File.Move(file.Backup, file.Path, true);
            }
            throw;
        }
        finally
        {
            foreach (var file in staged)
            {
                TryDelete(file.Temp);
                if (committed == staged.Count && file.Backup != null) TryDelete(file.Backup);
            }
        }
    }

    // Once both files and the registry have committed, a locked backup cannot invalidate the save.
    private static void TryDelete(string path)
    {
        try { File.Delete(path); }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }
}
