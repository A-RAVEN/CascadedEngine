using System;
using System.Buffers.Binary;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;

internal static class AssetThumbnailTests
{
    private static void Require(bool cond, string msg)
    {
        if (!cond) throw new InvalidOperationException("AssetThumbnailTests: " + msg);
    }

    private static (int Width, int Height, byte[] Rgba) DecodeSimplePng(byte[] png)
    {
        Require(png != null && png.Length >= 33, "PNG too short");
        byte[] sig = { 0x89, (byte)'P', (byte)'N', (byte)'G', 0x0D, 0x0A, 0x1A, 0x0A };
        Require(png.AsSpan(0, 8).SequenceEqual(sig), "Invalid PNG signature");
        int pos = 8;
        int w = 0, h = 0;
        byte depth = 0, colorType = 0;
        using var idat = new MemoryStream();
        while (pos + 12 <= png.Length)
        {
            int len = (int)BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(pos, 4));
            string ctype = Encoding.ASCII.GetString(png, pos + 4, 4);
            var data = png.AsSpan(pos + 8, len);
            pos += 12 + len;
            if (ctype == "IHDR")
            {
                w = (int)BinaryPrimitives.ReadUInt32BigEndian(data.Slice(0, 4));
                h = (int)BinaryPrimitives.ReadUInt32BigEndian(data.Slice(4, 4));
                depth = data[8];
                colorType = data[9];
            }
            else if (ctype == "IDAT")
            {
                idat.Write(data);
            }
            else if (ctype == "IEND")
            {
                break;
            }
        }
        Require(depth == 8 && colorType == 6 && w > 0 && h > 0, $"Unexpected PNG header {w}x{h} d={depth} c={colorType}");
        idat.Position = 0;
        using var z = new ZLibStream(idat, CompressionMode.Decompress);
        using var raw = new MemoryStream();
        z.CopyTo(raw);
        byte[] buf = raw.ToArray();
        int stride = w * 4 + 1;
        Require(buf.Length == stride * h, $"Unexpected decompressed PNG size {buf.Length} vs {stride * h}");
        byte[] rgba = new byte[w * h * 4];
        for (int y = 0; y < h; ++y)
        {
            Require(buf[y * stride] == 0, "Expected filter=0 scanline");
            Buffer.BlockCopy(buf, y * stride + 1, rgba, y * w * 4, w * 4);
        }
        return (w, h, rgba);
    }

    internal static void Run()
    {
        AssetThumbnails.ClearCache();
        string tempRoot = Path.Combine(Path.GetTempPath(), "cascaded-thumb-test-" + Guid.NewGuid().ToString("N"));
        string srcRoot = Path.Combine(tempRoot, "CAResources");
        string assetRoot = Path.Combine(tempRoot, "CAAssets");
        Directory.CreateDirectory(Path.Combine(srcRoot, "Textures"));
        Directory.CreateDirectory(Path.Combine(srcRoot, "Game"));
        Directory.CreateDirectory(Path.Combine(srcRoot, "obj"));
        Directory.CreateDirectory(Path.Combine(srcRoot, ".cascaded"));
        Directory.CreateDirectory(Path.Combine(assetRoot, "Textures"));
        Directory.CreateDirectory(Path.Combine(assetRoot, "Scenes"));

        try
        {
            // 1. Direct pass-through for .png, .jpg, .bmp + filename containing '+' via TryExtractRawQueryParam
            byte[] pngBytes = AssetThumbnails.EncodeRgba8Png(new byte[] { 200, 30, 40, 255 }, 1, 1);
            byte[] jpgBytes = { 0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0xFF, 0xD9 };
            byte[] bmpBytes = { 0x42, 0x4D, 0x10, 0x00, 0x00, 0x00 };
            File.WriteAllBytes(Path.Combine(srcRoot, "Textures", "Icon+Plus.png"), pngBytes);
            File.WriteAllBytes(Path.Combine(srcRoot, "Textures", "Photo.jpg"), jpgBytes);
            File.WriteAllBytes(Path.Combine(srcRoot, "Textures", "Flat.bmp"), bmpBytes);

            Require(EditorService.TryExtractRawQueryParam("?path=Textures%2FIcon+Plus.png&v=3", "path", out string plusPath) &&
                    plusPath == "Textures/Icon+Plus.png",
                $"TryExtractRawQueryParam corrupted '+': got '{plusPath}'");

            var pngRes = AssetThumbnails.Serve(plusPath, srcRoot, assetRoot);
            Require(pngRes.StatusCode == 200 && pngRes.ContentType == "image/png" &&
                    pngRes.Body.AsSpan().SequenceEqual(pngBytes) && !string.IsNullOrEmpty(pngRes.ETag),
                "PNG pass-through mismatch");

            var jpgRes = AssetThumbnails.Serve("Textures/Photo.jpg", srcRoot, assetRoot);
            Require(jpgRes.StatusCode == 200 && jpgRes.ContentType == "image/jpeg" &&
                    jpgRes.Body.AsSpan().SequenceEqual(jpgBytes),
                "JPG pass-through mismatch");

            var bmpRes = AssetThumbnails.Serve("Textures/Flat.bmp", srcRoot, assetRoot);
            Require(bmpRes.StatusCode == 200 && bmpRes.ContentType == "image/bmp" &&
                    bmpRes.Body.AsSpan().SequenceEqual(bmpBytes),
                "BMP pass-through mismatch");

            // 2. ETag 304 hit + ETag invalidation on disk modification
            var notMod = AssetThumbnails.Serve(plusPath, srcRoot, assetRoot, pngRes.ETag);
            Require(notMod.StatusCode == 304 && notMod.Body.Length == 0 && notMod.ETag == pngRes.ETag,
                $"Expected 304 Not Modified, got {notMod.StatusCode}");
            var weakNotMod = AssetThumbnails.Serve(plusPath, srcRoot, assetRoot, "W/" + pngRes.ETag);
            Require(weakNotMod.StatusCode == 304, "Expected 304 for weak ETag match");

            byte[] pngBytes2 = AssetThumbnails.EncodeRgba8Png(new byte[] { 10, 220, 20, 255, 10, 220, 20, 255 }, 2, 1);
            File.WriteAllBytes(Path.Combine(srcRoot, "Textures", "Icon+Plus.png"), pngBytes2);
            File.SetLastWriteTimeUtc(Path.Combine(srcRoot, "Textures", "Icon+Plus.png"), DateTime.UtcNow.AddSeconds(2));
            var afterMod = AssetThumbnails.Serve(plusPath, srcRoot, assetRoot, pngRes.ETag);
            Require(afterMod.StatusCode == 200 && afterMod.ETag != pngRes.ETag &&
                    afterMod.Body.AsSpan().SequenceEqual(pngBytes2),
                "Modified PNG should produce new ETag and 200 response");

            // 3. 256x128 CATX .tex downscales proportionally to exact 128x64 PNG with accurate RGBA color
            const int bigW = 256, bigH = 128;
            byte[] bigPixels = new byte[bigW * bigH * 4];
            for (int y = 0; y < bigH; ++y)
            {
                for (int x = 0; x < bigW; ++x)
                {
                    int off = (y * bigW + x) * 4;
                    bool left = x < bigW / 2;
                    bigPixels[off + 0] = left ? (byte)240 : (byte)20;
                    bigPixels[off + 1] = left ? (byte)40 : (byte)200;
                    bigPixels[off + 2] = left ? (byte)20 : (byte)240;
                    bigPixels[off + 3] = 255;
                }
            }
            var bigTex = new Texture2D { Width = bigW, Height = bigH, Pixels = bigPixels };
            File.WriteAllBytes(Path.Combine(assetRoot, "Textures", "Wide256x128.tex"), bigTex.Serialize());

            var texRes = AssetThumbnails.Serve("Textures/Wide256x128.tex", srcRoot, assetRoot);
            Require(texRes.StatusCode == 200 && texRes.ContentType == "image/png" && !string.IsNullOrEmpty(texRes.ETag),
                $"CATX .tex serve failed: {texRes.StatusCode} {texRes.ErrorMessage}");
            var (tw, th, trgba) = DecodeSimplePng(texRes.Body);
            Require(tw == 128 && th == 64, $"Expected 128x64 downscaled PNG, got {tw}x{th}");
            // Check left half pixel (x=10, y=32) is reddish and right half pixel (x=110, y=32) is cyanish
            int leftOff = (32 * tw + 10) * 4;
            int rightOff = (32 * tw + 110) * 4;
            Require(trgba[leftOff] > 200 && trgba[leftOff + 1] < 80 && trgba[leftOff + 3] == 255, "Left half pixel color mismatch");
            Require(trgba[rightOff] < 60 && trgba[rightOff + 1] > 160 && trgba[rightOff + 2] > 200, "Right half pixel color mismatch");

            // Small 16x16 CATX .tex stays 16x16 (not upscaled)
            var smallTex = new Texture2D { Width = 16, Height = 16, Pixels = Enumerable.Repeat((byte)180, 16 * 16 * 4).ToArray() };
            File.WriteAllBytes(Path.Combine(assetRoot, "Textures", "Small16.tex"), smallTex.Serialize());
            var smallRes = AssetThumbnails.Serve("Textures/Small16.tex", srcRoot, assetRoot);
            Require(smallRes.StatusCode == 200, "Small .tex serve failed");
            var (sw, sh, _) = DecodeSimplePng(smallRes.Body);
            Require(sw == 16 && sh == 16, $"Small 16x16 .tex should not upscale, got {sw}x{sh}");

            // 4. Security & malformed input rejections
            File.WriteAllBytes(Path.Combine(tempRoot, "secret.png"), pngBytes);
            File.WriteAllText(Path.Combine(srcRoot, "Game", "Logic.cs"), "class Logic {}");
            File.WriteAllText(Path.Combine(assetRoot, "Scenes", "Main.scene"), "{}");
            File.WriteAllBytes(Path.Combine(srcRoot, "obj", "Hack.png"), pngBytes);
            File.WriteAllBytes(Path.Combine(srcRoot, ".cascaded", "Hack.png"), pngBytes);
            File.WriteAllBytes(Path.Combine(assetRoot, "Textures", "Broken.tex"), new byte[] { (byte)'C', (byte)'A', (byte)'T', (byte)'X', 1, 0, 0 });
            File.WriteAllBytes(Path.Combine(srcRoot, "Textures", "Empty.png"), Array.Empty<byte>());

            Require(AssetThumbnails.Serve("../secret.png", srcRoot, assetRoot).StatusCode == 400, "Parent traversal must return 400");
            Require(AssetThumbnails.Serve("Textures/../../secret.png", srcRoot, assetRoot).StatusCode == 400, "Nested traversal must return 400");
            Require(AssetThumbnails.Serve("/Textures/Icon+Plus.png", srcRoot, assetRoot).StatusCode == 400, "Leading slash must return 400");
            Require(AssetThumbnails.Serve("C:/Windows/win.png", srcRoot, assetRoot).StatusCode == 400, "Drive-qualified path must return 400");
            Require(AssetThumbnails.Serve("Game/Logic.cs", srcRoot, assetRoot).StatusCode == 415, ".cs must return 415");
            Require(AssetThumbnails.Serve("Scenes/Main.scene", srcRoot, assetRoot).StatusCode == 415, ".scene must return 415");
            Require(AssetThumbnails.Serve("obj/Hack.png", srcRoot, assetRoot).StatusCode == 400, "obj/ must be rejected");
            Require(AssetThumbnails.Serve(".cascaded/Hack.png", srcRoot, assetRoot).StatusCode == 400, ".cascaded/ must be rejected");
            Require(AssetThumbnails.Serve("Textures/Broken.tex", srcRoot, assetRoot).StatusCode == 422, "Corrupt .tex must return 422");
            Require(AssetThumbnails.Serve("Textures/Empty.png", srcRoot, assetRoot).StatusCode == 422, "Empty PNG must return 422");
            Require(AssetThumbnails.Serve("Textures/DoesNotExist.png", srcRoot, assetRoot).StatusCode == 404, "Missing PNG must return 404");

            // Oversized (> 16 MiB) rejected with 413 without loading into memory
            string hugePath = Path.Combine(srcRoot, "Textures", "Huge.png");
            using (var fs = new FileStream(hugePath, FileMode.Create, FileAccess.Write))
                fs.SetLength(AssetThumbnails.MaxSourceBytes + 1024);
            Require(AssetThumbnails.Serve("Textures/Huge.png", srcRoot, assetRoot).StatusCode == 413, "Oversized >16MiB image must return 413");

            // Junction / reparse point inside CAResources pointing outside -> rejected with 403
            string outsideDir = Path.Combine(tempRoot, "OutsideSecretDir");
            Directory.CreateDirectory(outsideDir);
            File.WriteAllBytes(Path.Combine(outsideDir, "Leak.png"), pngBytes);
            string junctionPath = Path.Combine(srcRoot, "Textures", "LinkOut");
            if (OperatingSystem.IsWindows())
            {
                using var proc = Process.Start(new ProcessStartInfo
                {
                    FileName = "cmd.exe",
                    Arguments = $"/c mklink /J \"{junctionPath}\" \"{outsideDir}\"",
                    CreateNoWindow = true,
                    UseShellExecute = false,
                });
                proc?.WaitForExit(5000);
                if (Directory.Exists(junctionPath))
                {
                    var jRes = AssetThumbnails.Serve("Textures/LinkOut/Leak.png", srcRoot, assetRoot);
                    Require(jRes.StatusCode == 403, $"Expected 403 for junction reparse point, got {jRes.StatusCode}");
                }

                // Regression m3: A workspace/root directory that is ITSELF a junction must still serve normal files inside it
                string rootJunction = Path.Combine(tempRoot, "RootMountLink");
                using var proc2 = Process.Start(new ProcessStartInfo
                {
                    FileName = "cmd.exe",
                    Arguments = $"/c mklink /J \"{rootJunction}\" \"{srcRoot}\"",
                    CreateNoWindow = true,
                    UseShellExecute = false,
                });
                proc2?.WaitForExit(5000);
                try
                {
                    if (Directory.Exists(rootJunction))
                    {
                        var mountedRes = AssetThumbnails.Serve("Textures/Photo.jpg", rootJunction, assetRoot);
                        Require(mountedRes.StatusCode == 200, $"Junctioned workspace root itself must be readable, got {mountedRes.StatusCode}");
                    }
                }
                finally
                {
                    if (Directory.Exists(rootJunction))
                    {
                        try { Directory.Delete(rootJunction, recursive: false); } catch { }
                    }
                }
            }

            // Regression M3: Split-root fallback serves .png located in CAAssets and .tex located in CAResources
            File.WriteAllBytes(Path.Combine(assetRoot, "Textures", "OnlyInAssets.png"), pngBytes);
            File.WriteAllBytes(Path.Combine(srcRoot, "Textures", "OnlyInSource.tex"), smallTex.Serialize());
            Require(AssetThumbnails.Serve("Textures/OnlyInAssets.png", srcRoot, assetRoot).StatusCode == 200,
                "Split-root fallback failed for .png in CAAssets");
            Require(AssetThumbnails.Serve("Textures/OnlyInSource.tex", srcRoot, assetRoot).StatusCode == 200,
                "Split-root fallback failed for .tex in CAResources");

            // 5. Bounded LRU cache stays <= 64 entries and ClearCache() empties it
            AssetThumbnails.ClearCache();
            for (int i = 0; i < 80; ++i)
            {
                string f = Path.Combine(srcRoot, "Textures", $"lru_{i}.png");
                File.WriteAllBytes(f, pngBytes);
                var r = AssetThumbnails.Serve($"Textures/lru_{i}.png", srcRoot, assetRoot);
                Require(r.StatusCode == 200, $"LRU test file {i} failed");
            }
            Require(AssetThumbnails.CachedEntryCount <= AssetThumbnails.MaxCacheEntries,
                $"LRU cache exceeded bound: {AssetThumbnails.CachedEntryCount}");
            AssetThumbnails.ClearCache();
            Require(AssetThumbnails.CachedEntryCount == 0, "ClearCache() did not clear cache");
        }
        finally
        {
            AssetThumbnails.ClearCache();
            string junctionPath = Path.Combine(srcRoot, "Textures", "LinkOut");
            if (Directory.Exists(junctionPath))
            {
                try { Directory.Delete(junctionPath, recursive: false); } catch { }
            }
            if (Directory.Exists(tempRoot))
                Directory.Delete(tempRoot, recursive: true);
        }
    }
}
