using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;

internal static class AssetAutoReimportTests
{
    // Valid 1x1 RGBA PNGs (red and green) generated with standard PNG CRC32/zlib.
    private static byte[] MakeSolid1x1Png(byte r, byte g, byte b, byte a = 255)
    {
        using var ms = new MemoryStream();
        ms.Write(new byte[] { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A });

        static uint Crc32(ReadOnlySpan<byte> data)
        {
            uint crc = 0xFFFFFFFFu;
            foreach (byte bt in data)
            {
                crc ^= bt;
                for (int k = 0; k < 8; ++k)
                    crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
            }
            return ~crc;
        }

        static void WriteChunk(Stream s, string type, byte[] payload)
        {
            byte[] typeBytes = Encoding.ASCII.GetBytes(type);
            byte[] lenBe = BitConverter.GetBytes(payload.Length);
            if (BitConverter.IsLittleEndian) Array.Reverse(lenBe);
            s.Write(lenBe);
            s.Write(typeBytes);
            s.Write(payload);
            byte[] crcBuf = new byte[4 + payload.Length];
            Buffer.BlockCopy(typeBytes, 0, crcBuf, 0, 4);
            Buffer.BlockCopy(payload, 0, crcBuf, 4, payload.Length);
            byte[] crcBe = BitConverter.GetBytes(Crc32(crcBuf));
            if (BitConverter.IsLittleEndian) Array.Reverse(crcBe);
            s.Write(crcBe);
        }

        byte[] ihdr = new byte[13];
        ihdr[3] = 1; // width = 1
        ihdr[7] = 1; // height = 1
        ihdr[8] = 8; // bit depth = 8
        ihdr[9] = 6; // RGBA
        WriteChunk(ms, "IHDR", ihdr);

        // Raw scanline: filter=0, r, g, b, a
        byte[] raw = new byte[] { 0, r, g, b, a };
        using var zms = new MemoryStream();
        using (var zlib = new System.IO.Compression.ZLibStream(zms, System.IO.Compression.CompressionLevel.Optimal, leaveOpen: true))
            zlib.Write(raw);
        WriteChunk(ms, "IDAT", zms.ToArray());
        WriteChunk(ms, "IEND", Array.Empty<byte>());
        return ms.ToArray();
    }

