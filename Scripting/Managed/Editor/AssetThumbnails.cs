using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Editor;

internal readonly record struct ThumbnailResult(
    int StatusCode,
    string ContentType,
    byte[] Body,
    string ETag = null,
    string ErrorMessage = null);

/// <summary>
/// Sandboxed read-only image & CATX .tex thumbnail generator for the Asset Browser (ED-08).
/// Pure managed (zero native calls) so it is safe to execute on the EditorService HTTP listener thread.
/// </summary>
internal static class AssetThumbnails
{
    internal const int MaxThumbnailDimension = 128;
    internal const long MaxSourceBytes = 16L * 1024L * 1024L;
    internal const int MaxCacheEntries = 64;
    internal const int MaxCachedEntryBytes = 256 * 1024;

    private sealed record CacheKey(string FullPath, long LastWriteTicks, long Length);
    private sealed record CacheEntry(CacheKey Key, string ContentType, byte[] Bytes);

    private static readonly object CacheGate = new();
    private static readonly Dictionary<CacheKey, LinkedListNode<CacheEntry>> CacheMap = new();
    private static readonly LinkedList<CacheEntry> CacheLru = new();
    private static readonly char[] InvalidSegmentChars = Path.GetInvalidFileNameChars();
    private static readonly uint[] Crc32Table = BuildCrc32Table();

    internal static int CachedEntryCount
    {
        get { lock (CacheGate) return CacheMap.Count; }
    }

    internal static void ClearCache()
    {
        lock (CacheGate)
        {
            CacheMap.Clear();
            CacheLru.Clear();
        }
    }

    internal static ThumbnailResult Serve(
        string rawRelativePath,
        string sourceRoot,
        string assetRoot,
        string ifNoneMatch = null)
    {
        if (!TryNormalizeRelativePath(rawRelativePath, out string normalized, out string pathError))
            return ErrorResult(400, pathError);

        if (!TryClassifyExtension(normalized, out string contentType, out bool isTex))
            return ErrorResult(415, "Unsupported thumbnail extension.");

        GetCandidateRoots(isTex, sourceRoot, assetRoot, out string primaryRoot, out string secondaryRoot);
        if (string.IsNullOrEmpty(primaryRoot))
            return ErrorResult(404, "Asset root is not available.");

        int confinementStatus = ResolveConfinedFile(primaryRoot, normalized, out string fullPath);
        if (confinementStatus == 404 && !string.IsNullOrEmpty(secondaryRoot))
        {
            confinementStatus = ResolveConfinedFile(secondaryRoot, normalized, out fullPath);
        }
        if (confinementStatus != 200)
        {
            string msg = confinementStatus switch
            {
                400 => "Invalid path.",
                403 => "Path escape or symlink/reparse point is not allowed.",
                _ => "Thumbnail source not found.",
            };
            return ErrorResult(confinementStatus, msg);
        }

        FileInfo info;
        try
        {
            info = new FileInfo(fullPath);
            if (!info.Exists)
                return ErrorResult(404, "Thumbnail source not found.");
        }
        catch (Exception)
        {
            return ErrorResult(404, "Thumbnail source not accessible.");
        }

        if (info.Length > MaxSourceBytes)
            return ErrorResult(413, $"Thumbnail source exceeds {MaxSourceBytes} byte limit.");
        if (info.Length <= 0)
            return ErrorResult(422, "Thumbnail source is empty.");

        long mtimeTicks = info.LastWriteTimeUtc.Ticks;
        long fileLength = info.Length;
        string etag = ComputeETag(normalized, mtimeTicks, fileLength);
        if (ETagMatches(ifNoneMatch, etag))
            return new ThumbnailResult(304, contentType, Array.Empty<byte>(), etag);

        var cacheKey = new CacheKey(fullPath.ToLowerInvariant(), mtimeTicks, fileLength);
        if (TryGetCached(cacheKey, out var cached))
            return new ThumbnailResult(200, cached.ContentType, cached.Bytes, etag);

        byte[] rawBytes;
        try
        {
            rawBytes = File.ReadAllBytes(fullPath);
        }
        catch (UnauthorizedAccessException)
        {
            return ErrorResult(403, "Permission denied.");
        }
        catch (IOException)
        {
            return ErrorResult(404, "Failed to read thumbnail source.");
        }

        if (rawBytes.Length == 0)
            return ErrorResult(422, "Thumbnail source is empty.");
        if (rawBytes.Length > MaxSourceBytes)
            return ErrorResult(413, $"Thumbnail source exceeds {MaxSourceBytes} byte limit.");

        byte[] payload;
        if (isTex)
        {
            if (!TryEncodeTexThumbnailPng(rawBytes, normalized, out payload, out string decodeError))
                return ErrorResult(422, decodeError);
        }
        else
        {
            payload = rawBytes;
        }

        if (payload.Length <= MaxCachedEntryBytes)
            StoreCached(cacheKey, contentType, payload);

        return new ThumbnailResult(200, contentType, payload, etag);
    }

