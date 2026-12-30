using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Threading;
using Scripting.Generated.Bindings.ResourceManagement;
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

        // 2. AssetHotReloadHub exception isolation & ClearForOwner selective eviction
        int secondHits = 0;
        long gen0 = AssetHotReloadHub.Generation;
        using (AssetHotReloadHub.Subscribe(_ => throw new InvalidOperationException("boom")))
        using (AssetHotReloadHub.Subscribe(_ => secondHits++))
        {
            AssetHotReloadHub.PublishOnMainThread(new[] { "UI/Test.rml" }, Array.Empty<string>());
        }
        Require(secondHits == 1 && AssetHotReloadHub.Generation == gen0 + 1, "throwing subscriber must not block sibling subscriber");

        int owner201Calls = 0;
        int owner202Calls = 0;
        try
        {
            using var sub201 = AssetHotReloadHub.SubscribeForOwner(_ => owner201Calls++, 201);
            using var sub202 = AssetHotReloadHub.SubscribeForOwner(_ => owner202Calls++, 202);

            AssetHotReloadHub.PublishOnMainThread(new[] { "UI/OwnerCheck.rml" }, Array.Empty<string>());
            Require(owner201Calls == 1 && owner202Calls == 1, "both owners should receive events before ClearForOwner");

            AssetHotReloadHub.ClearForOwner(201);
            AssetHotReloadHub.PublishOnMainThread(new[] { "UI/OwnerCheck.rml" }, Array.Empty<string>());
            Require(owner201Calls == 1 && owner202Calls == 2, "ClearForOwner(201) must evict only owner 201 subscriptions");
        }
        finally
        {
            AssetHotReloadHub.ClearForOwner(201);
            AssetHotReloadHub.ClearForOwner(202);
        }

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

            // 3h. Directory rename (with Chinese Unicode paths & mixed auto-imported + hand-edited products) + I2 delete
            receivedChanged.Clear();
            receivedDeleted.Clear();
            string srcFolderOld = Path.Combine(srcRoot, "角色素材", "旧目录");
            string srcFolderNew = Path.Combine(srcRoot, "角色素材", "新目录");
            Directory.CreateDirectory(srcFolderOld);
            File.WriteAllBytes(Path.Combine(srcFolderOld, "贴图A.png"), redPng);
            File.WriteAllBytes(Path.Combine(srcFolderOld, "贴图B.png"), greenPng);
            string texAOld = Path.Combine(assetRoot, "角色素材", "旧目录", "贴图A.tex");
            string texBOld = Path.Combine(assetRoot, "角色素材", "旧目录", "贴图B.tex");
            PumpUntil(() => File.Exists(texAOld) && File.Exists(texBOld), timeoutMs: 5000);
            Require(File.Exists(texAOld) && File.Exists(texBOld), "Chinese nested PNG auto-reimport failed");

            // Hand-edit 贴图B.tex so I2 preserves it across directory move!
            byte[] handB = File.ReadAllBytes(texBOld);
            handB[^1] ^= 0x55;
            File.WriteAllBytes(texBOld, handB);
            Thread.Sleep(60);

            Directory.Move(srcFolderOld, srcFolderNew);
            string texANew = Path.Combine(assetRoot, "角色素材", "新目录", "贴图A.tex");
            string texBNew = Path.Combine(assetRoot, "角色素材", "新目录", "贴图B.tex");
            PumpUntil(() => File.Exists(texANew) && File.Exists(texBNew) && !File.Exists(texAOld), timeoutMs: 6000);
            Require(File.Exists(texANew) && File.Exists(texBNew), "directory rename must produce new mirror products");
            Require(!File.Exists(texAOld), "directory rename must clean auto-imported stale product under old prefix");
            Require(File.Exists(texBOld) && File.ReadAllBytes(texBOld).SequenceEqual(handB), "directory rename must preserve hand-edited product under old prefix (I2)");

            // 3i. FlushMainThread must isolate exceptions thrown by reloadGameAsset callback (never crash Host.Tick)
            long errBeforeCallbackThrow = reimporter.ErrorCount;
            string dummyMat = Path.Combine(assetRoot, "Materials", "CrashGuard.mat");
            Directory.CreateDirectory(Path.GetDirectoryName(dummyMat)!);
            File.WriteAllText(dummyMat, "{\"type\":\"demo.mat\",\"version\":1,\"data\":{\"v\":1}}", Encoding.UTF8);
            long throwDeadline = Environment.TickCount64 + 4000;
            while (Environment.TickCount64 < throwDeadline && reimporter.ErrorCount == errBeforeCallbackThrow)
            {
                reimporter.FlushMainThread(
                    playBusy: false,
                    reloadGameAsset: _ => throw new IOException("simulated ValueOnClose crash"));
                Thread.Sleep(25);
            }
            Require(reimporter.ErrorCount > errBeforeCallbackThrow && reimporter.LastError.Contains("simulated ValueOnClose crash"),
                $"FlushMainThread must isolate reloadGameAsset exceptions (errors={reimporter.ErrorCount}, last={reimporter.LastError})");
        }
        finally
        {
            if (Directory.Exists(root)) Directory.Delete(root, recursive: true);
        }

        // 4. Single-root mode (sourceRoot == assetRoot) must still forward non-reimporter hot-reload events (M2)
        VerifySingleRootExternalReload(Require);

        // 5. Path traversal guard on ISourceAssetReimporter.GetProductRelativePath (M3)
        VerifyReimporterPathTraversalGuard(Require);

        // 6. AssetDatabase.TryReloadSlotInPlace & AssetInspector.TryReloadExternal (active dirty, inactive dirty, clean ownsWrites pretty JSON, corrupt preservation, no-host safety)
        VerifyInspectorAndSlotExternalReload(Require);

        Console.WriteLine("PASS: AssetAutoReimportTests (contracts, Stage/ClearForOwner, hub isolation, PNG/OBJ auto-reimport, hash skip, corrupt preservation, file/dir rename I2 cleanup, hand-edit protection, Play deferral, single-root, traversal guard & AssetInspector/Slot reload)");
    }

    private sealed class EscapingReimporter : ISourceAssetReimporter
    {
        public string ImporterId => "test.escaping";
        public IReadOnlyList<string> SourceExtensions { get; } = new[] { ".escsrc" };
        public string ProductExtension => ".bin";
        public string GetProductRelativePath(string sourceRelativePath) => "../escaped_outside.bin";
        public void Import(AssetReimportContext context, CancellationToken ct) =>
            File.WriteAllText(context.ProductFullPath, "PWNED", Encoding.UTF8);
    }

    private static void VerifySingleRootExternalReload(Action<bool, string> Require)
    {
        string single = Path.Combine(Path.GetTempPath(), "cascaded-single-root-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(single);
        try
        {
            var seen = new List<string>();
            using var sub = AssetHotReloadHub.Subscribe(ev => seen.AddRange(ev.ChangedAssetPaths));
            using var watcher = new EditorAssetReimporter(single, single, debounceMsOverride: 40);
            string rml = Path.Combine(single, "UI", "SingleRoot.rml");
            Directory.CreateDirectory(Path.GetDirectoryName(rml)!);
            File.WriteAllText(rml, "<rml><body>single</body></rml>", Encoding.UTF8);
            long deadline = Environment.TickCount64 + 4000;
            while (Environment.TickCount64 < deadline && !seen.Contains("UI/SingleRoot.rml"))
            {
                watcher.FlushMainThread(playBusy: false);
                Thread.Sleep(25);
            }
            Require(seen.Contains("UI/SingleRoot.rml"), "single-root mode must still forward external .rml edits to AssetHotReloadHub");
        }
        finally
        {
            if (Directory.Exists(single)) Directory.Delete(single, recursive: true);
        }
    }

    private static void VerifyReimporterPathTraversalGuard(Action<bool, string> Require)
    {
        string root = Path.Combine(Path.GetTempPath(), "cascaded-reimp-trav-" + Guid.NewGuid().ToString("N"));
        string srcRoot = Path.Combine(root, "CAResources");
        string assetRoot = Path.Combine(root, "CAAssets");
        Directory.CreateDirectory(srcRoot);
        Directory.CreateDirectory(assetRoot);
        string escapedTarget = Path.Combine(root, "escaped_outside.bin");
        AssetTypeCapabilities.RegisterReimporter(new EscapingReimporter());
        try
        {
            using var watcher = new EditorAssetReimporter(srcRoot, assetRoot, debounceMsOverride: 40);
            File.WriteAllText(Path.Combine(srcRoot, "Bad.escsrc"), "x", Encoding.UTF8);
            long deadline = Environment.TickCount64 + 4000;
            while (Environment.TickCount64 < deadline && watcher.ErrorCount == 0)
            {
                watcher.FlushMainThread(playBusy: false);
                Thread.Sleep(25);
            }
            Require(watcher.ErrorCount >= 1, "escaping reimporter product path must record an error");
            Require(!File.Exists(escapedTarget), "escaping reimporter must NEVER write outside CAAssets");
        }
        finally
        {
            AssetTypeCapabilities.UnregisterReimporter("test.escaping");
            if (Directory.Exists(root)) Directory.Delete(root, recursive: true);
        }
    }

    private sealed class DummyMatAsset : ResourceBase
    {
        public int Power { get; set; } = 1;
        public override byte[] Serialize() =>
            Encoding.UTF8.GetBytes($"{{\"type\":\"test.mat\",\"version\":1,\"data\":{{\"power\":{Power}}}}}");
    }

    private sealed class DummyMatCodec : GeneratedAssetCodec
    {
        public DummyMatCodec() : base("test.mat", 1, ".mat", null, null) { }
        internal override Type ValueType => typeof(DummyMatAsset);
        internal override System.Reflection.Assembly ResourceAssembly => typeof(DummyMatAsset).Assembly;
        internal override ResourceBase CreateValue() => new DummyMatAsset();
        internal override ResourceBase Read(ref Utf8JsonReader reader)
        {
            int power = 0;
            if (reader.TokenType != JsonTokenType.StartObject)
                throw new AssetFormatException("test.mat", "expected data object");
            while (reader.Read() && reader.TokenType != JsonTokenType.EndObject)
            {
                if (reader.TokenType == JsonTokenType.PropertyName)
                {
                    string name = reader.GetString()!;
                    reader.Read();
                    if (name == "power") power = reader.GetInt32();
                    else reader.Skip();
                }
            }
            return new DummyMatAsset { Power = power };
        }
        public override byte[] WithField(ReadOnlySpan<byte> bytes, string key, JsonElement input)
        {
            if (key != "power") throw new ArgumentException(key);
            return new DummyMatAsset { Power = input.GetInt32() }.Serialize();
        }
    }

    private sealed class TestInspectorDoc : IAssetInspectorDocument
    {
        public string Root { get; }
        public string Key { get; }
        public string TypeId => "test.mat";
        public bool Dirty { get; set; }
        public long Revision { get; set; }
        public int UndoCount => 0;
        public int RedoCount => 0;
        public string ContinuousField { get; set; }
        public GeneratedAssetCodec Codec => GeneratedAssetCodec.Find(TypeId)!;
        public JsonElement Data { get; }
        public bool ReleasedForExternalReload { get; private set; }
        public bool ClosedViaNormalClose { get; private set; }
        public int PowerValue { get; }

        public TestInspectorDoc(string root, string key, int power)
        {
            Root = root;
            Key = key;
            PowerValue = power;
            using var doc = JsonDocument.Parse($"{{\"power\":{power}}}");
            Data = doc.RootElement.Clone();
        }

        public bool SetField(string field, JsonElement value) => false;
        public void PreviewField(string field, JsonElement value) { }
        public void EndContinuous(bool cancel) => ContinuousField = null;
        public bool Undo() => false;
        public bool Redo() => false;
        public bool Restore() => false;
        public void Save() => Dirty = false;
        public void Close(bool discard = false)
        {
            ClosedViaNormalClose = true;
            // Mimic ValueOnClose() throwing IOException when ownsWrites==true and external JSON is reformatted!
            throw new IOException("ValueOnClose must NOT be called during external reload");
        }
        public void ReleaseForExternalReload()
        {
            if (Dirty || ContinuousField != null)
                throw new InvalidOperationException("dirty document cannot be released for external reload");
            ReleasedForExternalReload = true;
        }
    }

    private static void VerifyInspectorAndSlotExternalReload(Action<bool, string> Require)
    {
        string root = Path.Combine(Path.GetTempPath(), "cascaded-inspector-reload-" + Guid.NewGuid().ToString("N"));
        string assetRoot = Path.Combine(root, "CAAssets");
        Directory.CreateDirectory(Path.Combine(assetRoot, "Materials"));
        var codec = new DummyMatCodec();
        using var codecStage = GeneratedAssetCodec.Stage(new Dictionary<string, GeneratedAssetCodec> { [codec.Id] = codec });
        try
        {
            string goldPath = Path.Combine(assetRoot, "Materials", "Gold.mat");
            string silverPath = Path.Combine(assetRoot, "Materials", "Silver.mat");
            File.WriteAllBytes(goldPath, new DummyMatAsset { Power = 10 }.Serialize());
            File.WriteAllBytes(silverPath, new DummyMatAsset { Power = 20 }.Serialize());

            // 6a. AssetDatabase.TryReloadSlotInPlace: preserves same GameResourceSlot identity & bumps Revision; corrupt file preserves old payload!
            var slot = new GameResourceSlot(codec.Id, new DummyMatAsset { Power = 10 }) { Path = "Materials/Gold.mat" };
            long rev0 = slot.Revision;

            File.WriteAllText(goldPath, "{\n  \"type\": \"test.mat\",\n  \"version\": 1,\n  \"data\": {\n    \"power\": 42\n  }\n}\n", Encoding.UTF8);
            Require(AssetDatabase.TryReloadSlotInPlace(slot, codec.Id, "Materials/Gold.mat", goldPath, out string slotErr), $"TryReloadSlotInPlace failed: {slotErr}");
            Require(((DummyMatAsset)slot.Payload).Power == 42 && slot.Revision == rev0 + 1, "slot payload/revision not updated in-place");

            File.WriteAllText(goldPath, "{corrupt json", Encoding.UTF8);
            Require(!AssetDatabase.TryReloadSlotInPlace(slot, codec.Id, "Materials/Gold.mat", goldPath, out string corruptErr) && !string.IsNullOrEmpty(corruptErr),
                "corrupt JSON must fail TryReloadSlotInPlace");
            Require(((DummyMatAsset)slot.Payload).Power == 42 && slot.Revision == rev0 + 1, "corrupt JSON must preserve old GameResourceSlot payload and revision");

            File.WriteAllText(goldPath, "{\n  \"type\": \"test.mat\",\n  \"version\": 1,\n  \"data\": { \"power\": 42 }\n}\n", Encoding.UTF8);

            // 6b. AssetInspector.TryReloadExternal: active dirty, inactive dirty, active clean + corrupt, active clean + valid pretty-printed JSON
            var openedDocs = new Dictionary<string, TestInspectorDoc>(StringComparer.OrdinalIgnoreCase);
            var inspector = new AssetInspector(
                (r, k) =>
                {
                    string fp = Path.Combine(r, k.Replace('/', Path.DirectorySeparatorChar));
                    var decoded = (DummyMatAsset)GeneratedAssetCodec.Decode(File.ReadAllBytes(fp), k);
                    var d = new TestInspectorDoc(r, k, decoded.Power);
                    openedDocs[k] = d;
                    return d;
                },
                (string rel, out string err) =>
                {
                    if (string.Equals(rel, "Materials/Gold.mat", StringComparison.OrdinalIgnoreCase))
                        return AssetDatabase.TryReloadSlotInPlace(slot, codec.Id, rel, goldPath, out err);
                    err = null;
                    return false;
                });

            // Open Gold (dirty) -> select Silver (so Gold becomes an INACTIVE dirty tab in documents!)
            inspector.Select(assetRoot, "Materials/Gold.mat");
            var goldDoc = openedDocs["Materials/Gold.mat"];
            goldDoc.Dirty = true;
            inspector.Select(assetRoot, "Materials/Silver.mat");
            var silverDoc = openedDocs["Materials/Silver.mat"];

            // External edit on INACTIVE dirty Gold.mat -> MUST skip & preserve Gold's unsaved state!
            File.WriteAllText(goldPath, "{\"type\":\"test.mat\",\"version\":1,\"data\":{\"power\":99}}", Encoding.UTF8);
            bool okInactiveDirty = inspector.TryReloadExternal(assetRoot, "Materials/Gold.mat", out bool skippedInactive, out string diagInactive);
            Require(!okInactiveDirty && skippedInactive && !string.IsNullOrEmpty(diagInactive), "inactive dirty doc must be skipped with diagnostic");
            Require(!goldDoc.ReleasedForExternalReload && inspector.Selection == "Materials/Silver.mat", "inactive dirty doc must remain intact and active tab unchanged");

            // Active dirty doc (Silver) -> MUST skip & preserve Silver!
            silverDoc.Dirty = true;
            File.WriteAllText(silverPath, "{\"type\":\"test.mat\",\"version\":1,\"data\":{\"power\":88}}", Encoding.UTF8);
            bool okActiveDirty = inspector.TryReloadExternal(assetRoot, "Materials/Silver.mat", out bool skippedActive, out string diagActive);
            Require(!okActiveDirty && skippedActive && !string.IsNullOrEmpty(diagActive), "active dirty doc must be skipped with diagnostic");
            Require(!silverDoc.ReleasedForExternalReload, "active dirty doc must not be released");

            // Switch back to Gold (clean) -> write CORRUPT JSON externally -> MUST NOT close Gold!
            goldDoc.Dirty = false;
            // Note: Select on a clean doc with UndoCount==0 calls Close(); keep UndoCount==0 check safe by clearing dirty on a freshly selected doc:
            inspector.Deselect();
            var inspector2 = new AssetInspector(
                (r, k) =>
                {
                    string fp = Path.Combine(r, k.Replace('/', Path.DirectorySeparatorChar));
                    var decoded = (DummyMatAsset)GeneratedAssetCodec.Decode(File.ReadAllBytes(fp), k);
                    var d = new TestInspectorDoc(r, k, decoded.Power);
                    openedDocs[k] = d;
                    return d;
                },
                (string rel, out string err) =>
                {
                    if (string.Equals(rel, "Materials/Gold.mat", StringComparison.OrdinalIgnoreCase))
                        return AssetDatabase.TryReloadSlotInPlace(slot, codec.Id, rel, goldPath, out err);
                    err = null;
                    return false;
                });
            inspector2.Select(assetRoot, "Materials/Gold.mat");
            var cleanGold = openedDocs["Materials/Gold.mat"];

            File.WriteAllText(goldPath, "{not valid json", Encoding.UTF8);
            bool okCorruptClean = inspector2.TryReloadExternal(assetRoot, "Materials/Gold.mat", out bool skippedCorrupt, out string diagCorrupt);
            Require(!okCorruptClean && !skippedCorrupt && !string.IsNullOrEmpty(diagCorrupt), "corrupt external edit on clean doc must return diagnostic without crashing");
            Require(!cleanGold.ReleasedForExternalReload && inspector2.Selection == "Materials/Gold.mat" && inspector2.HasOpenDocumentForKey("Materials/Gold.mat"),
                "corrupt external edit must NOT close the open clean Inspector document");

            // Now write VALID pretty-printed JSON (power=777) -> MUST call ReleaseForExternalReload (NOT Close/ValueOnClose), reload slot in-place, and re-select Gold with Power==777!
            long revBeforeReload = slot.Revision;
            File.WriteAllText(goldPath, "{\n  \"type\": \"test.mat\",\n  \"version\": 1,\n  \"data\": {\n    \"power\": 777\n  }\n}\n", Encoding.UTF8);
            bool okCleanReload = inspector2.TryReloadExternal(assetRoot, "Materials/Gold.mat", out bool skippedClean, out string diagClean);
            Require(okCleanReload && !skippedClean && diagClean == null, $"clean external reload failed: {diagClean}");
            Require(cleanGold.ReleasedForExternalReload && !cleanGold.ClosedViaNormalClose, "clean external reload must use ReleaseForExternalReload (not Close/ValueOnClose)");
            Require(((DummyMatAsset)slot.Payload).Power == 777 && slot.Revision == revBeforeReload + 1, "clean external reload must update GameResourceSlot in-place");
            Require(inspector2.Selection == "Materials/Gold.mat" && openedDocs["Materials/Gold.mat"].PowerValue == 777, "active Inspector tab must re-open with new external value");

            // 6c. Default AssetInspector without active native host must NOT throw InvalidOperationException
            var defaultInspector = new AssetInspector();
            bool okNoHost = defaultInspector.TryReloadExternal(assetRoot, "Materials/Gold.mat", out bool skippedNoHost, out string diagNoHost);
            Require(!okNoHost && !skippedNoHost && diagNoHost == null, "TryReloadExternal without active host must return false cleanly without throwing");
        }
        finally
        {
            if (Directory.Exists(root)) Directory.Delete(root, recursive: true);
        }
    }
}