    private sealed class CustomReimporter(string id, string[] exts, string prodExt) : ISourceAssetReimporter
    {
        public string ImporterId => id;
        public IReadOnlyList<string> SourceExtensions => exts;
        public string ProductExtension => prodExt;
        public string GetProductRelativePath(string relativeSourcePath) =>
            Path.ChangeExtension(relativeSourcePath.Replace('\\', '/'), prodExt);
        public void Import(AssetReimportContext context, CancellationToken ct)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(context.ProductFullPath)!);
            AssetMeta.WriteBytesAtomic(context.ProductFullPath, File.ReadAllBytes(context.SourceFullPath));
        }
    }

    internal static void Run()
    {
        void Require(bool ok, string msg)
        {
            if (!ok) throw new InvalidOperationException("AssetAutoReimportTests: " + msg);
        }

        // 1. Built-in PNG/OBJ reimporters + registration validation + Stage/ActivateStage/ClearForOwner
        Require(AssetTypeCapabilities.FindReimporterForExtension(".png")?.ImporterId == "builtin.png-to-tex", "builtin png reimporter missing");
        Require(AssetTypeCapabilities.FindReimporterForExtension(".obj")?.ImporterId == "builtin.obj-to-mesh", "builtin obj reimporter missing");

        bool threwReserved = false;
        try { AssetTypeCapabilities.RegisterReimporter(new CustomReimporter("bad.cs", new[] { ".cs" }, ".bin")); }
        catch (ArgumentException) { threwReserved = true; }
        Require(threwReserved, "registering .cs reimporter must throw");

        bool threwConflict = false;
        try { AssetTypeCapabilities.RegisterReimporter(new CustomReimporter("bad.png", new[] { ".png" }, ".tex2")); }
        catch (ArgumentException) { threwConflict = true; }
        Require(threwConflict, "conflicting .png reimporter must throw");

        using (AssetTypeCapabilities.Stage(201))
        {
            AssetTypeCapabilities.RegisterReimporterForOwner(new CustomReimporter("custom.raw", new[] { ".rawx" }, ".binx"), 201);
            AssetTypeCapabilities.ActivateStage(201, 0);
        }
        Require(AssetTypeCapabilities.FindReimporterForExtension(".rawx")?.ImporterId == "custom.raw", "staged custom reimporter active");
        using (AssetTypeCapabilities.Stage(202))
        {
            AssetTypeCapabilities.RegisterReimporterForOwner(new CustomReimporter("custom.raw", new[] { ".rawx" }, ".binx"), 202);
            AssetTypeCapabilities.ActivateStage(202, 201);
        }
        Require(AssetTypeCapabilities.FindReimporterForExtension(".rawx")?.ImporterId == "custom.raw", "reloaded custom reimporter active");
        AssetTypeCapabilities.ClearForOwner(202);
        Require(AssetTypeCapabilities.FindReimporterForExtension(".rawx") == null, "cleared custom reimporter removed");

        // 2. AssetHotReloadHub exception isolation
        int secondHits = 0;
        using (AssetHotReloadHub.Subscribe(_ => throw new InvalidOperationException("boom")))
        using (AssetHotReloadHub.Subscribe(_ => secondHits++))
        {
            AssetHotReloadHub.PublishOnMainThread(new[] { "UI/Test.rml" }, Array.Empty<string>());
        }
        Require(secondHits == 1, "throwing subscriber must not block sibling subscriber");

        // 3. End-to-end EditorAssetReimporter: PNG + OBJ import, hash skip, corrupt preservation & recovery, rename, I2 protection, Play deferral
        string root = Path.Combine(Path.GetTempPath(), "cascaded-reimport-test-" + Guid.NewGuid().ToString("N"));
        string srcRoot = Path.Combine(root, "CAResources");
        string assetRoot = Path.Combine(root, "CAAssets");
        Directory.CreateDirectory(srcRoot);
        Directory.CreateDirectory(assetRoot);
        try
        {
            int browserRefreshes = 0;
            var receivedChanged = new List<string>();
            var receivedDeleted = new List<string>();
            using var sub = AssetHotReloadHub.Subscribe(ev =>
            {
                receivedChanged.AddRange(ev.ChangedAssetPaths);
                receivedDeleted.AddRange(ev.DeletedAssetPaths);
            });

            using var reimporter = new EditorAssetReimporter(srcRoot, assetRoot, debounceMsOverride: 40);
            Require(reimporter.Active, "reimporter should be active");

            void PumpUntil(Func<bool> predicate, int timeoutMs = 6000, bool playBusy = false)
            {
                long deadline = Environment.TickCount64 + timeoutMs;
                while (Environment.TickCount64 < deadline)
                {
                    reimporter.FlushMainThread(
                        playBusy: playBusy,
                        onBrowserDirty: () => browserRefreshes++);
                    if (predicate()) return;
                    Thread.Sleep(20);
                }
            }

            // 3a. Add valid PNG & OBJ -> auto-produces CATX & CAMH
            byte[] redPng = MakeSolid1x1Png(220, 40, 30);
            string pngPath = Path.Combine(srcRoot, "Textures", "Tile.png");
            Directory.CreateDirectory(Path.GetDirectoryName(pngPath)!);
            File.WriteAllBytes(pngPath, redPng);

            string objPath = Path.Combine(srcRoot, "Models", "Tri.obj");
            Directory.CreateDirectory(Path.GetDirectoryName(objPath)!);
            File.WriteAllText(objPath, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", Encoding.UTF8);

            string texOut = Path.Combine(assetRoot, "Textures", "Tile.tex");
            string meshOut = Path.Combine(assetRoot, "Models", "Tri.mesh");
            PumpUntil(() => reimporter.ReimportCount >= 2 && receivedChanged.Contains("Textures/Tile.tex") && receivedChanged.Contains("Models/Tri.mesh"));
            Require(File.Exists(texOut) && File.Exists(meshOut), "auto-reimporter must produce Tile.tex and Tri.mesh");
            Require(reimporter.ReimportCount == 2 && reimporter.ErrorCount == 0, $"expected 2 imports / 0 errors, got {reimporter.ReimportCount}/{reimporter.ErrorCount}");
            Require(browserRefreshes >= 1, "asset browser dirty callback should fire");
            byte[] redTexBytes = File.ReadAllBytes(texOut);
            var parsedRed = Texture2D.Parse(redTexBytes, "Textures/Tile.tex");
            Require(parsedRed.Width == 1 && parsedRed.Height == 1 && parsedRed.Pixels[0] == 220, "Tile.tex decoded pixel mismatch");

            // 3b. Overwrite Tile.png with IDENTICAL bytes -> hash hit skip, zero redundant reimport
            long genBeforeSkip = AssetHotReloadHub.Generation;
            File.WriteAllBytes(pngPath, redPng);
            PumpUntil(() => reimporter.SkippedCount >= 1);
            Require(reimporter.ReimportCount == 2 && reimporter.SkippedCount >= 1, $"identical overwrite should skip (imports={reimporter.ReimportCount}, skipped={reimporter.SkippedCount})");
            Require(AssetHotReloadHub.Generation == genBeforeSkip, "identical overwrite must not bump hot-reload generation");

            // 3c. Overwrite Tile.png with CORRUPT bytes -> ErrorCount++, old Tile.tex preserved byte-for-byte!
            File.WriteAllBytes(pngPath, new byte[] { 0x89, 0x50, 0x4E, 0x47, 0x00, 0x01 });
            PumpUntil(() => reimporter.ErrorCount >= 1);
            Require(reimporter.ErrorCount >= 1 && reimporter.LastError.Contains("Tile.png"), $"corrupt PNG error not recorded: {reimporter.LastError}");
            Require(File.ReadAllBytes(texOut).SequenceEqual(redTexBytes), "corrupt PNG must preserve existing Tile.tex bytes intact");

            // 3d. Restore valid GREEN PNG -> recovers cleanly & updates Tile.tex
            receivedChanged.Clear();
            byte[] greenPng = MakeSolid1x1Png(20, 230, 50);
            File.WriteAllBytes(pngPath, greenPng);
            PumpUntil(() => reimporter.ReimportCount >= 3 && receivedChanged.Contains("Textures/Tile.tex"));
            var parsedGreen = Texture2D.Parse(File.ReadAllBytes(texOut), "Textures/Tile.tex");
            Require(parsedGreen.Pixels[1] == 230 && reimporter.LastError == "-", "green PNG recovery failed");

            // 3e. Rename Tri.obj -> TriV2.obj -> safe I2 deletion of Tri.mesh + creation of TriV2.mesh
            receivedChanged.Clear();
            receivedDeleted.Clear();
            string objV2Path = Path.Combine(srcRoot, "Models", "TriV2.obj");
            string meshV2Out = Path.Combine(assetRoot, "Models", "TriV2.mesh");
            File.Move(objPath, objV2Path);
            PumpUntil(() => File.Exists(meshV2Out) && !File.Exists(meshOut) && receivedDeleted.Contains("Models/Tri.mesh"));
            Require(File.Exists(meshV2Out) && !File.Exists(meshOut), "rename should delete stale Tri.mesh and produce TriV2.mesh");

            // 3f. I2 hand-edit protection: mutate Tile.tex bytes manually, then delete Tile.png -> Tile.tex MUST be preserved!
            byte[] handEdited = File.ReadAllBytes(texOut);
            handEdited[^1] ^= 0x01;
            File.WriteAllBytes(texOut, handEdited);
            Thread.Sleep(60);
            File.Delete(pngPath);
            PumpUntil(() => !reimporter.HasPendingWork, timeoutMs: 1500);
            Thread.Sleep(120);
            reimporter.FlushMainThread(playBusy: false);
            Require(File.Exists(texOut) && File.ReadAllBytes(texOut).SequenceEqual(handEdited), "I2 protection failed: hand-edited Tile.tex was deleted");

            // 3g. Play-mode deferral: while playBusy=true, external CAAssets edit + CAResources add must NOT bump Generation until play stops!
            receivedChanged.Clear();
            long genBeforePlay = AssetHotReloadHub.Generation;
            string rmlPath = Path.Combine(assetRoot, "UI", "Hud.rml");
            Directory.CreateDirectory(Path.GetDirectoryName(rmlPath)!);
            File.WriteAllText(rmlPath, "<rml><body>v1</body></rml>", Encoding.UTF8);
            string playPng = Path.Combine(srcRoot, "Textures", "PlayTile.png");
            File.WriteAllBytes(playPng, redPng);
            PumpUntil(() => reimporter.ReimportCount >= 5, timeoutMs: 4000, playBusy: true);
            Require(AssetHotReloadHub.Generation == genBeforePlay, "AssetHotReloadHub.Generation must stay frozen while Play is busy");
            Require(receivedChanged.Count == 0, "no reload events may fire during Play");

            // Now exit Play -> queued events flush immediately on next safe frame boundary!
            PumpUntil(() => receivedChanged.Contains("UI/Hud.rml") && receivedChanged.Contains("Textures/PlayTile.tex"), timeoutMs: 3000, playBusy: false);
            Require(AssetHotReloadHub.Generation > genBeforePlay, "queued hot-reload must publish after Play stops");
        }
        finally
        {
            if (Directory.Exists(root)) Directory.Delete(root, recursive: true);
        }
        Console.WriteLine("PASS: AssetAutoReimportTests (contracts, Stage/ClearForOwner, hub isolation, PNG/OBJ auto-reimport, hash skip, corrupt preservation, rename I2 cleanup, hand-edit protection & Play deferral)");
    }
}