    internal static bool TryNormalizeRelativePath(string rawPath, out string normalized, out string error)
    {
        normalized = string.Empty;
        error = string.Empty;
        if (string.IsNullOrWhiteSpace(rawPath))
        {
            error = "Missing path parameter.";
            return false;
        }
        foreach (char c in rawPath)
        {
            if (char.IsControl(c) || c == '\0')
            {
                error = "Path contains control characters.";
                return false;
            }
        }
        string trimmed = rawPath.Trim();
        if (Path.IsPathRooted(trimmed) || trimmed.StartsWith('/') || trimmed.StartsWith('\\') || trimmed.Contains(':'))
        {
            error = "Absolute or drive-qualified path is not allowed.";
            return false;
        }
        string slash = trimmed.Replace('\\', '/');
        string[] parts = slash.Split('/');
        if (parts.Length == 0)
        {
            error = "Empty path.";
            return false;
        }
        for (int i = 0; i < parts.Length; ++i)
        {
            string seg = parts[i];
            if (seg.Length == 0 || seg == "." || seg == "..")
            {
                error = "Relative traversal or empty path segment is not allowed.";
                return false;
            }
            if (seg.IndexOfAny(InvalidSegmentChars) >= 0 || seg.EndsWith('.') || seg.EndsWith(' '))
            {
                error = "Invalid path segment.";
                return false;
            }
            if (string.Equals(seg, "obj", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(seg, "bin", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(seg, ".cascaded", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(seg, ".git", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(seg, "CAAssets.shader-manifests", StringComparison.OrdinalIgnoreCase))
            {
                error = "Restricted directory segment is not allowed.";
                return false;
            }
        }
        if (AssetMeta.IsRestrictedSegmentPath(slash))
        {
            error = "Restricted directory segment is not allowed.";
            return false;
        }
        normalized = slash;
        return true;
    }

    private static bool TryClassifyExtension(string normalized, out string contentType, out bool isTex)
    {
        contentType = string.Empty;
        isTex = false;
        string ext = Path.GetExtension(normalized);
        if (string.IsNullOrEmpty(ext)) return false;
        switch (ext.ToLowerInvariant())
        {
            case ".png":
                contentType = "image/png";
                return true;
            case ".jpg":
            case ".jpeg":
                contentType = "image/jpeg";
                return true;
            case ".bmp":
                contentType = "image/bmp";
                return true;
            case ".tex":
                contentType = "image/png";
                isTex = true;
                return true;
            default:
                return false;
        }
    }

    private static void GetCandidateRoots(
        bool isTex,
        string sourceRoot,
        string assetRoot,
        out string primaryRoot,
        out string secondaryRoot)
    {
        bool hasSource = !string.IsNullOrWhiteSpace(sourceRoot) && Directory.Exists(sourceRoot);
        bool hasAsset = !string.IsNullOrWhiteSpace(assetRoot) && Directory.Exists(assetRoot);
        string first = isTex ? (hasAsset ? assetRoot : null) : (hasSource ? sourceRoot : null);
        string second = isTex ? (hasSource ? sourceRoot : null) : (hasAsset ? assetRoot : null);
        if (string.IsNullOrEmpty(first))
        {
            primaryRoot = second ?? string.Empty;
            secondaryRoot = string.Empty;
            return;
        }
        primaryRoot = first;
        if (!string.IsNullOrEmpty(second))
        {
            string fullFirst = Path.TrimEndingDirectorySeparator(Path.GetFullPath(first));
            string fullSecond = Path.TrimEndingDirectorySeparator(Path.GetFullPath(second));
            secondaryRoot = string.Equals(fullFirst, fullSecond, StringComparison.OrdinalIgnoreCase)
                ? string.Empty
                : second;
        }
        else
        {
            secondaryRoot = string.Empty;
        }
    }

    private static int ResolveConfinedFile(string root, string normalized, out string fullPath)
    {
        fullPath = string.Empty;
        string fullRoot;
        try
        {
            fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(root));
            fullPath = Path.GetFullPath(Path.Combine(fullRoot, normalized.Replace('/', Path.DirectorySeparatorChar)));
        }
        catch (Exception)
        {
            return 400;
        }
        string rootPrefix = fullRoot + Path.DirectorySeparatorChar;
        if (!fullPath.StartsWith(rootPrefix, StringComparison.OrdinalIgnoreCase))
            return 403;
        return CheckReparsePointsAndExistence(fullRoot, fullPath);
    }

    private static int CheckReparsePointsAndExistence(string fullRoot, string fullPath)
    {
        try
        {
            // Inspect every directory strictly inside fullRoot BEFORE touching file contents.
            // Stop at fullRoot itself so workspaces hosted under a symlink/OneDrive mount remain readable.
            string dir = Path.GetDirectoryName(fullPath);
            while (!string.IsNullOrEmpty(dir))
            {
                if (string.Equals(Path.TrimEndingDirectorySeparator(dir), fullRoot, StringComparison.OrdinalIgnoreCase))
                    break;
                if (Directory.Exists(dir))
                {
                    if ((File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0)
                        return 403;
                }
                string parent = Path.GetDirectoryName(dir);
                if (string.Equals(parent, dir, StringComparison.OrdinalIgnoreCase))
                    break;
                dir = parent;
            }
            if (!File.Exists(fullPath))
                return 404;
            if ((File.GetAttributes(fullPath) & FileAttributes.ReparsePoint) != 0)
                return 403;
            return 200;
        }
        catch (UnauthorizedAccessException)
        {
            return 403;
        }
        catch (IOException)
        {
            return 404;
        }
    }

    private static bool TryEncodeTexThumbnailPng(byte[] rawBytes, string relPath, out byte[] pngBytes, out string error)
    {
        pngBytes = Array.Empty<byte>();
        error = string.Empty;
        Texture2D.Payload payload;
        try
        {
            payload = Texture2D.Parse(rawBytes, relPath);
        }
        catch (AssetFormatException ex)
        {
            error = "Corrupt CATX texture: " + ex.Message;
            return false;
        }
        catch (Exception ex)
        {
            error = "Failed to decode CATX texture: " + ex.Message;
            return false;
        }

        if (payload.Width <= 0 || payload.Height <= 0)
        {
            error = "CATX texture has zero dimension.";
            return false;
        }

        int srcW = payload.Width;
        int srcH = payload.Height;
        int dstW, dstH;
        if (Math.Max(srcW, srcH) <= MaxThumbnailDimension)
        {
            dstW = srcW;
            dstH = srcH;
        }
        else if (srcW >= srcH)
        {
            dstW = MaxThumbnailDimension;
            dstH = Math.Max(1, (int)Math.Round(srcH * (double)MaxThumbnailDimension / srcW));
        }
        else
        {
            dstH = MaxThumbnailDimension;
            dstW = Math.Max(1, (int)Math.Round(srcW * (double)MaxThumbnailDimension / srcH));
        }

        byte[] rgba = (dstW == srcW && dstH == srcH)
            ? payload.Pixels
            : DownscaleRgba8Box(payload.Pixels, srcW, srcH, dstW, dstH);

        pngBytes = EncodeRgba8Png(rgba, dstW, dstH);
        return true;
    }

    private static byte[] DownscaleRgba8Box(byte[] src, int srcW, int srcH, int dstW, int dstH)
    {
        byte[] dst = new byte[dstW * dstH * 4];
        for (int dy = 0; dy < dstH; ++dy)
        {
            int sy0 = (int)((long)dy * srcH / dstH);
            int sy1 = Math.Max(sy0 + 1, (int)((long)(dy + 1) * srcH / dstH));
            if (sy1 > srcH) sy1 = srcH;
            for (int dx = 0; dx < dstW; ++dx)
            {
                int sx0 = (int)((long)dx * srcW / dstW);
                int sx1 = Math.Max(sx0 + 1, (int)((long)(dx + 1) * srcW / dstW));
                if (sx1 > srcW) sx1 = srcW;

                long r = 0, g = 0, b = 0, a = 0;
                int count = 0;
                for (int sy = sy0; sy < sy1; ++sy)
                {
                    int rowOff = sy * srcW * 4;
                    for (int sx = sx0; sx < sx1; ++sx)
                    {
                        int off = rowOff + sx * 4;
                        r += src[off];
                        g += src[off + 1];
                        b += src[off + 2];
                        a += src[off + 3];
                        ++count;
                    }
                }
                int dstOff = (dy * dstW + dx) * 4;
                dst[dstOff] = (byte)(r / count);
                dst[dstOff + 1] = (byte)(g / count);
                dst[dstOff + 2] = (byte)(b / count);
                dst[dstOff + 3] = (byte)(a / count);
            }
        }
        return dst;
    }

    internal static byte[] EncodeRgba8Png(byte[] rgba, int width, int height)
    {
        int rowBytes = width * 4;
        byte[] compressed;
        using (var zOut = new MemoryStream())
        {
            using (var zlib = new ZLibStream(zOut, CompressionLevel.Fastest, leaveOpen: true))
            {
                byte[] filterZero = { 0 };
                for (int y = 0; y < height; ++y)
                {
                    zlib.Write(filterZero, 0, 1);
                    zlib.Write(rgba, y * rowBytes, rowBytes);
                }
            }
            compressed = zOut.ToArray();
        }

        using var ms = new MemoryStream(8 + 25 + 12 + compressed.Length + 12);
        ms.Write(new byte[] { 0x89, (byte)'P', (byte)'N', (byte)'G', 0x0D, 0x0A, 0x1A, 0x0A });

        byte[] ihdr = new byte[13];
        BinaryPrimitives.WriteUInt32BigEndian(ihdr.AsSpan(0), (uint)width);
        BinaryPrimitives.WriteUInt32BigEndian(ihdr.AsSpan(4), (uint)height);
        ihdr[8] = 8; // bit depth
        ihdr[9] = 6; // RGBA
        ihdr[10] = 0; // deflate
        ihdr[11] = 0; // adaptive filter
        ihdr[12] = 0; // no interlace
        WritePngChunk(ms, "IHDR"u8, ihdr);
        WritePngChunk(ms, "IDAT"u8, compressed);
        WritePngChunk(ms, "IEND"u8, ReadOnlySpan<byte>.Empty);
        return ms.ToArray();
    }

    private static void WritePngChunk(Stream output, ReadOnlySpan<byte> chunkType, ReadOnlySpan<byte> data)
    {
        Span<byte> lenBuf = stackalloc byte[4];
        BinaryPrimitives.WriteUInt32BigEndian(lenBuf, (uint)data.Length);
        output.Write(lenBuf);
        output.Write(chunkType);
        if (!data.IsEmpty) output.Write(data);

        uint crc = 0xFFFFFFFFu;
        crc = UpdateCrc32(crc, chunkType);
        crc = UpdateCrc32(crc, data);
        crc ^= 0xFFFFFFFFu;
        Span<byte> crcBuf = stackalloc byte[4];
        BinaryPrimitives.WriteUInt32BigEndian(crcBuf, crc);
        output.Write(crcBuf);
    }

    private static uint[] BuildCrc32Table()
    {
        var table = new uint[256];
        for (uint n = 0; n < 256; ++n)
        {
            uint c = n;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) != 0 ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
        return table;
    }

    private static uint UpdateCrc32(uint crc, ReadOnlySpan<byte> bytes)
    {
        for (int i = 0; i < bytes.Length; ++i)
            crc = Crc32Table[(crc ^ bytes[i]) & 0xFFu] ^ (crc >> 8);
        return crc;
    }

    private static string ComputeETag(string normalized, long ticks, long length)
    {
        byte[] hash = SHA256.HashData(Encoding.UTF8.GetBytes(normalized.ToLowerInvariant()));
        string shortHash = Convert.ToHexString(hash.AsSpan(0, 8)).ToLowerInvariant();
        return $"\"{shortHash}-{ticks:x}-{length:x}\"";
    }

    private static bool ETagMatches(string ifNoneMatch, string etag)
    {
        if (string.IsNullOrWhiteSpace(ifNoneMatch) || string.IsNullOrEmpty(etag))
            return false;
        foreach (string rawToken in ifNoneMatch.Split(','))
        {
            string token = rawToken.Trim();
            if (token == "*") return true;
            if (token.StartsWith("W/", StringComparison.Ordinal))
                token = token[2..].Trim();
            if (string.Equals(token, etag, StringComparison.Ordinal))
                return true;
        }
        return false;
    }

    private static bool TryGetCached(CacheKey key, out CacheEntry entry)
    {
        lock (CacheGate)
        {
            if (CacheMap.TryGetValue(key, out var node))
            {
                if (node != CacheLru.First)
                {
                    CacheLru.Remove(node);
                    CacheLru.AddFirst(node);
                }
                entry = node.Value;
                return true;
            }
        }
        entry = null;
        return false;
    }

    private static void StoreCached(CacheKey key, string contentType, byte[] bytes)
    {
        lock (CacheGate)
        {
            if (CacheMap.TryGetValue(key, out var existing))
            {
                CacheLru.Remove(existing);
                CacheMap.Remove(key);
            }
            var node = new LinkedListNode<CacheEntry>(new CacheEntry(key, contentType, bytes));
            CacheLru.AddFirst(node);
            CacheMap[key] = node;
            while (CacheMap.Count > MaxCacheEntries && CacheLru.Last != null)
            {
                var tail = CacheLru.Last;
                CacheLru.RemoveLast();
                CacheMap.Remove(tail.Value.Key);
            }
        }
    }

    private static ThumbnailResult ErrorResult(int statusCode, string message) =>
        new(statusCode, "text/plain; charset=utf-8", Encoding.UTF8.GetBytes(message ?? string.Empty), null, message);
}
