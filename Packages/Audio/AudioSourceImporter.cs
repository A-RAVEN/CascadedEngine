using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;
using Scripting.Managed.Assets;

namespace Cascaded.Audio;

public sealed record AudioImportSettings(
    AudioLoadMode LoadMode = AudioLoadMode.Auto,
    bool ForceMono = false,
    uint TargetSampleRate = 48000,
    ulong LoopStartFrame = 0,
    ulong LoopEndFrame = 0);

/// <summary>
/// 双载荷二进制音频产物（CAAU / .aud）导入器：
/// 参照 CATX/.tex 与 CAMH/.mesh 的 CAResources -> CAAssets 镜像路径约定；
/// 可选只读解析 3D-08 旁路 &lt;file&gt;.meta 中的 "import" 段（无 .meta 时不写盘并按自动阈值决策）。
/// </summary>
public static class AudioSourceImporter
{
    private static readonly string[] SupportedExtensions = { ".wav", ".ogg", ".mp3", ".flac" };

    public static bool IsSupportedAudioSource(string relativePath)
    {
        if (string.IsNullOrWhiteSpace(relativePath)) return false;
        foreach (string ext in SupportedExtensions)
            if (relativePath.EndsWith(ext, StringComparison.OrdinalIgnoreCase)) return true;
        return false;
    }

    public static string MirrorAudPath(string relativeSourcePath)
    {
        if (string.IsNullOrWhiteSpace(relativeSourcePath))
            throw new ArgumentException("Audio source path cannot be empty.", nameof(relativeSourcePath));
        string norm = relativeSourcePath.Trim().Replace('\\', '/').TrimStart('/');
        if (norm.EndsWith(".aud", StringComparison.OrdinalIgnoreCase))
            return norm;
        int dot = norm.LastIndexOf('.');
        int slash = norm.LastIndexOf('/');
        return (dot > slash ? norm[..dot] : norm) + ".aud";
    }

    /// <summary>只读解析旁路 .meta 的可选 "import" 段；缺失 .meta 或无 import 段时返回默认值且绝不写盘。</summary>
    public static AudioImportSettings ReadImportSettings(string sourceFullPath)
    {
        var defaults = new AudioImportSettings();
        if (string.IsNullOrWhiteSpace(sourceFullPath)) return defaults;
        string metaPath = AssetMeta.MetaPathFor(sourceFullPath);
        if (!File.Exists(metaPath)) return defaults;
        try
        {
            using var doc = JsonDocument.Parse(File.ReadAllBytes(metaPath));
            if (doc.RootElement.ValueKind != JsonValueKind.Object ||
                !doc.RootElement.TryGetProperty("import", out var imp) ||
                imp.ValueKind != JsonValueKind.Object)
                return defaults;

            AudioLoadMode mode = defaults.LoadMode;
            if (imp.TryGetProperty("loadMode", out var modeEl) && modeEl.ValueKind == JsonValueKind.String)
            {
                string m = (modeEl.GetString() ?? string.Empty).Trim().ToLowerInvariant();
                mode = m switch
                {
                    "preload" => AudioLoadMode.Preload,
                    "stream" => AudioLoadMode.Stream,
                    _ => AudioLoadMode.Auto
                };
            }
            bool forceMono = imp.TryGetProperty("forceMono", out var monoEl) && monoEl.ValueKind == JsonValueKind.True;
            uint rate = defaults.TargetSampleRate;
            if (imp.TryGetProperty("targetSampleRate", out var rateEl) && rateEl.ValueKind == JsonValueKind.Number && rateEl.TryGetUInt32(out uint parsedRate) && parsedRate >= 8000 && parsedRate <= 192000)
                rate = parsedRate;
            ulong loopStart = imp.TryGetProperty("loopStartFrame", out var lsEl) && lsEl.ValueKind == JsonValueKind.Number && lsEl.TryGetUInt64(out ulong ls) ? ls : 0;
            ulong loopEnd = imp.TryGetProperty("loopEndFrame", out var leEl) && leEl.ValueKind == JsonValueKind.Number && leEl.TryGetUInt64(out ulong le) ? le : 0;
            return new AudioImportSettings(mode, forceMono, rate, loopStart, loopEnd);
        }
        catch (JsonException ex)
        {
            throw new InvalidDataException($"音频导入配置 .meta JSON 无效：{metaPath}（{ex.Message}）", ex);
        }
    }

    public static unsafe CaauHeader ReadHeader(string caauFullPath)
    {
        Span<byte> err = stackalloc byte[512];
        int rc;
        CaauHeader header;
        fixed (byte* errPtr = err)
        {
            rc = AudioNative.ca_audio_read_caau_header(caauFullPath, out header, errPtr, err.Length);
        }
        if (rc != 0)
            throw new InvalidDataException($"读取 CAAU 音频产物失败：{caauFullPath}（{AudioNative.ReadErrorString(err)}）");
        return header;
    }

    internal static string SafeContentPath(string root, string relativePath)
    {
        if (string.IsNullOrWhiteSpace(root))
            throw new ArgumentException("Root directory cannot be empty.", nameof(root));
        if (string.IsNullOrWhiteSpace(relativePath) || Path.IsPathRooted(relativePath))
            throw new ArgumentException($"Invalid relative asset path: '{relativePath}'", nameof(relativePath));
        string norm = relativePath.Trim().Replace('\\', '/').TrimStart('/');
        foreach (string seg in norm.Split('/'))
        {
            if (seg.Length == 0 || seg == "." || seg == ".." || seg.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
                throw new ArgumentException($"Invalid path segment in '{relativePath}'", nameof(relativePath));
        }
        string fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(root));
        string full = Path.GetFullPath(Path.Combine(fullRoot, norm.Replace('/', Path.DirectorySeparatorChar)));
        var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        if (!full.StartsWith(fullRoot + Path.DirectorySeparatorChar, cmp))
            throw new ArgumentException($"Path escapes root directory: '{relativePath}'", nameof(relativePath));
        return full;
    }

