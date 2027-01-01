using System;
using System.Buffers;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;

namespace Scripting.Managed.Assets;

/// <summary>解析后的旁路 .meta 完整内容（向后兼容 1:1 guid + 可选 1:N subAssets 与 importSettings）。</summary>
public sealed class SidecarMetaData
{
    public int FormatVersion { get; init; } = AssetMeta.MetaFormatVersion;
    public string Guid { get; init; } = string.Empty;
    public Dictionary<string, string> SubAssets { get; init; } = new(StringComparer.Ordinal);
    public string ImportSettingsRawJson { get; init; }
}

/// <summary>
/// Godot 4 混合资源身份元数据辅助：
/// - 引擎自有结构化资产（.scene、[GameAsset]）在顶层 JSON 内嵌 "assetGuid"，不生成 .meta；
/// - 外部原生源文件（.png/.obj/.gltf/.glb/.slang/.wav 等，排除目录、.cs、.meta、obj/bin）按需使用旁路 &lt;file&gt;.meta；
/// - 文件夹一律不生成 .meta。
/// </summary>
public static class AssetMeta
{
    public const string MetaExtension = ".meta";
    public const int MetaFormatVersion = 1;
    private static readonly UTF8Encoding Utf8NoBom = new(false);

    public static bool IsMetaPath(string relativePath) =>
        !string.IsNullOrEmpty(relativePath) &&
        relativePath.EndsWith(MetaExtension, StringComparison.OrdinalIgnoreCase);

    public static string MetaPathFor(string path) => path + MetaExtension;

    public static bool TryNormalizeGuid(string raw, out string normalized)
    {
        normalized = null;
        if (string.IsNullOrWhiteSpace(raw)) return false;
        if (!Guid.TryParse(raw.Trim(), out Guid parsed) || parsed == Guid.Empty) return false;
        normalized = parsed.ToString("D");
        return true;
    }

    public static string NormalizeGuid(string raw) =>
        TryNormalizeGuid(raw, out string normalized)
            ? normalized
            : throw new ArgumentException($"非法资产 GUID：{raw}");

    public static string NewGuid() => Guid.NewGuid().ToString("D");

    public static bool IsRestrictedSegmentPath(string relativePath)
    {
        if (string.IsNullOrEmpty(relativePath)) return false;
        foreach (string seg in relativePath.Replace('\\', '/').Split('/'))
        {
            if (seg.Equals("obj", StringComparison.OrdinalIgnoreCase) ||
                seg.Equals("bin", StringComparison.OrdinalIgnoreCase) ||
                seg.EndsWith(".shlib", StringComparison.OrdinalIgnoreCase))
                return true;
        }
        return false;
    }

    /// <summary>判断文件是否为引擎自有结构化 JSON 资产（统一委派至 AssetTypeCapabilities 策略契约）。</summary>
    public static bool IsEngineStructuredAsset(string relativePath, string fullPath = null) =>
        AssetTypeCapabilities.ResolveIdentityStorage(relativePath, fullPath) == AssetIdentityStorageMode.EmbeddedHeader;

    /// <summary>判断文件是否允许旁路 .meta 身份文件（统一委派至 AssetTypeCapabilities 策略契约）。</summary>
    public static bool CanHaveSidecarMeta(string relativePath, string fullPath = null) =>
        AssetTypeCapabilities.ResolveIdentityStorage(relativePath, fullPath) == AssetIdentityStorageMode.SidecarMeta;

