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

    /// <summary>
    /// 后端只读守卫（ASSET-06 D5）：拦截对无源只读导入产物及包含无源只读后代之父目录的任何写操作
    ///（create / rename / move / delete），明确指出受保护产物与缺失的 <c>CAResources/</c> 源路径；
    /// 工程原生资产（.scene/.mat/.cue/.rml/.rcss）与不含只读产物的目录保持 100% 正常创作能力。
    /// </summary>
    internal static void EnsureNotProtectedSourcelessArtifact(
        string contentRoot,
        string relativePath,
        bool isDirectory,
        string operation)
    {
        if (string.IsNullOrWhiteSpace(contentRoot) || string.IsNullOrWhiteSpace(relativePath))
            return;
        string fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot));
        if (!string.Equals(Path.GetFileName(fullRoot), AssetArtifactManifest.AssetRootName, StringComparison.OrdinalIgnoreCase))
            return;
        string projectRoot = Path.GetDirectoryName(fullRoot);
        if (string.IsNullOrWhiteSpace(projectRoot) || !AssetArtifactManifest.Exists(projectRoot))
        {
            string envRoot = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT");
            if (!string.IsNullOrWhiteSpace(envRoot) && AssetArtifactManifest.Exists(envRoot))
                projectRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(envRoot));
            else
                return;
        }
        if (!AssetArtifactManifest.TryLoad(projectRoot, out var manifest, out string errCode, out string errMsg))
        {
            throw new InvalidOperationException(
                $"无法{operation} \"{relativePath}\"：工程 AssetArtifacts.json 无法加载（{errCode}: {errMsg}），出于只读保护策略拒绝写操作");
        }
        if (manifest.Entries.Count == 0)
            return;

        string norm = relativePath.Trim().Replace('\\', '/').Trim('/');
        if (norm.Length == 0) return;

        foreach (var entry in manifest.Entries)
        {
            bool isManagedSubAsset = !string.IsNullOrEmpty(entry.SubAssetKey);
            bool sourceExists = AssetArtifactManifest.SourceExists(projectRoot, entry);
            if (!isManagedSubAsset && sourceExists)
                continue;

            bool hitsExact = string.Equals(entry.ProductPath, norm, StringComparison.OrdinalIgnoreCase);
            bool hitsDescendant = isDirectory &&
                entry.ProductPath.StartsWith(norm + "/", StringComparison.OrdinalIgnoreCase);
            if (hitsExact || hitsDescendant)
            {
                if (isManagedSubAsset)
                {
                    if (hitsDescendant && !hitsExact)
                    {
                        throw new InvalidOperationException(
                            $"无法{operation}目录 \"{norm}\"：其下包含受管只读子产物 \"{entry.ProductPath}\"（归属源 CAResources/{entry.SourcePath}，请操作源文件或提取独立副本）");
                    }
                    throw new InvalidOperationException(
                        $"无法{operation}受管只读子产物 \"{entry.ProductPath}\"（归属源 CAResources/{entry.SourcePath}，请操作源文件或使用 Extract 提取独立副本）");
                }
                if (hitsDescendant && !hitsExact)
                {
                    throw new InvalidOperationException(
                        $"无法{operation}目录 \"{norm}\"：其下包含无源只读导入产物 \"{entry.ProductPath}\"（缺失源文件 CAResources/{entry.SourcePath}，请先拉取源文件后再修改）");
                }
                throw new InvalidOperationException(
                    $"无法{operation}无源只读导入产物 \"{entry.ProductPath}\"：本地缺少源文件 CAResources/{entry.SourcePath}，请先拉取源文件后再修改或重导入");
            }
        }
    }

    internal string CreateDeclared(string contentRoot, string directory, string name, string generation, string typeId,
        bool autoCreateParent = false)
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
            EnsureNotProtectedSourcelessArtifact(contentRoot, key, isDirectory: false, "创建覆盖");
            EnsureNotProtectedSourcelessArtifact(m_registry.GetResourceRootPath(), key, isDirectory: false, "创建覆盖");
            string source = AuthoringPath(contentRoot, key);
            string product = AuthoringPath(m_registry.GetResourceRootPath(), key);
            string parentDir = Path.GetDirectoryName(source);
            if (autoCreateParent && !string.IsNullOrEmpty(parentDir) && !Directory.Exists(parentDir))
                Directory.CreateDirectory(parentDir);
            if (!Directory.Exists(parentDir)) throw new DirectoryNotFoundException(directory);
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

    private static string NormalizeDirectory(string directory)
    {
        if (string.IsNullOrEmpty(directory)) return string.Empty;
        if (directory.Contains('\\') || directory.StartsWith('/') || directory.EndsWith('/') ||
            directory.Contains("//", StringComparison.Ordinal))
            throw new ArgumentException($"非法目录路径 {directory}");
        foreach (string seg in directory.Split('/')) CheckSegment(seg);
        return directory;
    }

    private static string NormalizeRelativePath(string relativePath)
    {
        if (string.IsNullOrWhiteSpace(relativePath))
            throw new ArgumentException("目标路径不能为空");
        if (relativePath.Contains('\\') || relativePath.StartsWith('/') || relativePath.EndsWith('/') ||
            relativePath.Contains("//", StringComparison.Ordinal))
            throw new ArgumentException($"非法相对路径 {relativePath}");
        foreach (string seg in relativePath.Split('/')) CheckSegment(seg);
        return relativePath;
    }

    private static void EnsureNoReparsePointInSubtree(string directoryPath)
    {
        if ((File.GetAttributes(directoryPath) & FileAttributes.ReparsePoint) != 0)
            throw new IOException($"不支持链接目录 {directoryPath}");
        foreach (string entry in Directory.EnumerateFileSystemEntries(directoryPath, "*", SearchOption.TopDirectoryOnly))
        {
            var attrs = File.GetAttributes(entry);
            if ((attrs & FileAttributes.ReparsePoint) != 0)
                throw new IOException($"目录内包含链接路径，拒绝递归操作：{entry}");
            if ((attrs & FileAttributes.Directory) != 0)
                EnsureNoReparsePointInSubtree(entry);
        }
    }

    internal static string CreateWithCreator(string contentRoot, string directory, string name,
        IAssetCreator creator, string resourceRoot = null, Func<string, bool> hasRegistered = null,
        bool autoCreateParent = false)
    {
        ArgumentNullException.ThrowIfNull(creator);
        lock (SceneIO)
        {
            var d = creator.Descriptor;
            string normDir = NormalizeDirectory(directory);
            CheckSegment(name);
            string leaf = name;
            if (!d.IsDirectory && !string.IsNullOrEmpty(d.Extension))
            {
                if (leaf.EndsWith(d.Extension, StringComparison.OrdinalIgnoreCase))
                    leaf = leaf[..^d.Extension.Length];
                if (leaf.Length == 0 || leaf.Contains('.'))
                    throw new ArgumentException("只需输入不带后缀的文件名");
                CheckSegment(leaf);
            }
            string key = (normDir.Length == 0 ? string.Empty : normDir + "/") +
                         (d.IsDirectory ? leaf : leaf + d.Extension);
            EnsureNotProtectedSourcelessArtifact(contentRoot, key, isDirectory: d.IsDirectory, "创建覆盖");
            if (!string.IsNullOrEmpty(resourceRoot))
                EnsureNotProtectedSourcelessArtifact(resourceRoot, key, isDirectory: d.IsDirectory, "创建覆盖");
            string target = AuthoringPath(contentRoot, key);
            string parentDir = Path.GetDirectoryName(target);
            if (autoCreateParent && !string.IsNullOrEmpty(parentDir) && !Directory.Exists(parentDir))
                Directory.CreateDirectory(parentDir);
            if (string.IsNullOrEmpty(parentDir) || !Directory.Exists(parentDir))
                throw new DirectoryNotFoundException(normDir.Length == 0 ? contentRoot : normDir);
            if (File.Exists(target) || Directory.Exists(target))
                throw new IOException($"目标已存在 {key}");
            if (!d.IsDirectory && !string.IsNullOrEmpty(resourceRoot))
            {
                string product = AuthoringPath(resourceRoot, key);
                if (File.Exists(product) || Directory.Exists(product) || hasRegistered?.Invoke(key) == true)
                    throw new IOException($"产物或登记已存在 {key}");
            }

            if (d.IsDirectory)
            {
                Directory.CreateDirectory(target);
                return key;
            }

            var ctx = new AssetCreationContext(Path.GetFullPath(contentRoot), normDir, leaf, key);
            byte[] bytes = creator.CreateContent(ctx) ?? Array.Empty<byte>();
            string temp = target + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                using (var fs = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                    fs.Write(bytes);
                File.Move(temp, target);
            }
            catch
            {
                try { if (File.Exists(temp)) File.Delete(temp); } catch { }
                throw;
            }
            return key;
        }
    }

    private static void ValidateExtensionChange(string oldKey, string sourceFullPath, string newKey, AssetTargetRoot? rootHint = null)
    {
        string oldExt = Path.GetExtension(oldKey);
        string newExt = Path.GetExtension(newKey);
        if (string.Equals(oldExt, newExt, StringComparison.OrdinalIgnoreCase))
            return;

        var oldMode = AssetTypeCapabilities.ResolveIdentityStorage(oldKey, sourceFullPath, rootHint);
        var newMode = AssetTypeCapabilities.ResolveIdentityStorage(newKey, null, rootHint);
        if (oldMode == AssetIdentityStorageMode.EmbeddedHeader)
        {
            throw new ArgumentException(
                $"禁止更改结构化资产 {oldKey} 的文件后缀（{oldExt} -> {newExt}），避免破坏编解码器与文件头身份语义");
        }
        if (oldMode != newMode)
        {
            throw new ArgumentException(
                $"禁止通过改后缀跨身份存储策略变更资产类型：{oldKey}（{oldMode}）-> {newKey}（{newMode}）");
        }
        if (AssetTypeCapabilities.TryResolvePolicy(oldKey, out var oldPol) &&
            AssetTypeCapabilities.TryResolvePolicy(newKey, out var newPol) &&
            oldPol.TargetRoot != newPol.TargetRoot)
        {
            throw new ArgumentException(
                $"禁止通过改后缀跨根目录归属变更资产类型：{oldKey}（{oldPol.TargetRoot}）-> {newKey}（{newPol.TargetRoot}）");
        }
        if (rootHint.HasValue &&
            AssetTypeCapabilities.TryResolvePolicy(newKey, out var targetPol) &&
            targetPol.TargetRoot != rootHint.Value)
        {
            throw new ArgumentException(
                $"禁止在 {rootHint.Value} 根目录下将文件改后缀为归属 {targetPol.TargetRoot} 的扩展名：{oldKey} -> {newKey}");
        }
    }

    internal static string RenameEntry(string contentRoot, string relativePath, string newName,
        string resourceRoot = null, Func<string, bool> hasRegistered = null, Action<string> releaseRegistered = null)
    {
        lock (SceneIO)
        {
            string oldKey = NormalizeRelativePath(relativePath);
            if (AssetMeta.IsMetaPath(oldKey))
                throw new ArgumentException("不能直接重命名内部 .meta 文件");
            string source = AuthoringPath(contentRoot, oldKey);
            bool isFile = File.Exists(source);
            bool isDir = !isFile && Directory.Exists(source);
            if (!isFile && !isDir)
            {
                EnsureNotProtectedSourcelessArtifact(contentRoot, oldKey, isDirectory: false, "重命名");
                if (!string.IsNullOrEmpty(resourceRoot))
                    EnsureNotProtectedSourcelessArtifact(resourceRoot, oldKey, isDirectory: false, "重命名");
                throw new FileNotFoundException($"找不到要重命名的目标：{oldKey}");
            }
            EnsureNotProtectedSourcelessArtifact(contentRoot, oldKey, isDirectory: isDir, "重命名");
            if (!string.IsNullOrEmpty(resourceRoot))
                EnsureNotProtectedSourcelessArtifact(resourceRoot, oldKey, isDirectory: isDir, "重命名");

            CheckSegment(newName);
            string finalName = newName;
            if (isFile)
            {
                string oldExt = Path.GetExtension(oldKey);
                if (!string.IsNullOrEmpty(oldExt) && !finalName.Contains('.'))
                    finalName += oldExt;
                CheckSegment(finalName);
                if (AssetMeta.IsMetaPath(finalName))
                    throw new ArgumentException("不能将文件重命名为 .meta 后缀");
            }

            int slash = oldKey.LastIndexOf('/');
            string parentRel = slash >= 0 ? oldKey[..slash] : string.Empty;
            string newKey = parentRel.Length == 0 ? finalName : parentRel + "/" + finalName;
            if (string.Equals(oldKey, newKey, OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
                throw new ArgumentException("新名称与原名称相同");
            EnsureNotProtectedSourcelessArtifact(contentRoot, newKey, isDirectory: isDir, "重命名覆盖");
            if (!string.IsNullOrEmpty(resourceRoot))
                EnsureNotProtectedSourcelessArtifact(resourceRoot, newKey, isDirectory: isDir, "重命名覆盖");

            if (isFile)
            {
                AssetTargetRoot? rootHint = AssetIdentityIndex.InferRootHint(
                    Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot)), null);
                ValidateExtensionChange(oldKey, source, newKey, rootHint);
            }

            string dest = AuthoringPath(contentRoot, newKey);
            if (File.Exists(dest) || Directory.Exists(dest))
                throw new IOException($"目标已存在 {newKey}");
            if (!string.IsNullOrEmpty(resourceRoot))
            {
                string newProd = AuthoringPath(resourceRoot, newKey);
                if (File.Exists(newProd) || Directory.Exists(newProd) || hasRegistered?.Invoke(newKey) == true)
                    throw new IOException($"目标产物或登记已存在 {newKey}");
            }

            if (isFile)
            {
                string oldMeta = AssetMeta.MetaPathFor(source);
                string newMeta = AssetMeta.MetaPathFor(dest);
                bool hasMeta = File.Exists(oldMeta);
                if (hasMeta)
                {
                    if ((File.GetAttributes(oldMeta) & FileAttributes.ReparsePoint) != 0)
                        throw new IOException($"不支持链接 .meta 文件 {oldMeta}");
                    if (File.Exists(newMeta))
                        throw new IOException($"目标 .meta 已存在 {newKey}.meta");
                }
                File.Move(source, dest);
                if (hasMeta) File.Move(oldMeta, newMeta);
                releaseRegistered?.Invoke(oldKey);
                if (!string.IsNullOrEmpty(resourceRoot))
                {
                    string oldProd = AuthoringPath(resourceRoot, oldKey);
                    string newProd = AuthoringPath(resourceRoot, newKey);
                    if (File.Exists(oldProd) && !string.Equals(oldProd, source, OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
                    {
                        Directory.CreateDirectory(Path.GetDirectoryName(newProd));
                        File.Move(oldProd, newProd);
                    }
                }
            }
            else
            {
                EnsureNoReparsePointInSubtree(source);
                string oldProdDir = null;
                string newProdDir = null;
                bool moveProdDir = false;
                if (!string.IsNullOrEmpty(resourceRoot))
                {
                    oldProdDir = AuthoringPath(resourceRoot, oldKey);
                    newProdDir = AuthoringPath(resourceRoot, newKey);
                    if (Directory.Exists(oldProdDir) &&
                        !string.Equals(oldProdDir, source, OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
                    {
                        EnsureNoReparsePointInSubtree(oldProdDir);
                        moveProdDir = true;
                    }
                }
                if (releaseRegistered != null)
                {
                    foreach (string child in Directory.EnumerateFiles(source, "*", SearchOption.AllDirectories))
                    {
                        string childKey = Path.GetRelativePath(contentRoot, child).Replace('\\', '/');
                        releaseRegistered(childKey);
                    }
                }
                Directory.Move(source, dest);
                if (moveProdDir)
                {
                    Directory.CreateDirectory(Path.GetDirectoryName(newProdDir));
                    Directory.Move(oldProdDir, newProdDir);
                }
            }
            return newKey;
        }
    }

    internal static void DeleteEntry(string contentRoot, string relativePath,
        string resourceRoot = null, Action<string> releaseRegistered = null)
    {
        lock (SceneIO)
        {
            string key = NormalizeRelativePath(relativePath);
            if (AssetMeta.IsMetaPath(key))
                throw new ArgumentException("不能直接删除内部 .meta 文件");
            string target = AuthoringPath(contentRoot, key);
            bool isFile = File.Exists(target);
            bool isDir = !isFile && Directory.Exists(target);
            if (!isFile && !isDir)
            {
                EnsureNotProtectedSourcelessArtifact(contentRoot, key, isDirectory: false, "删除");
                if (!string.IsNullOrEmpty(resourceRoot))
                    EnsureNotProtectedSourcelessArtifact(resourceRoot, key, isDirectory: false, "删除");
                throw new FileNotFoundException($"找不到要删除的目标：{key}");
            }
            EnsureNotProtectedSourcelessArtifact(contentRoot, key, isDirectory: isDir, "删除");
            if (!string.IsNullOrEmpty(resourceRoot))
                EnsureNotProtectedSourcelessArtifact(resourceRoot, key, isDirectory: isDir, "删除");

            if (isFile)
            {
                string metaPath = AssetMeta.MetaPathFor(target);
                bool hasMeta = File.Exists(metaPath);
                if (hasMeta && (File.GetAttributes(metaPath) & FileAttributes.ReparsePoint) != 0)
                    throw new IOException($"不支持链接 .meta 文件 {metaPath}");
                File.Delete(target);
                if (hasMeta) File.Delete(metaPath);
                releaseRegistered?.Invoke(key);
                if (!string.IsNullOrEmpty(resourceRoot))
                {
                    string prod = AuthoringPath(resourceRoot, key);
                    if (File.Exists(prod) && !string.Equals(prod, target, OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
                        File.Delete(prod);
                }
            }
            else
            {
                EnsureNoReparsePointInSubtree(target);
                string prodDir = null;
                bool deleteProdDir = false;
                if (!string.IsNullOrEmpty(resourceRoot))
                {
                    prodDir = AuthoringPath(resourceRoot, key);
                    if (Directory.Exists(prodDir) &&
                        !string.Equals(prodDir, target, OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
                    {
                        EnsureNoReparsePointInSubtree(prodDir);
                        deleteProdDir = true;
                    }
                }
                if (releaseRegistered != null)
                {
                    foreach (string child in Directory.EnumerateFiles(target, "*", SearchOption.AllDirectories))
                    {
                        string childKey = Path.GetRelativePath(contentRoot, child).Replace('\\', '/');
                        releaseRegistered(childKey);
                    }
                }
                Directory.Delete(target, recursive: true);
                if (deleteProdDir)
                {
                    Directory.Delete(prodDir, recursive: true);
                }
            }
        }
    }

    internal static string MoveEntry(string contentRoot, string relativePath, string targetDirectory,
        string resourceRoot = null, Func<string, bool> hasRegistered = null, Action<string> releaseRegistered = null)
    {
        lock (SceneIO)
        {
            string oldKey = NormalizeRelativePath(relativePath);
            if (AssetMeta.IsMetaPath(oldKey))
                throw new ArgumentException("不能直接移动内部 .meta 文件");
            string normDir = NormalizeDirectory(targetDirectory ?? string.Empty);
            string source = AuthoringPath(contentRoot, oldKey);
            bool isFile = File.Exists(source);
            bool isDir = !isFile && Directory.Exists(source);
            if (!isFile && !isDir)
            {
                EnsureNotProtectedSourcelessArtifact(contentRoot, oldKey, isDirectory: false, "移动");
                if (!string.IsNullOrEmpty(resourceRoot))
                    EnsureNotProtectedSourcelessArtifact(resourceRoot, oldKey, isDirectory: false, "移动");
                throw new FileNotFoundException($"找不到要移动的目标：{oldKey}");
            }
            EnsureNotProtectedSourcelessArtifact(contentRoot, oldKey, isDirectory: isDir, "移动");
            if (!string.IsNullOrEmpty(resourceRoot))
                EnsureNotProtectedSourcelessArtifact(resourceRoot, oldKey, isDirectory: isDir, "移动");

            string destDirFull = normDir.Length == 0 ? Path.GetFullPath(contentRoot) : AuthoringPath(contentRoot, normDir);
            if (!Directory.Exists(destDirFull))
                throw new DirectoryNotFoundException($"目标目录不存在：{normDir}");

            var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
            if (isDir && (string.Equals(normDir, oldKey, cmp) || normDir.StartsWith(oldKey + "/", cmp)))
                throw new ArgumentException($"不能将目录 {oldKey} 移动到自身或子目录 {normDir} 下");

            int slash = oldKey.LastIndexOf('/');
            string leaf = slash >= 0 ? oldKey[(slash + 1)..] : oldKey;
            string newKey = normDir.Length == 0 ? leaf : normDir + "/" + leaf;
            if (string.Equals(oldKey, newKey, cmp))
                throw new ArgumentException("目标目录与原所在目录相同");
            EnsureNotProtectedSourcelessArtifact(contentRoot, newKey, isDirectory: isDir, "移动覆盖");
            if (!string.IsNullOrEmpty(resourceRoot))
                EnsureNotProtectedSourcelessArtifact(resourceRoot, newKey, isDirectory: isDir, "移动覆盖");

            string dest = AuthoringPath(contentRoot, newKey);
            if (File.Exists(dest) || Directory.Exists(dest))
                throw new IOException($"目标已存在 {newKey}");
            if (!string.IsNullOrEmpty(resourceRoot))
            {
                string newProd = AuthoringPath(resourceRoot, newKey);
                if (File.Exists(newProd) || Directory.Exists(newProd) || hasRegistered?.Invoke(newKey) == true)
                    throw new IOException($"目标产物或登记已存在 {newKey}");
            }

            if (isFile)
            {
                string oldMeta = AssetMeta.MetaPathFor(source);
                string newMeta = AssetMeta.MetaPathFor(dest);
                bool hasMeta = File.Exists(oldMeta);
                if (hasMeta)
                {
                    if ((File.GetAttributes(oldMeta) & FileAttributes.ReparsePoint) != 0)
                        throw new IOException($"不支持链接 .meta 文件 {oldMeta}");
                    if (File.Exists(newMeta))
                        throw new IOException($"目标 .meta 已存在 {newKey}.meta");
                }
                File.Move(source, dest);
                if (hasMeta) File.Move(oldMeta, newMeta);
                releaseRegistered?.Invoke(oldKey);
                if (!string.IsNullOrEmpty(resourceRoot))
                {
                    string oldProd = AuthoringPath(resourceRoot, oldKey);
                    string newProd = AuthoringPath(resourceRoot, newKey);
                    if (File.Exists(oldProd) && !string.Equals(oldProd, source, cmp))
                    {
                        Directory.CreateDirectory(Path.GetDirectoryName(newProd));
                        File.Move(oldProd, newProd);
                    }
                }
            }
            else
            {
                EnsureNoReparsePointInSubtree(source);
                string oldProdDir = null;
                string newProdDir = null;
                bool moveProdDir = false;
                if (!string.IsNullOrEmpty(resourceRoot))
                {
                    oldProdDir = AuthoringPath(resourceRoot, oldKey);
                    newProdDir = AuthoringPath(resourceRoot, newKey);
                    if (Directory.Exists(oldProdDir) && !string.Equals(oldProdDir, source, cmp))
                    {
                        EnsureNoReparsePointInSubtree(oldProdDir);
                        moveProdDir = true;
                    }
                }
                if (releaseRegistered != null)
                {
                    foreach (string child in Directory.EnumerateFiles(source, "*", SearchOption.AllDirectories))
                    {
                        string childKey = Path.GetRelativePath(contentRoot, child).Replace('\\', '/');
                        if (!AssetMeta.IsMetaPath(childKey)) releaseRegistered(childKey);
                    }
                }
                Directory.Move(source, dest);
                if (moveProdDir)
                {
                    Directory.CreateDirectory(Path.GetDirectoryName(newProdDir));
                    Directory.Move(oldProdDir, newProdDir);
                }
            }
            return newKey;
        }
    }

    internal static string DuplicateEntry(string contentRoot, string relativePath, string newName,
        string resourceRoot = null, Func<string, bool> hasRegistered = null)
    {
        lock (SceneIO)
        {
            string oldKey = NormalizeRelativePath(relativePath);
            if (AssetMeta.IsMetaPath(oldKey))
                throw new ArgumentException("不能直接复制内部 .meta 文件");
            string source = AuthoringPath(contentRoot, oldKey);
            if (!File.Exists(source))
                throw new FileNotFoundException($"找不到要复制的源文件：{oldKey}");

            CheckSegment(newName);
            string finalName = newName;
            string oldExt = Path.GetExtension(oldKey);
            if (!string.IsNullOrEmpty(oldExt) && !finalName.Contains('.'))
                finalName += oldExt;
            CheckSegment(finalName);
            if (AssetMeta.IsMetaPath(finalName))
                throw new ArgumentException("副本不能使用 .meta 后缀");

            int slash = oldKey.LastIndexOf('/');
            string parentRel = slash >= 0 ? oldKey[..slash] : string.Empty;
            string newKey = parentRel.Length == 0 ? finalName : parentRel + "/" + finalName;
            var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
            if (string.Equals(oldKey, newKey, cmp))
                throw new ArgumentException("副本名称不能与原文件相同");
            EnsureNotProtectedSourcelessArtifact(contentRoot, newKey, isDirectory: false, "复制覆盖");
            if (!string.IsNullOrEmpty(resourceRoot))
                EnsureNotProtectedSourcelessArtifact(resourceRoot, newKey, isDirectory: false, "复制覆盖");

            AssetTargetRoot? dupRootHint = AssetIdentityIndex.InferRootHint(
                Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot)), null);
            ValidateExtensionChange(oldKey, source, newKey, dupRootHint);

            string dest = AuthoringPath(contentRoot, newKey);
            if (File.Exists(dest) || Directory.Exists(dest))
                throw new IOException($"目标已存在 {newKey}");
            if (!string.IsNullOrEmpty(resourceRoot))
            {
                string newProd = AuthoringPath(resourceRoot, newKey);
                if (File.Exists(newProd) || Directory.Exists(newProd) || hasRegistered?.Invoke(newKey) == true)
                    throw new IOException($"目标产物或登记已存在 {newKey}");
            }

            string oldMeta = AssetMeta.MetaPathFor(source);
            bool hasMeta = File.Exists(oldMeta);
            if (hasMeta && (File.GetAttributes(oldMeta) & FileAttributes.ReparsePoint) != 0)
                throw new IOException($"不支持链接 .meta 文件 {oldMeta}");

            byte[] bytes = File.ReadAllBytes(source);
            string freshGuid = AssetMeta.NewGuid();
            if (AssetMeta.IsEngineStructuredAsset(oldKey, source) &&
                AssetMeta.TryReadHeaderGuid(bytes, out _, out _))
            {
                if (oldKey.EndsWith(".scene", StringComparison.OrdinalIgnoreCase))
                {
                    var parsedScene = Scene.SceneCodec.Decode(bytes, source);
                    parsedScene.AssetGuid = freshGuid;
                    bytes = Scene.SceneCodec.Encode(parsedScene);
                }
                else
                {
                    bytes = AssetMeta.WithHeaderGuid(bytes, freshGuid, indented: false);
                }
            }
            AssetMeta.WriteBytesAtomic(dest, bytes);

            if (hasMeta && AssetMeta.CanHaveSidecarMeta(newKey, dest))
                AssetMeta.WriteSidecarMeta(dest, freshGuid);
            return newKey;
        }
    }

    internal static string ResolveRevealPath(string contentRoot, string relativePath)
    {
        string key = NormalizeRelativePath(relativePath);
        string full = AuthoringPath(contentRoot, key);
        if (!File.Exists(full) && !Directory.Exists(full))
            throw new FileNotFoundException($"找不到要定位的目标：{key}");
        return full;
    }

    internal string CreateWithCreator(string contentRoot, string directory, string name, IAssetCreator creator,
        bool autoCreateParent = false)
    {
        string resRoot = m_registry.GetResourceRootPath();
        return CreateWithCreator(contentRoot, directory, name, creator, resRoot, key => m_registry.HasResource(key), autoCreateParent);
    }

    internal string RenameEntry(string contentRoot, string relativePath, string newName)
    {
        string resRoot = m_registry.GetResourceRootPath();
        return RenameEntry(contentRoot, relativePath, newName, resRoot,
            key => m_registry.HasResource(key),
            key =>
            {
                if (m_registry.HasResource(key)) m_registry.ReleaseResource(key);
                GameResourceReload.Entries.GetOrCreateValue(m_registry).Remove(key);
            });
    }

    internal string MoveEntry(string contentRoot, string relativePath, string targetDirectory)
    {
        string resRoot = m_registry.GetResourceRootPath();
        return MoveEntry(contentRoot, relativePath, targetDirectory, resRoot,
            key => m_registry.HasResource(key),
            key =>
            {
                if (m_registry.HasResource(key)) m_registry.ReleaseResource(key);
                GameResourceReload.Entries.GetOrCreateValue(m_registry).Remove(key);
            });
    }

    internal string DuplicateEntry(string contentRoot, string relativePath, string newName)
    {
        string resRoot = m_registry.GetResourceRootPath();
        return DuplicateEntry(contentRoot, relativePath, newName, resRoot, key => m_registry.HasResource(key));
    }

    internal void DeleteEntry(string contentRoot, string relativePath)
    {
        string resRoot = m_registry.GetResourceRootPath();
        DeleteEntry(contentRoot, relativePath, resRoot,
            key =>
            {
                if (m_registry.HasResource(key)) m_registry.ReleaseResource(key);
                GameResourceReload.Entries.GetOrCreateValue(m_registry).Remove(key);
            });
    }
}
