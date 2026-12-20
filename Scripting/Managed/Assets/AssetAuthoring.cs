using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace Scripting.Managed.Assets;

public sealed partial class AssetDatabase
{
    private static void CheckSegment(string part)
    {
        string stem = part.Split('.')[0].TrimEnd().ToUpperInvariant();
        if (part.Length == 0 || part.Trim() != part || part.EndsWith('.') ||
            part.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 || part.Contains('\\') || part.Contains('/') ||
            stem is "CON" or "PRN" or "AUX" or "NUL" or "CONIN$" or "CONOUT$" ||
            (stem.Length == 4 && (stem.StartsWith("COM") || stem.StartsWith("LPT")) && "0123456789¹²³".Contains(stem[3])))
            throw new ArgumentException($"非法文件名 {part}");
    }

    internal static void CheckReferenceKey(string key)
    {
        if (key == null) return;
        foreach (string segment in key.Split('/'))
            CheckSegment(segment);
    }

    internal static string AuthoringPath(string root, string key)
    {
        string path = Path.GetFullPath(root);
        CheckLink(path);
        foreach (string part in key.Split('/'))
        {
            CheckSegment(part);
            path = Path.Combine(path, part);
            CheckLink(path);
        }
        return path;

        static void CheckLink(string path)
        {
            try
            {
                if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
                    throw new IOException($"不支持链接路径 {path}");
            }
            catch (FileNotFoundException) { }
            catch (DirectoryNotFoundException) { }
        }
    }

    internal static GeneratedAssetCodec DescribeSource(string root, string key)
    {
        byte[] bytes = ReadAllBytes(key, AuthoringPath(root, key));
        var codec = GeneratedAssetCodec.ReadHeader(bytes, key);
        if (codec.Extension == null || !key.EndsWith(codec.Extension, StringComparison.OrdinalIgnoreCase))
            throw new AssetFormatException(key, $"后缀与 {codec.Id} 的声明不符");
        return codec;
    }

    internal string CreateDeclared(string contentRoot, string directory, string name, string generation, string typeId)
    {
        lock (SceneIO)
        {
            var snapshot = GeneratedAssetCodec.MenuSnapshot();
            if (snapshot.Generation != generation) throw new InvalidOperationException("菜单已过期，请重新选择");
            var codec = snapshot.Items.SingleOrDefault(c => c.Id == typeId) ??
                throw new ArgumentException($"未声明的创建类型 {typeId}");
            CheckSegment(name);
            if (name.Contains('.')) throw new ArgumentException("只需输入不带后缀的文件名");
            string key = (directory == "" ? "" : directory + "/") + name + codec.Extension;
            string source = AuthoringPath(contentRoot, key);
            string product = AuthoringPath(m_registry.GetResourceRootPath(), key);
            if (!Directory.Exists(Path.GetDirectoryName(source))) throw new DirectoryNotFoundException(directory);
            if (File.Exists(source) || File.Exists(product) || Directory.Exists(source) || Directory.Exists(product) ||
                m_registry.HasResource(key))
                throw new IOException($"文件或登记已存在 {key}");

            byte[] bytes = codec.CreateValue().Serialize();
            var value = GeneratedAssetCodec.Decode(bytes, key, out var actual);
            if (actual != codec || !bytes.AsSpan().SequenceEqual(value.Serialize()))
                throw new AssetFormatException(key, "默认值无法稳定往返");
            EnsureFactory(typeId);
            CommitNewFiles(source, product, bytes, () =>
            {
                if (m_registry.HasResource(key)) throw new IOException($"登记已存在 {key}");
                var pending = AssetFactoryBase.PendingSnapshot();
                try
                {
                    var created = AssetFactoryBase.WithPrepared(typeId, value, () => CreateRegistered(typeId, key));
                    if (!ReferenceEquals(created, value) || !ReferenceEquals(GetLoadedGameResource(key), value))
                        throw new InvalidOperationException($"登记失败 {key}");
                }
                catch
                {
                    AssetFactoryBase.RestorePending(pending);
                    if (m_registry.HasResource(key)) m_registry.ReleaseResource(key);
                    GameResourceReload.Entries.GetOrCreateValue(m_registry).Remove(key);
                    throw;
                }
            });
            return key;
        }
    }

    internal static void CommitNewFiles(string source, string product, byte[] bytes, Action publish)
    {
        var staged = new List<(string Target, string Temp)>();
        int moved = 0;
        try
        {
            foreach (var path in new[] { source, product }.Distinct(OperatingSystem.IsWindows()
                ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal))
            {
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                string temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
                using var file = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None);
                staged.Add((path, temp));
                file.Write(bytes);
            }
            foreach (var file in staged)
            {
                try { File.Move(file.Temp, file.Target); }
                catch (IOException ex) { throw new IOException($"提交 {file.Target} 失败，已完成 {moved} 项。{ex.Message}", ex); }
                moved++;
            }
            publish();
        }
        catch (Exception error)
        {
            var errors = new List<Exception> { error };
            for (int i = staged.Count - 1; i >= 0; --i)
            {
                var file = staged[i];
                try { File.Delete(i < moved ? file.Target : file.Temp); }
                catch (Exception cleanup) { errors.Add(cleanup); }
            }
            if (errors.Count > 1) throw new AggregateException(errors);
            throw;
        }
    }
}