    internal static bool FileHasGeneratedAssetEnvelope(string fullPath)
    {
        if (string.IsNullOrEmpty(fullPath) || !File.Exists(fullPath)) return false;
        try
        {
            var info = new FileInfo(fullPath);
            if (info.Length <= 2 || info.Length > 16 * 1024 * 1024) return false;
            using var fs = new FileStream(fullPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
            Span<byte> peek = stackalloc byte[16];
            int peeked = fs.Read(peek);
            if (peeked <= 0 || !LooksLikeJsonObject(peek[..peeked])) return false;
            fs.Position = 0;
            byte[] bytes = new byte[info.Length];
            int read = 0;
            while (read < bytes.Length)
            {
                int c = fs.Read(bytes, read, bytes.Length - read);
                if (c == 0) break;
                read += c;
            }
            return HasGeneratedAssetEnvelope(bytes.AsSpan(0, read));
        }
        catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
        {
            return false;
        }
    }

    internal static bool HasGeneratedAssetEnvelope(ReadOnlySpan<byte> bytes)
    {
        if (!LooksLikeJsonObject(bytes)) return false;
        try
        {
            var reader = new Utf8JsonReader(bytes);
            if (!reader.Read() || reader.TokenType != JsonTokenType.StartObject) return false;
            bool hasType = false, hasVersion = false, hasData = false;
            while (reader.Read() && reader.TokenType == JsonTokenType.PropertyName)
            {
                string name = reader.GetString();
                if (!reader.Read()) return false;
                if (name == "type" && reader.TokenType == JsonTokenType.String) hasType = true;
                else if (name == "version" && reader.TokenType == JsonTokenType.Number) hasVersion = true;
                else if (name == "data") hasData = true;
                reader.Skip();
            }
            return hasType && hasVersion && hasData;
        }
        catch (JsonException)
        {
            return false;
        }
    }

    internal static bool LooksLikeJsonObject(ReadOnlySpan<byte> bytes)
    {
        int i = 0;
        if (bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) i = 3;
        while (i < bytes.Length && bytes[i] is (byte)' ' or (byte)'\t' or (byte)'\r' or (byte)'\n') i++;
        return i < bytes.Length && bytes[i] == (byte)'{';
    }

    public static bool TryReadHeaderGuid(ReadOnlySpan<byte> jsonBytes, out string guid, out string error)
    {
        guid = null;
        error = null;
        if (!LooksLikeJsonObject(jsonBytes)) return false;
        try
        {
            if (jsonBytes.Length >= 3 && jsonBytes[0] == 0xEF && jsonBytes[1] == 0xBB && jsonBytes[2] == 0xBF)
                jsonBytes = jsonBytes[3..];
            var reader = new Utf8JsonReader(jsonBytes);
            if (!reader.Read() || reader.TokenType != JsonTokenType.StartObject) return false;
            while (reader.Read() && reader.TokenType == JsonTokenType.PropertyName)
            {
                string prop = reader.GetString();
                if (!reader.Read()) return false;
                if (prop == "assetGuid")
                {
                    if (reader.TokenType == JsonTokenType.Null) return false;
                    if (reader.TokenType != JsonTokenType.String)
                    {
                        error = "assetGuid 必须是字符串";
                        return false;
                    }
                    string raw = reader.GetString();
                    if (!TryNormalizeGuid(raw, out guid))
                    {
                        error = $"assetGuid 不是合法 UUID：{raw}";
                        return false;
                    }
                    return true;
                }
                reader.Skip();
            }
            return false;
        }
        catch (JsonException ex)
        {
            error = ex.Message;
            return false;
        }
    }

    /// <summary>向顶层 JSON 对象插入或替换 "assetGuid" 属性，保留其他所有属性原样。</summary>
    public static byte[] WithHeaderGuid(ReadOnlySpan<byte> jsonBytes, string guid, bool indented = true)
    {
        string normalized = NormalizeGuid(guid);
        if (jsonBytes.Length >= 3 && jsonBytes[0] == 0xEF && jsonBytes[1] == 0xBB && jsonBytes[2] == 0xBF)
            jsonBytes = jsonBytes[3..];
        using var doc = JsonDocument.Parse(jsonBytes.ToArray());
        if (doc.RootElement.ValueKind != JsonValueKind.Object)
            throw new JsonException("顶层 JSON 不是对象，无法写入 assetGuid");
        var buffer = new ArrayBufferWriter<byte>();
        using var writer = new Utf8JsonWriter(buffer, new JsonWriterOptions { Indented = indented });
        writer.WriteStartObject();
        bool wroteGuid = false;
        foreach (var prop in doc.RootElement.EnumerateObject())
        {
            if (prop.NameEquals("assetGuid"))
            {
                if (!wroteGuid)
                {
                    writer.WriteString("assetGuid", normalized);
                    wroteGuid = true;
                }
                continue;
            }
            prop.WriteTo(writer);
            if (!wroteGuid && (prop.NameEquals("formatVersion") || prop.NameEquals("version")))
            {
                writer.WriteString("assetGuid", normalized);
                wroteGuid = true;
            }
        }
        if (!wroteGuid)
        {
            writer.WriteString("assetGuid", normalized);
        }
        writer.WriteEndObject();
        writer.Flush();
        return buffer.WrittenSpan.ToArray();
    }

    public static bool TryReadSidecarMeta(string metaFullPath, out SidecarMetaData meta, out string error)
    {
        meta = null;
        error = null;
        try
        {
            if ((File.GetAttributes(metaFullPath) & FileAttributes.ReparsePoint) != 0)
            {
                error = "不支持链接 .meta 文件";
                return false;
            }
            byte[] bytes = File.ReadAllBytes(metaFullPath);
            using var doc = JsonDocument.Parse(bytes);
            if (doc.RootElement.ValueKind != JsonValueKind.Object)
            {
                error = ".meta 根节点不是 JSON 对象";
                return false;
            }
            if (!doc.RootElement.TryGetProperty("formatVersion", out var verEl) ||
                verEl.ValueKind != JsonValueKind.Number || !verEl.TryGetInt32(out int ver) ||
                ver < 1 || ver > MetaFormatVersion)
            {
                error = ".meta 缺少或包含不支持的 formatVersion";
                return false;
            }
            if (!doc.RootElement.TryGetProperty("guid", out var guidEl) ||
                guidEl.ValueKind != JsonValueKind.String ||
                !TryNormalizeGuid(guidEl.GetString(), out string guid))
            {
                error = ".meta 缺少或包含非法 guid";
                return false;
            }
            var subAssets = new Dictionary<string, string>(StringComparer.Ordinal);
            if (doc.RootElement.TryGetProperty("subAssets", out var subEl))
            {
                if (subEl.ValueKind != JsonValueKind.Object)
                {
                    error = ".meta 的 subAssets 必须为对象";
                    return false;
                }
                foreach (var prop in subEl.EnumerateObject())
                {
                    if (string.IsNullOrWhiteSpace(prop.Name) ||
                        prop.Value.ValueKind != JsonValueKind.String ||
                        !TryNormalizeGuid(prop.Value.GetString(), out string subGuid))
                    {
                        error = $".meta 的 subAssets['{prop.Name}'] 包含非法 GUID";
                        return false;
                    }
                    subAssets[prop.Name] = subGuid;
                }
            }
            string importSettingsRaw = null;
            if (doc.RootElement.TryGetProperty("importSettings", out var setEl) && setEl.ValueKind == JsonValueKind.Object)
            {
                importSettingsRaw = setEl.GetRawText();
            }
            meta = new SidecarMetaData
            {
                FormatVersion = ver,
                Guid = guid,
                SubAssets = subAssets,
                ImportSettingsRawJson = importSettingsRaw,
            };
            return true;
        }
        catch (Exception ex) when (ex is JsonException || ex is IOException || ex is UnauthorizedAccessException)
        {
            error = ex.Message;
            return false;
        }
    }

    public static bool TryReadSidecarGuid(string metaFullPath, out string guid, out string error)
    {
        guid = null;
        if (!TryReadSidecarMeta(metaFullPath, out var meta, out error)) return false;
        guid = meta.Guid;
        return true;
    }

    public static string WriteSidecarMeta(
        string assetFullPath,
        string guid = null,
        IReadOnlyDictionary<string, string> subAssets = null,
        string importSettingsRawJson = null)
    {
        string normalized = string.IsNullOrEmpty(guid) ? NewGuid() : NormalizeGuid(guid);
        string metaFull = MetaPathFor(assetFullPath);
        if (File.Exists(metaFull) && (File.GetAttributes(metaFull) & FileAttributes.ReparsePoint) != 0)
            throw new IOException($"不支持链接 .meta 文件：{metaFull}");
        var buffer = new ArrayBufferWriter<byte>();
        using (var writer = new Utf8JsonWriter(buffer, new JsonWriterOptions { Indented = true }))
        {
            writer.WriteStartObject();
            writer.WriteNumber("formatVersion", MetaFormatVersion);
            writer.WriteString("guid", normalized);
            if (subAssets != null && subAssets.Count > 0)
            {
                writer.WriteStartObject("subAssets");
                foreach (var kv in subAssets.OrderBy(p => p.Key, StringComparer.Ordinal))
                {
                    writer.WriteString(kv.Key, NormalizeGuid(kv.Value));
                }
                writer.WriteEndObject();
            }
            if (!string.IsNullOrWhiteSpace(importSettingsRawJson))
            {
                using var settingsDoc = JsonDocument.Parse(importSettingsRawJson);
                if (settingsDoc.RootElement.ValueKind == JsonValueKind.Object)
                {
                    writer.WritePropertyName("importSettings");
                    settingsDoc.RootElement.WriteTo(writer);
                }
            }
            writer.WriteEndObject();
        }
        string temp = metaFull + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var fs = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                fs.Write(buffer.WrittenSpan);
            File.Move(temp, metaFull, overwrite: true);
        }
        catch
        {
            try { if (File.Exists(temp)) File.Delete(temp); } catch { }
            throw;
        }
        return normalized;
    }

    internal static void WriteBytesAtomic(string targetFullPath, byte[] bytes)
    {
        string temp = targetFullPath + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var fs = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                fs.Write(bytes);
            File.Move(temp, targetFullPath, overwrite: true);
        }
        catch
        {
            try { if (File.Exists(temp)) File.Delete(temp); } catch { }
            throw;
        }
    }
}