    public static unsafe string ImportFile(
        string contentRoot,
        string productRoot,
        string relativeSourcePath,
        AudioImportSettings settingsOverride = null)
    {
        if (string.IsNullOrWhiteSpace(contentRoot) || string.IsNullOrWhiteSpace(productRoot))
            throw new ArgumentException("contentRoot and productRoot must be non-empty.");
        string srcFull = SafeContentPath(contentRoot, relativeSourcePath);
        if (!File.Exists(srcFull))
            throw new FileNotFoundException($"找不到音频源文件：{relativeSourcePath}", srcFull);

        string mirrorRel = MirrorAudPath(relativeSourcePath);
        string dstFull = SafeContentPath(productRoot, mirrorRel);
        var settings = settingsOverride ?? ReadImportSettings(srcFull);
        string parentDir = Path.GetDirectoryName(dstFull);
        if (!string.IsNullOrEmpty(parentDir))
            Directory.CreateDirectory(parentDir);

        string tempFull = dstFull + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            Span<byte> err = stackalloc byte[512];
            int rc;
            fixed (byte* errPtr = err)
            {
                rc = AudioNative.ca_audio_import_to_caau(
                    srcFull,
                    tempFull,
                    (int)settings.LoadMode,
                    settings.ForceMono ? 1 : 0,
                    settings.TargetSampleRate,
                    settings.LoopStartFrame,
                    settings.LoopEndFrame,
                    errPtr,
                    err.Length);
            }
            if (rc != 0)
                throw new InvalidDataException($"导入音频失败：{relativeSourcePath}（{AudioNative.ReadErrorString(err)}）");
            // Validate newly written CAAU header before replacing live product.
            _ = ReadHeader(tempFull);
            File.Move(tempFull, dstFull, overwrite: true);
        }
        catch
        {
            try { if (File.Exists(tempFull)) File.Delete(tempFull); } catch { }
            throw;
        }
        return mirrorRel;
    }

    public static string EnsureImported(
        string contentRoot,
        string productRoot,
        string relativeSourcePath,
        AudioImportSettings settingsOverride = null)
    {
        if (string.IsNullOrWhiteSpace(productRoot))
            throw new ArgumentException("productRoot must be non-empty.", nameof(productRoot));
        string norm = (relativeSourcePath ?? string.Empty).Trim().Replace('\\', '/').TrimStart('/');
        bool isAudRef = norm.EndsWith(".aud", StringComparison.OrdinalIgnoreCase);
        string mirrorRel = MirrorAudPath(norm);
        string dstFull = SafeContentPath(productRoot, mirrorRel);

        // Locate optional source file under contentRoot (CAResources). In sourceless/standalone CAAssets mode,
        // contentRoot may be null or absent; a valid pre-imported .aud in productRoot is used directly.
        string effectiveSourceRel = null;
        string srcFull = null;
        if (!string.IsNullOrWhiteSpace(contentRoot) && Directory.Exists(contentRoot))
        {
            if (isAudRef)
            {
                string stem = mirrorRel[..^4];
                foreach (string ext in SupportedExtensions)
                {
                    string candidateRel = stem + ext;
                    string candidateFull = SafeContentPath(contentRoot, candidateRel);
                    if (File.Exists(candidateFull))
                    {
                        effectiveSourceRel = candidateRel;
                        srcFull = candidateFull;
                        break;
                    }
                }
            }
            else
            {
                string candidateFull = SafeContentPath(contentRoot, norm);
                if (File.Exists(candidateFull))
                {
                    effectiveSourceRel = norm;
                    srcFull = candidateFull;
                }
            }
        }

        if (srcFull == null)
        {
            if (File.Exists(dstFull) && settingsOverride == null)
            {
                _ = ReadHeader(dstFull);
                return mirrorRel;
            }
            throw new FileNotFoundException($"找不到音频资产或源文件：{relativeSourcePath}", isAudRef ? dstFull : norm);
        }

        if (File.Exists(dstFull) && settingsOverride == null)
        {
            DateTime srcTime = File.GetLastWriteTimeUtc(srcFull);
            string metaPath = AssetMeta.MetaPathFor(srcFull);
            if (File.Exists(metaPath))
            {
                DateTime metaTime = File.GetLastWriteTimeUtc(metaPath);
                if (metaTime > srcTime) srcTime = metaTime;
            }
            if (File.GetLastWriteTimeUtc(dstFull) >= srcTime)
            {
                try
                {
                    _ = ReadHeader(dstFull);
                    return mirrorRel;
                }
                catch (Exception)
                {
                    // Re-import if existing product is stale or corrupt.
                }
            }
        }
        return ImportFile(contentRoot, productRoot, effectiveSourceRel, settingsOverride);
    }

    public static IReadOnlyList<string> ImportAll(string contentRoot, string productRoot)
    {
        var imported = new List<string>();
        if (string.IsNullOrWhiteSpace(contentRoot) || !Directory.Exists(contentRoot))
            return imported;
        foreach (string file in Directory.EnumerateFiles(contentRoot, "*", SearchOption.AllDirectories))
        {
            if ((File.GetAttributes(file) & FileAttributes.ReparsePoint) != 0) continue;
            string rel = Path.GetRelativePath(contentRoot, file).Replace('\\', '/');
            if (AssetMeta.IsMetaPath(rel) || AssetMeta.IsRestrictedSegmentPath(rel)) continue;
            if (!IsSupportedAudioSource(rel)) continue;
            imported.Add(EnsureImported(contentRoot, productRoot, rel));
        }
        return imported;
    }
}
