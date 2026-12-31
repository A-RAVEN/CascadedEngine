using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

/// <summary>
/// ASSET-06 unit tests: source-product artifact manifest, DDC cache backends (filesystem / real HTTP
/// reference server / composite), cache config security red lines and cross-language importHash vectors.
/// </summary>
internal static class AssetArtifactCacheTests
{
    private static void Require(bool ok, string message)
    {
        if (!ok) throw new InvalidOperationException("AssetArtifactCacheTests: " + message);
    }

    private static string Sha256Hex(byte[] bytes) => Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();

    private static string NewTempDir(string prefix)
    {
        string dir = Path.Combine(Path.GetTempPath(), prefix + "-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        return dir;
    }

    private static string NewProject(out string projectRoot)
    {
        projectRoot = NewTempDir("cascaded-asset06-proj");
        Directory.CreateDirectory(Path.Combine(projectRoot, "CAResources"));
        Directory.CreateDirectory(Path.Combine(projectRoot, "CAAssets"));
        return projectRoot;
    }

    private static void SafeDelete(string dir)
    {
        try { if (!string.IsNullOrEmpty(dir) && Directory.Exists(dir)) Directory.Delete(dir, recursive: true); }
        catch (Exception) { }
    }

    private static AssetArtifactEntry PngEntry(string guid, string relBase, string sourceSha = null)
    {
        string sourcePath = relBase + ".png";
        string productPath = relBase + ".tex";
        string srcSha = sourceSha ?? Sha256Hex(Encoding.UTF8.GetBytes("src:" + relBase));
        return AssetArtifactEntry.Create(
            guid, productPath, sourcePath, "builtin.png-to-tex", 1, "any",
            srcSha, string.Empty, Sha256Hex(Encoding.UTF8.GetBytes("prod:" + relBase)), 42);
    }

    private static string ManualManifestJson(params AssetArtifactEntry[] entries)
    {
        var sb = new StringBuilder();
        sb.Append("{\n  \"schemaVersion\": 1,\n  \"entries\": [\n");
        for (int i = 0; i < entries.Length; ++i)
        {
            var e = entries[i];
            sb.Append("    {");
            sb.Append($"\"assetGuid\": \"{e.AssetGuid}\", ");
            sb.Append($"\"productPath\": \"{e.ProductPath}\", ");
            sb.Append($"\"sourcePath\": \"{e.SourcePath}\", ");
            sb.Append($"\"importerId\": \"{e.ImporterId}\", ");
            sb.Append($"\"importerVersion\": {e.ImporterVersion}, ");
            sb.Append($"\"platform\": \"{e.Platform}\", ");
            sb.Append($"\"sourceSha256\": \"{e.SourceSha256}\", ");
            sb.Append($"\"metaSha256\": \"{e.MetaSha256}\", ");
            sb.Append($"\"importHash\": \"{e.ImportHash}\", ");
            sb.Append($"\"productSha256\": \"{e.ProductSha256}\", ");
            sb.Append($"\"productSizeBytes\": {e.ProductSizeBytes}");
            sb.Append(i + 1 < entries.Length ? "},\n" : "}\n");
        }
        sb.Append("  ]\n}\n");
        return sb.ToString();
    }

    private static AssetArtifactManifestException ExpectManifestError(string code, Action action, string label)
    {
        try
        {
            action();
        }
        catch (AssetArtifactManifestException ex)
        {
            Require(ex.Code == code, $"{label}: expected {code}, got {ex.Code} ({ex.Message})");
            return ex;
        }
        throw new InvalidOperationException($"AssetArtifactCacheTests: {label}: expected {code} but no exception thrown");
    }

    internal static void Run()
    {
        RunManifestTests();
        RunCacheConfigTests();
        RunFileSystemCacheTests();
        RunCompositeCacheTests();
        RunHttpCacheTests();
        RunGuidIndexAndSceneConsumptionTests();
        RunReimporterStateMachineTests();
        RunReadOnlyAuthoringAndProtocolTests();
        Console.WriteLine("PASS: AssetArtifactCacheTests (manifest, config, FS/composite/HTTP DDC, GUID index & scene resolution, reimporter hydration/I2/read-through/cancel, read-only guards & protocol)");
    }

    // ------------------------------------------------------------------
    // 1. AssetArtifactManifest (Task 2.1)
    // ------------------------------------------------------------------
    private static void RunManifestTests()
    {
        // 1.1 Cross-language deterministic importHash vectors (computed with Python hashlib on the same payload).
        string v1 = AssetArtifactManifest.ComputeImportHash("builtin.png-to-tex", 1, "any", new string('a', 64), string.Empty);
        Require(v1 == "49bd3257f2f685d0d2401758a769144d1799ea7e068b6f290a83833a77caa72b",
            "importHash vector 1 mismatch: " + v1);
        string v2 = AssetArtifactManifest.ComputeImportHash("audio.caau", 2, "win64", new string('0', 64), new string('b', 64));
        Require(v2 == "3df57fb38677ca406dc13769a47d4eb324684f11a7352b3689fd7ec4b3bab479",
            "importHash vector 2 mismatch: " + v2);

        // 1.2 ISourceAssetReimporter zero-breaking default members.
        ISourceAssetReimporter minimal = new MinimalReimporter();
        Require(minimal.ImporterVersion == 1, "default ImporterVersion must be 1");
        Require(minimal.TargetPlatform == "any", "default TargetPlatform must be 'any'");
        Require(minimal.IsDeterministicForSharedCache, "default IsDeterministicForSharedCache must be true");

        // 1.3 UTF-8 code-point ordering (differs from UTF-16 ordinal on non-BMP characters).
        Require(AssetArtifactManifest.CompareUtf8Ordinal("A/\uE000.tex", "A/\U00010000.tex") < 0,
            "CompareUtf8Ordinal must order U+E000 before U+10000");
        Require(string.CompareOrdinal("\U00010000", "\uE000") < 0,
            "sanity: UTF-16 ordinal ordering should differ from UTF-8 code-point ordering here");

        string project = NewProject(out _);
        try
        {
            var entryA = PngEntry(Guid.NewGuid().ToString("D"), "Textures/Alpha");
            var entryNonBmp = PngEntry(Guid.NewGuid().ToString("D"), "Textures/\U00010000");
            var entryPrivateUse = PngEntry(Guid.NewGuid().ToString("D"), "Textures/\uE000");
            var entryZ = PngEntry(Guid.NewGuid().ToString("D"), "Textures/Zulu");

            // Save must sort by UTF-8 code-point order: private-use U+E000 < non-BMP U+10000, 'A' < 'Z' < U+E000.
            var manifest = new AssetArtifactManifest(new[] { entryZ, entryNonBmp, entryPrivateUse, entryA });
            manifest.Save(project);
            byte[] savedBytes = File.ReadAllBytes(AssetArtifactManifest.PathFor(project));
            Require(!savedBytes.Contains((byte)'\r') && savedBytes.Length > 0 && savedBytes[^1] == (byte)'\n',
                "AssetArtifactManifest.Serialize must emit pure LF bytes with trailing newline (1:1 Python parity)");
            string savedText = Encoding.UTF8.GetString(savedBytes);
            Require(!Directory.EnumerateFiles(project, "*.tmp", SearchOption.TopDirectoryOnly).Any(), "Save left temp files behind");
            var loaded = AssetArtifactManifest.Load(project);
            Require(loaded.Entries.Count == 4, "round-trip entry count");
            Require(loaded.Entries[0].ProductPath == entryA.ProductPath, "first sorted entry must be Alpha");
            Require(loaded.Entries[1].ProductPath == entryZ.ProductPath, "second sorted entry must be Zulu");
            Require(loaded.Entries[2].ProductPath == entryPrivateUse.ProductPath, "third sorted entry must be U+E000");
            Require(loaded.Entries[3].ProductPath == entryNonBmp.ProductPath, "last sorted entry must be U+10000");
            Require(savedText.Contains("schemaVersion"), "saved manifest lost schemaVersion");
            Require(loaded.FindByProductPath(entryA.ProductPath)?.AssetGuid == entryA.AssetGuid, "FindByProductPath mismatch");
            Require(loaded.FindBySourcePath(entryZ.SourcePath)?.AssetGuid == entryZ.AssetGuid, "FindBySourcePath mismatch");
            Require(loaded.FindByGuid(entryZ.AssetGuid)?.ProductPath == entryZ.ProductPath, "FindByGuid mismatch");
            Require(loaded.Upsert(PngEntry(entryA.AssetGuid, "Textures/Alpha")).Entries.Count == 4, "Upsert must replace same productPath");
            Require(loaded.RemoveByProductPath(entryZ.ProductPath).Entries.Count == 3, "RemoveByProductPath mismatch");
            Require(loaded.RemoveBySourcePath(entryZ.SourcePath).Entries.Count == 3, "RemoveBySourcePath mismatch");
            Require(!AssetArtifactManifest.SourceExists(project, entryA), "file-less source must not be reported present");

            // 1.4 Unsorted entries in an externally supplied manifest are explicitly rejected.
            string unsorted = ManualManifestJson(entryZ, entryA);
            ExpectManifestError(AssetArtifactErrorCodes.ManifestUnsorted,
                () => AssetArtifactManifest.Parse(unsorted), "unsorted entries");

            // 1.5 Strict ownership whitelist (native assets never become hydration targets).
            var sceneProduct = AssetArtifactEntry.Create(Guid.NewGuid().ToString("D"), "Scenes/Level.scene", "Scenes/Level.png",
                "builtin.png-to-tex", 1, "any", new string('a', 64), string.Empty, new string('b', 64), 1);
            ExpectManifestError(AssetArtifactErrorCodes.Ownership,
                () => AssetArtifactManifest.ValidateAll(new[] { sceneProduct }), ".scene product forbidden");
            var matProduct = AssetArtifactEntry.Create(Guid.NewGuid().ToString("D"), "Materials/Gold.mat", "Materials/Gold.png",
                "builtin.png-to-tex", 1, "any", new string('a', 64), string.Empty, new string('b', 64), 1);
            ExpectManifestError(AssetArtifactErrorCodes.Ownership,
                () => AssetArtifactManifest.ValidateAll(new[] { matProduct }), ".mat product forbidden");
            var rmlProduct = AssetArtifactEntry.Create(Guid.NewGuid().ToString("D"), "UI/Hud.rml", "UI/Hud.png",
                "builtin.png-to-tex", 1, "any", new string('a', 64), string.Empty, new string('b', 64), 1);
            ExpectManifestError(AssetArtifactErrorCodes.Ownership,
                () => AssetArtifactManifest.ValidateAll(new[] { rmlProduct }), ".rml product forbidden");
            var shlibProduct = AssetArtifactEntry.Create(Guid.NewGuid().ToString("D"), "Shaders/Vulkan.shLib", "Shaders/Vulkan.png",
                "builtin.png-to-tex", 1, "any", new string('a', 64), string.Empty, new string('b', 64), 1);
            // .shLib 既是受限段（先命中路径安全）也是禁水合后缀：三端均显式拒绝。
            ExpectManifestError(AssetArtifactErrorCodes.PathUnsafe,
                () => AssetArtifactManifest.ValidateAll(new[] { shlibProduct }), ".shLib product forbidden");
            var cueProduct = AssetArtifactEntry.Create(Guid.NewGuid().ToString("D"), "Audio/Click.cue", "Audio/Click.png",
                "builtin.png-to-tex", 1, "any", new string('a', 64), string.Empty, new string('b', 64), 1);
            ExpectManifestError(AssetArtifactErrorCodes.Ownership,
                () => AssetArtifactManifest.ValidateAll(new[] { cueProduct }), ".cue product forbidden");
            var codeSource = AssetArtifactEntry.Create(Guid.NewGuid().ToString("D"), "Scripts/Game.tex", "Scripts/Game.cs",
                "builtin.png-to-tex", 1, "any", new string('a', 64), string.Empty, new string('b', 64), 1);
            ExpectManifestError(AssetArtifactErrorCodes.Ownership,
                () => AssetArtifactManifest.ValidateAll(new[] { codeSource }), ".cs source forbidden");

            // 1.6 Path escape / traversal / illegal segments.
            foreach (string badPath in new[] { "../Escape.tex", "Textures/../../Escape.tex", "/Abs.tex", "Textures//Dup.tex", "obj/Out.tex", ".cascaded/Ddc.tex" })
            {
                var bad = AssetArtifactEntry.Create(Guid.NewGuid().ToString("D"), badPath, "Textures/Icon.png",
                    "builtin.png-to-tex", 1, "any", new string('a', 64), string.Empty, new string('b', 64), 1);
                ExpectManifestError(AssetArtifactErrorCodes.PathUnsafe,
                    () => AssetArtifactManifest.ValidateAll(new[] { bad }), "unsafe path " + badPath);
            }

            // 1.7 Hash / UUID / platform / version validation.
            var good = PngEntry(Guid.NewGuid().ToString("D"), "Textures/Icon");
            ExpectManifestError(AssetArtifactErrorCodes.ImportHashMismatch,
                () => AssetArtifactManifest.ValidateAll(new[] { good with { ImportHash = new string('0', 64) } }), "importHash tamper");
            ExpectManifestError(AssetArtifactErrorCodes.ManifestInvalid,
                () => AssetArtifactManifest.ValidateAll(new[] { good with { SourceSha256 = "abc" } }), "truncated sourceSha256");
            ExpectManifestError(AssetArtifactErrorCodes.ManifestInvalid,
                () => AssetArtifactManifest.ValidateAll(new[] { good with { AssetGuid = "not-a-guid" } }), "invalid uuid");
            ExpectManifestError(AssetArtifactErrorCodes.ManifestInvalid,
                () => AssetArtifactManifest.ValidateAll(new[] { good with { AssetGuid = good.AssetGuid.ToUpperInvariant() } }), "uppercase uuid");
            ExpectManifestError(AssetArtifactErrorCodes.ManifestInvalid,
                () => AssetArtifactManifest.Parse(ManualManifestJson(good with { AssetGuid = good.AssetGuid.ToUpperInvariant() })), "uppercase uuid in Parse");
            ExpectManifestError(AssetArtifactErrorCodes.ManifestInvalid,
                () => AssetArtifactManifest.ValidateAll(new[] { good with { ImporterId = "bad|importer" } }), "pipe in importerId");
            ExpectManifestError(AssetArtifactErrorCodes.ManifestInvalid,
                () => AssetArtifactManifest.ValidateAll(new[] { good with { ImporterId = "bad importer" } }), "whitespace in importerId");
            ExpectManifestError(AssetArtifactErrorCodes.ManifestInvalid,
                () => AssetArtifactManifest.ValidateAll(new[] { good with { Platform = "ANY" } }), "uppercase platform");
            ExpectManifestError(AssetArtifactErrorCodes.ManifestInvalid,
                () => AssetArtifactManifest.ValidateAll(new[] { good with { ProductSizeBytes = -1 } }), "negative productSizeBytes");

            // 1.8 Case-insensitive duplicate productPath / duplicate GUID conflicts.
            var dupCase = PngEntry(Guid.NewGuid().ToString("D"), "Textures/ICON");
            ExpectManifestError(AssetArtifactErrorCodes.DuplicatePath,
                () => AssetArtifactManifest.ValidateAll(new[] { good, dupCase }), "case-insensitive duplicate productPath");
            var dupGuid = PngEntry(good.AssetGuid, "Textures/Other");
            ExpectManifestError(AssetArtifactErrorCodes.DuplicateGuid,
                () => AssetArtifactManifest.ValidateAll(new[] { good, dupGuid }), "duplicate guid on unrelated asset");

            // 1.9 .meta GUID authority: equal GUID => legal 1:1 merge; different/unreadable => E_ARTIFACT_GUID_MISMATCH.
            string sourceFull = Path.Combine(project, "CAResources", "Textures", "Icon.png");
            Directory.CreateDirectory(Path.GetDirectoryName(sourceFull));
            File.WriteAllBytes(sourceFull, new byte[] { 1, 2, 3 });
            string metaPath = sourceFull + ".meta";
            File.WriteAllText(metaPath, "{\"formatVersion\":1,\"guid\":\"" + good.AssetGuid + "\"}");
            var merged = new AssetArtifactManifest(new[] { good });
            merged.Save(project);
            var reloaded = AssetArtifactManifest.Load(project);
            Require(reloaded.FindByGuid(good.AssetGuid)?.SourcePath == good.SourcePath, "1:1 .meta merge must load");
            Require(AssetArtifactManifest.SourceExists(project, good), "source present after writing .png");

            string otherGuid = Guid.NewGuid().ToString("D");
            File.WriteAllText(metaPath, "{\"formatVersion\":1,\"guid\":\"" + otherGuid + "\"}");
            ExpectManifestError(AssetArtifactErrorCodes.GuidMismatch,
                () => AssetArtifactManifest.Load(project), "meta guid conflict");
            File.WriteAllText(metaPath, "{ broken json");
            ExpectManifestError(AssetArtifactErrorCodes.GuidMismatch,
                () => AssetArtifactManifest.Load(project), "unreadable meta guid");
            File.Delete(metaPath);

            // 1.10 Reparse point guard (junction under CAAssets).
            string junctionTarget = NewTempDir("cascaded-asset06-junction-target");
            string junctionPath = Path.Combine(project, "CAAssets", "Linked");
            try
            {
                bool created = TryCreateJunction(junctionPath, junctionTarget);
                if (created)
                {
                    var linked = PngEntry(Guid.NewGuid().ToString("D"), "Linked/Icon");
                    ExpectManifestError(AssetArtifactErrorCodes.ReparsePoint,
                        () => AssetArtifactManifest.ValidateAll(new[] { linked }, project), "junction inside CAAssets");
                }
            }
            finally
            {
                TryRemoveJunction(junctionPath);
                SafeDelete(junctionTarget);
            }
        }
        finally
        {
            SafeDelete(project);
        }
    }

    private static bool TryCreateJunction(string linkPath, string targetPath)
    {
        try
        {
            var psi = new ProcessStartInfo("cmd.exe", $"/c mklink /J \"{linkPath}\" \"{targetPath}\"")
            {
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                UseShellExecute = false,
                CreateNoWindow = true,
            };
            using var proc = Process.Start(psi);
            if (proc == null) return false;
            proc.StandardOutput.ReadToEnd();
            proc.StandardError.ReadToEnd();
            proc.WaitForExit(10000);
            return proc.ExitCode == 0 && Directory.Exists(linkPath);
        }
        catch (Exception)
        {
            return false;
        }
    }

    private static void TryRemoveJunction(string linkPath)
    {
        try
        {
            if (!Directory.Exists(linkPath)) return;
            var psi = new ProcessStartInfo("cmd.exe", $"/c rmdir \"{linkPath}\"")
            {
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                UseShellExecute = false,
                CreateNoWindow = true,
            };
            using var proc = Process.Start(psi);
            proc?.WaitForExit(10000);
        }
        catch (Exception)
        {
        }
    }

    private sealed class MinimalReimporter : ISourceAssetReimporter
    {
        public string ImporterId => "test.minimal";
        public IReadOnlyList<string> SourceExtensions { get; } = new[] { ".mini" };
        public string ProductExtension => ".miniprod";
        public string GetProductRelativePath(string relativeSourcePath) =>
            Path.ChangeExtension(relativeSourcePath.Replace('\\', '/'), ".miniprod");
        public void Import(AssetReimportContext context, CancellationToken ct)
        {
        }
    }

    // ------------------------------------------------------------------
    // 2. ArtifactCacheConfig (Task 2.2)
    // ------------------------------------------------------------------
    private static void RunCacheConfigTests()
    {
        string project = NewProject(out _);
        try
        {
            // 2.1 Defaults: only local .cascaded/ddc, no remote, enabled.
            var def = ArtifactCacheConfig.Load(project);
            Require(!def.Disabled && !def.ReadOnly && !def.HasRemote, "default config flags");
            Require(string.Equals(def.LocalDir, Path.Combine(project, ".cascaded", "ddc"), StringComparison.OrdinalIgnoreCase),
                "default LocalDir mismatch: " + def.LocalDir);
            Require(ArtifactCacheConfig.DefaultLocalDir(project) == def.LocalDir, "DefaultLocalDir helper mismatch");

            string manifestPath = Path.Combine(project, "EditorProject.json");
            void WriteProject(string artifactCacheJson) =>
                File.WriteAllText(manifestPath, "{\"schemaVersion\":2,\"name\":\"P\",\"artifactCache\":" + artifactCacheJson + "}");

            // 2.2 Plaintext credential keys are rejected with E_INSECURE_CACHE_CONFIG.
            foreach (string secretKey in new[] { "token", "authToken", "apiKey", "secret", "password", "authorization" })
            {
                WriteProject("{\"" + secretKey + "\":\"raw-secret\"}");
                Require(!ArtifactCacheConfig.TryLoad(project, out _, out string code, out string msg) &&
                        code == AssetArtifactErrorCodes.InsecureCacheConfig,
                    $"plaintext {secretKey} must be rejected with E_INSECURE_CACHE_CONFIG, got {code} ({msg})");
            }

            // 2.3 Protected/escaping cache directories & URL scheme.
            WriteProject("{\"localDir\":\"CAAssets/ddc\"}");
            Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeA, out _) &&
                    codeA == AssetArtifactErrorCodes.InsecureCacheConfig, "localDir in CAAssets must be rejected");
            WriteProject("{\"localDir\":\"CAResources/ddc\"}");
            Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeB, out _) &&
                    codeB == AssetArtifactErrorCodes.InsecureCacheConfig, "localDir in CAResources must be rejected");
            WriteProject("{\"localDir\":\"../escape-ddc\"}");
            Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeC, out _) &&
                    codeC == AssetArtifactErrorCodes.InsecureCacheConfig, "localDir escaping project must be rejected");
            WriteProject("{\"localDir\":\".\"}");
            Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeD, out _) &&
                    codeD == AssetArtifactErrorCodes.InsecureCacheConfig, "localDir == project root must be rejected");
            WriteProject("{\"remoteUrl\":\"ftp://cache.example/v1\"}");
            Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeE, out _) &&
                    codeE == AssetArtifactErrorCodes.InsecureCacheConfig, "non-http remoteUrl must be rejected");
            WriteProject("{\"remoteUrl\":\"http://user:pass@cache.example/\"}");
            Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeF, out _) &&
                    codeF == AssetArtifactErrorCodes.InsecureCacheConfig, "credentialed remoteUrl must be rejected");
            WriteProject("{\"authTokenEnvVar\":\"literal token value!\"}");
            Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeG, out _) &&
                    codeG == AssetArtifactErrorCodes.InsecureCacheConfig, "literal authTokenEnvVar must be rejected");
            WriteProject("{\"unknownKey\":\"x\"}");
            Require(ArtifactCacheConfig.TryLoad(project, out _, out string codeH, out _),
                $"unknown non-credential artifactCache key should be tolerated, got {codeH}");
            WriteProject("{\"readOnly\":\"yes\"}");
            Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeI, out _) &&
                    codeI == AssetArtifactErrorCodes.CacheConfigInvalid,
                $"non-bool readOnly must be rejected with E_ARTIFACT_CACHE_CONFIG, got {codeI}");

            // 2.4 Valid configuration with external shared dir + http remote + token env var.
            string shared = NewTempDir("cascaded-asset06-shared");
            try
            {
                WriteProject("{\"localDir\":\".cascaded/custom-ddc\",\"remoteDir\":\"" + shared.Replace("\\", "\\\\") +
                             "\",\"remoteUrl\":\"http://127.0.0.1:9/\",\"readOnly\":true,\"authTokenEnvVar\":\"MY_DDC_TOKEN\"}");
                var cfg = ArtifactCacheConfig.Load(project);
                Require(cfg.RemoteDir == shared, "remoteDir resolution mismatch");
                Require(cfg.RemoteUrl == "http://127.0.0.1:9", "remoteUrl normalization mismatch: " + cfg.RemoteUrl);
                Require(cfg.ReadOnly && cfg.AuthTokenEnvVar == "MY_DDC_TOKEN", "readOnly/authTokenEnvVar mismatch");
                Require(cfg.LocalDir.EndsWith(Path.Combine(".cascaded", "custom-ddc"), StringComparison.OrdinalIgnoreCase),
                    "relative localDir resolution mismatch: " + cfg.LocalDir);
                Require(cfg.HasRemote, "HasRemote must be true");

                // Absolute localDir inside EditorProject.json is rejected (external root must come from env CASCADED_ARTIFACT_CACHE_DIR).
                string external = NewTempDir("cascaded-asset06-extcache");
                try
                {
                    WriteProject("{\"localDir\":\"" + external.Replace("\\", "\\\\") + "\"}");
                    Require(!ArtifactCacheConfig.TryLoad(project, out _, out string extCode, out _) &&
                            extCode == AssetArtifactErrorCodes.InsecureCacheConfig,
                        $"absolute localDir in EditorProject.json must be rejected with E_INSECURE_CACHE_CONFIG, got {extCode}");
                }
                finally
                {
                    SafeDelete(external);
                }
            }
            finally
            {
                SafeDelete(shared);
            }

            // 2.5 Environment variables override EditorProject.json; DISABLE wins everything.
            WriteProject("{\"localDir\":\".cascaded/from-json\",\"readOnly\":false}");
            string envDir = NewTempDir("cascaded-asset06-envddc");
            try
            {
                var envMap = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
                {
                    [ArtifactCacheConfig.EnvDir] = envDir,
                    [ArtifactCacheConfig.EnvUrl] = "http://127.0.0.1:9",
                    [ArtifactCacheConfig.EnvReadOnly] = "1",
                };
                Func<string, string> reader = key => envMap.TryGetValue(key, out string v) ? v : null;
                Require(ArtifactCacheConfig.TryLoad(project, out var overridden, out string c2, out string m2, reader),
                    $"env override load failed: {c2} {m2}");
                Require(string.Equals(overridden.LocalDir, envDir, StringComparison.OrdinalIgnoreCase), "env dir override ignored");
                Require(overridden.RemoteUrl == "http://127.0.0.1:9", "env url override ignored");
                Require(overridden.ReadOnly, "env readOnly override ignored");

                envMap[ArtifactCacheConfig.EnvDisable] = "1";
                Require(ArtifactCacheConfig.TryLoad(project, out var disabled, out string c3, out string m3, reader),
                    $"disabled load failed: {c3} {m3}");
                Require(disabled.Disabled && !disabled.HasRemote,
                    "CASCADED_ARTIFACT_CACHE_DISABLE=1 must disable remote/shared cache");
                using (var backend = disabled.CreateBackend())
                    Require(backend is FileSystemArtifactCache,
                        "disabled config must stay L1-only (FileSystemArtifactCache, no remote composite)");

                envMap.Remove(ArtifactCacheConfig.EnvDisable);
                envMap[ArtifactCacheConfig.EnvDir] = Path.Combine(project, "CAAssets", "nope");
                Require(!ArtifactCacheConfig.TryLoad(project, out _, out string c4, out _, reader) &&
                        c4 == AssetArtifactErrorCodes.InsecureCacheConfig,
                    "env dir inside CAAssets must be rejected");
            }
            finally
            {
                SafeDelete(envDir);
            }

            // 2.6 Engine SDK root can never host a cache directory.
            string fakeSdk = NewTempDir("cascaded-asset06-sdk");
            string oldSdk = Environment.GetEnvironmentVariable("CASCADED_ENGINE_SDK");
            try
            {
                Environment.SetEnvironmentVariable("CASCADED_ENGINE_SDK", fakeSdk);
                WriteProject("{\"remoteDir\":\"" + Path.Combine(fakeSdk, "ddc").Replace("\\", "\\\\") + "\"}");
                Require(!ArtifactCacheConfig.TryLoad(project, out _, out string codeSdk, out string msgSdk) &&
                        codeSdk == AssetArtifactErrorCodes.InsecureCacheConfig,
                    $"cache dir inside Engine SDK must be rejected, got {codeSdk} ({msgSdk})");
            }
            finally
            {
                Environment.SetEnvironmentVariable("CASCADED_ENGINE_SDK", oldSdk);
                SafeDelete(fakeSdk);
            }
        }
        finally
        {
            SafeDelete(project);
        }
    }

    // ------------------------------------------------------------------
    // 3. FileSystemArtifactCache (Task 2.2)
    // ------------------------------------------------------------------
    private static void RunFileSystemCacheTests()
    {
        string root = NewTempDir("cascaded-asset06-fs");
        string work = NewTempDir("cascaded-asset06-fswork");
        try
        {
            byte[] content = Encoding.UTF8.GetBytes("cascaded-artifact-content-" + new string('x', 300));
            string contentSha = Sha256Hex(content);
            string productFile = Path.Combine(work, "product.bin");
            File.WriteAllBytes(productFile, content);
            string guid = Guid.NewGuid().ToString("D");
            var key = new ArtifactCacheKey("any", guid, contentSha);

            Require(key.IsValid(), "valid key rejected");
            Require(!new ArtifactCacheKey("ANY", guid, contentSha).IsValid(), "uppercase platform key must be invalid");
            Require(!new ArtifactCacheKey("any", guid.ToUpperInvariant(), contentSha).IsValid(), "uppercase guid key must be invalid");
            Require(!new ArtifactCacheKey("any", guid, contentSha[..63]).IsValid(), "short importHash must be invalid");
            Require(!new ArtifactCacheKey("../x", guid, contentSha).IsValid(), "traversal platform must be invalid");

            var cache = new FileSystemArtifactCache(root);
            Require(!cache.Exists(key, CancellationToken.None), "empty cache must not report exists");
            Require(!cache.TryPutFromFile(key, productFile, new string('0', 64), CancellationToken.None, out string badShaDiag) &&
                    !string.IsNullOrEmpty(badShaDiag), "put with mismatched productSha256 must fail");
            Require(cache.TryPutFromFile(key, productFile, contentSha, CancellationToken.None, out string putDiag),
                "first put must succeed: " + putDiag);
            Require(cache.Exists(key, CancellationToken.None), "put object must exist");
            string expectedObject = Path.Combine(root, "any", guid, contentSha);
            Require(File.Exists(expectedObject), "cache object layout must be <root>/<platform>/<guid>/<hash>");
            Require(cache.TryPutFromFile(key, productFile, contentSha, CancellationToken.None, out _), "idempotent same-content put must succeed");

            // Same key, different content => anti-poisoning refusal (409 semantics).
            string otherFile = Path.Combine(work, "other.bin");
            byte[] other = Encoding.UTF8.GetBytes("different-bytes");
            File.WriteAllBytes(otherFile, other);
            Require(!cache.TryPutFromFile(key, otherFile, Sha256Hex(other), CancellationToken.None, out string poisonDiag),
                "same-key different-content put must be refused");
            Require(File.ReadAllBytes(productFile).SequenceEqual(File.ReadAllBytes(expectedObject)), "refused put must not alter cache object");

            // Fetch verified hit.
            string dest = Path.Combine(work, "out", "hydrated.bin");
            var hit = cache.TryFetchToFile(key, dest, contentSha, content.Length, CancellationToken.None);
            Require(hit.Status == ArtifactCacheFetchStatus.Hit && hit.IsHit, "fetch must hit");
            Require(File.ReadAllBytes(dest).SequenceEqual(content), "fetched bytes mismatch");
            Require(hit.Sha256 == contentSha && hit.BytesWritten == content.Length, "fetch result readings mismatch");

            // Missing expected hash / wrong hash / wrong size: refuse or report IntegrityMismatch without touching dest.
            byte[] sentinel = Encoding.UTF8.GetBytes("sentinel-destination");
            File.WriteAllBytes(dest, sentinel);
            Require(cache.TryFetchToFile(key, dest, string.Empty, content.Length, CancellationToken.None).Status == ArtifactCacheFetchStatus.IntegrityMismatch,
                "missing expected hash must be refused");
            Require(cache.TryFetchToFile(key, dest, contentSha, content.Length + 1, CancellationToken.None).Status == ArtifactCacheFetchStatus.IntegrityMismatch,
                "wrong expected size must be IntegrityMismatch");
            Require(cache.TryFetchToFile(key, dest, new string('f', 64), content.Length, CancellationToken.None).Status == ArtifactCacheFetchStatus.IntegrityMismatch,
                "wrong expected sha must be IntegrityMismatch");
            Require(File.ReadAllBytes(dest).SequenceEqual(sentinel), "failed fetch must leave destination untouched");

            var miss = cache.TryFetchToFile(new ArtifactCacheKey("any", guid, new string('a', 64)), dest, new string('a', 64), 1, CancellationToken.None);
            Require(miss.Status == ArtifactCacheFetchStatus.Miss, "unknown key must be Miss");

            // Read-only backend refuses puts but still serves fetches.
            var readOnlyCache = new FileSystemArtifactCache(root, readOnly: true);
            Require(readOnlyCache.IsReadOnly, "readOnly flag missing");
            string another = Path.Combine(work, "another.bin");
            File.WriteAllBytes(another, Encoding.UTF8.GetBytes("another"));
            Require(!readOnlyCache.TryPutFromFile(new ArtifactCacheKey("any", guid, Sha256Hex(File.ReadAllBytes(another))), another,
                Sha256Hex(File.ReadAllBytes(another)), CancellationToken.None, out string roDiag) && !string.IsNullOrEmpty(roDiag),
                "read-only cache must refuse put");
            Require(readOnlyCache.TryFetchToFile(key, dest, contentSha, content.Length, CancellationToken.None).Status == ArtifactCacheFetchStatus.Hit,
                "read-only cache must still fetch");

            // Invalid key throws ArgumentException (whitelist enforced before any IO).
            bool threw = false;
            try { cache.Exists(new ArtifactCacheKey("any", "not-a-guid", contentSha), CancellationToken.None); }
            catch (ArgumentException) { threw = true; }
            Require(threw, "invalid cache key must throw ArgumentException");

            // Intermediate junction ancestor in destination path must be refused without writing outside root!
            string juncOutside = NewTempDir("cascaded-asset06-junc-out");
            string juncMount = Path.Combine(work, "JuncLink");
            try
            {
                if (TryCreateJunction(juncMount, juncOutside))
                {
                    string nestedViaJunc = Path.Combine(juncMount, "NestedSub", "Escaped.bin");
                    var juncRes = cache.TryFetchToFile(key, nestedViaJunc, contentSha, content.Length, CancellationToken.None);
                    Require(juncRes.Status == ArtifactCacheFetchStatus.Unavailable,
                        "intermediate junction ancestor must be refused with Unavailable, got " + juncRes.Status);
                    Require(!File.Exists(Path.Combine(juncOutside, "NestedSub", "Escaped.bin")),
                        "junction hydration must NEVER write outside destination root");
                }
            }
            finally
            {
                try { if (Directory.Exists(juncMount)) Directory.Delete(juncMount); } catch (Exception) { }
                SafeDelete(juncOutside);
            }
        }
        finally
        {
            SafeDelete(root);
            SafeDelete(work);
        }
    }

    // ------------------------------------------------------------------
    // 4. CompositeArtifactCache (Task 2.2)
    // ------------------------------------------------------------------
    private static void RunCompositeCacheTests()
    {
        string l1Root = NewTempDir("cascaded-asset06-l1");
        string l2Root = NewTempDir("cascaded-asset06-l2");
        string work = NewTempDir("cascaded-asset06-composite");
        try
        {
            byte[] content = Encoding.UTF8.GetBytes("composite-content-" + new string('y', 128));
            string contentSha = Sha256Hex(content);
            string productFile = Path.Combine(work, "product.bin");
            File.WriteAllBytes(productFile, content);
            string guid = Guid.NewGuid().ToString("D");
            var key = new ArtifactCacheKey("any", guid, contentSha);

            using var l1 = new FileSystemArtifactCache(l1Root, backendId: "l1");
            using var l2 = new FileSystemArtifactCache(l2Root, backendId: "l2");
            using var composite = new CompositeArtifactCache(l1, l2);

            // Push writes both L1 and L2.
            Require(composite.TryPutFromFile(key, productFile, contentSha, CancellationToken.None, out string putDiag),
                "composite put failed: " + putDiag);
            Require(l1.Exists(key, CancellationToken.None) && l2.Exists(key, CancellationToken.None), "composite put must fill both levels");

            // L1 corruption: quarantine L1 object, fall back to L2, restore dest and backfill L1.
            string l1Object = l1.KeyFilePath(key);
            byte[] corrupted = File.ReadAllBytes(l1Object);
            corrupted[0] ^= 0xFF;
            File.WriteAllBytes(l1Object, corrupted);
            string dest = Path.Combine(work, "out", "recovered.bin");
            var recovered = composite.TryFetchToFile(key, dest, contentSha, content.Length, CancellationToken.None);
            Require(recovered.Status == ArtifactCacheFetchStatus.Hit, "L1 corruption must fall back to L2 hit, got " + recovered.Status);
            Require(File.ReadAllBytes(dest).SequenceEqual(content), "L2 fallback content mismatch");
            Require(File.ReadAllBytes(l1Object).SequenceEqual(content), "L2 hit must backfill healthy L1 object");
            string diags = string.Join("\n", composite.DrainDiagnostics());
            Require(diags.Contains("L1") && diags.Contains("隔离"), "L1 quarantine diagnostic missing: " + diags);

            // L2 corruption with cold L1: IntegrityMismatch and destination untouched.
            File.Delete(l1Object);
            string l2Object = l2.KeyFilePath(key);
            byte[] l2Bytes = File.ReadAllBytes(l2Object);
            l2Bytes[0] ^= 0xFF;
            File.WriteAllBytes(l2Object, l2Bytes);
            byte[] sentinel = Encoding.UTF8.GetBytes("sentinel");
            File.WriteAllBytes(dest, sentinel);
            var mismatch = composite.TryFetchToFile(key, dest, contentSha, content.Length, CancellationToken.None);
            Require(mismatch.Status == ArtifactCacheFetchStatus.IntegrityMismatch, "corrupted L2 must report IntegrityMismatch, got " + mismatch.Status);
            Require(File.ReadAllBytes(dest).SequenceEqual(sentinel), "IntegrityMismatch must leave destination untouched");
            Require(!File.Exists(l1Object), "corrupt L2 must not backfill L1");

            // L1-only composite returns L1 result unchanged (Miss).
            using var l1Only = new CompositeArtifactCache(l1);
            Require(l1Only.TryFetchToFile(key, dest, contentSha, content.Length, CancellationToken.None).Status == ArtifactCacheFetchStatus.Miss,
                "L1-only composite must report Miss");

            // Missing expected hash is refused before querying any level.
            Require(composite.TryFetchToFile(key, dest, string.Empty, content.Length, CancellationToken.None).Status ==
                    ArtifactCacheFetchStatus.IntegrityMismatch, "composite must refuse blind fetch without expected hash");

            // IsReadOnly composition semantics.
            using var ro1 = new FileSystemArtifactCache(l1Root, readOnly: true);
            using var ro2 = new FileSystemArtifactCache(l2Root, readOnly: true);
            using var roComposite = new CompositeArtifactCache(ro1, ro2);
            Require(roComposite.IsReadOnly, "composite of read-only levels must be read-only");
            Require(!roComposite.TryPutFromFile(key, productFile, contentSha, CancellationToken.None, out _), "read-only composite must refuse put");
        }
        finally
        {
            SafeDelete(l1Root);
            SafeDelete(l2Root);
            SafeDelete(work);
        }
    }

    // ------------------------------------------------------------------
    // 5. HttpArtifactCache against the real Tools/artifact_cache_server.py (Task 2.2 + 3.1)
    // ------------------------------------------------------------------
    private static string FindRepoRoot()
    {
        string cur = AppContext.BaseDirectory;
        for (int i = 0; i < 10 && !string.IsNullOrEmpty(cur); ++i)
        {
            if (File.Exists(Path.Combine(cur, "Tools", "artifact_cache_server.py"))) return cur;
            cur = Path.GetDirectoryName(cur);
        }
        return null;
    }

    private sealed class PythonServer : IDisposable
    {
        private readonly Process m_proc;
        internal string BaseUrl { get; }

        internal PythonServer(string repoRoot, string scriptPath, string[] args, IDictionary<string, string> env = null, string readyPrefix = "ARTIFACT_CACHE_SERVER_READY ")
        {
            var psi = new ProcessStartInfo("python")
            {
                WorkingDirectory = repoRoot,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                UseShellExecute = false,
                CreateNoWindow = true,
            };
            psi.ArgumentList.Add("-u");
            psi.ArgumentList.Add(scriptPath);
            foreach (string arg in args) psi.ArgumentList.Add(arg);
            psi.Environment["PYTHONDONTWRITEBYTECODE"] = "1";
            if (env != null)
                foreach (var kv in env) psi.Environment[kv.Key] = kv.Value;

            m_proc = Process.Start(psi) ?? throw new InvalidOperationException("failed to start python server");
            m_proc.BeginErrorReadLine();
            string ready = null;
            var deadline = Environment.TickCount64 + 15000;
            while (Environment.TickCount64 < deadline)
            {
                var readTask = m_proc.StandardOutput.ReadLineAsync();
                if (!readTask.Wait(15000))
                    break;
                string line = readTask.Result;
                if (line == null) break;
                if (line.StartsWith(readyPrefix, StringComparison.Ordinal))
                {
                    ready = line.Substring(readyPrefix.Length).Trim();
                    break;
                }
            }
            if (string.IsNullOrEmpty(ready))
            {
                try { if (!m_proc.HasExited) m_proc.Kill(entireProcessTree: true); } catch (Exception) { }
                throw new InvalidOperationException("python server did not become ready (missing marker " + readyPrefix + ")");
            }
            BaseUrl = ready;
        }

        public void Dispose()
        {
            try
            {
                if (!m_proc.HasExited)
                {
                    m_proc.Kill(entireProcessTree: true);
                    m_proc.WaitForExit(5000);
                }
            }
            catch (Exception)
            {
            }
            m_proc.Dispose();
        }
    }

    private static void RunHttpCacheTests()
    {
        string repoRoot = FindRepoRoot();
        Require(repoRoot != null, "could not locate repo root containing Tools/artifact_cache_server.py");
        string script = Path.Combine(repoRoot, "Tools", "artifact_cache_server.py");

        string storage = NewTempDir("cascaded-asset06-httpstore");
        string work = NewTempDir("cascaded-asset06-httpwork");
        const string tokenVar = "CASCADED_TEST_DDC_TOKEN";
        const string tokenValue = "s3cr3t-test-token-1234";
        string oldToken = Environment.GetEnvironmentVariable(tokenVar);
        Environment.SetEnvironmentVariable(tokenVar, tokenValue);
        try
        {
            byte[] content = Encoding.UTF8.GetBytes("http-ddc-content-" + new string('z', 200));
            string contentSha = Sha256Hex(content);
            string productFile = Path.Combine(work, "product.bin");
            File.WriteAllBytes(productFile, content);
            string guid = Guid.NewGuid().ToString("D");
            var key = new ArtifactCacheKey("any", guid, contentSha);

            using var server = new PythonServer(repoRoot, script,
                new[] { "--storage-dir", storage, "--port", "0", "--token-env", tokenVar, "--max-bytes", "1024", "--quiet" },
                new Dictionary<string, string> { [tokenVar] = tokenValue });

            string httpBase = server.BaseUrl;
            var env = new Dictionary<string, string> { [tokenVar] = tokenValue };
            string envKey = "CASCADED_TEST_HTTP_AUTH_TOKEN";
            Environment.SetEnvironmentVariable(envKey, tokenValue);

            // 5.1 Missing/incorrect token => 401 => put fails, fetch Unavailable (diagnostic must not leak token).
            using (var noAuth = new HttpArtifactCache(httpBase))
            {
                Require(!noAuth.TryPutFromFile(key, productFile, contentSha, CancellationToken.None, out string unauthDiag) &&
                        unauthDiag.Contains("401"), "put without token must fail with 401, got: " + unauthDiag);
                string dest0 = Path.Combine(work, "out", "noauth.bin");
                var r0 = noAuth.TryFetchToFile(key, dest0, contentSha, content.Length, CancellationToken.None);
                Require(r0.Status == ArtifactCacheFetchStatus.Unavailable, "fetch without token must be Unavailable, got " + r0.Status);
                Require(r0.Diagnostic == null || !r0.Diagnostic.Contains(tokenValue), "diagnostic must never contain the token value");
            }

            using var http = new HttpArtifactCache(httpBase, envKey, backendId: "http");
            Require(!http.Exists(key, CancellationToken.None), "object must not exist before put");

            // 5.2 Push with bearer token, idempotent re-push, 409 on same key with different content.
            Require(http.TryPutFromFile(key, productFile, contentSha, CancellationToken.None, out string putDiag),
                "authorized put must succeed: " + putDiag);
            Require(http.Exists(key, CancellationToken.None), "HEAD must report existing object");
            Require(http.TryPutFromFile(key, productFile, contentSha, CancellationToken.None, out _), "idempotent re-put must succeed");
            string otherFile = Path.Combine(work, "other.bin");
            byte[] other = Encoding.UTF8.GetBytes("other-http-content");
            File.WriteAllBytes(otherFile, other);
            Require(!http.TryPutFromFile(key, otherFile, Sha256Hex(other), CancellationToken.None, out string conflictDiag) &&
                    conflictDiag.Contains("409"), "same-key different-content put must fail with 409, got: " + conflictDiag);

            // 5.3 Cold L1 + HTTP L2 composite read-through hit (local re-import count is zero by construction).
            string coldL1 = NewTempDir("cascaded-asset06-coldl1");
            string l1Object = Path.Combine(coldL1, "any", guid, contentSha);
            var sw = Stopwatch.StartNew();
            try
            {
                using var l1 = new FileSystemArtifactCache(coldL1, backendId: "l1");
                using var httpForComposite = new HttpArtifactCache(httpBase, envKey, backendId: "http");
                using var composite = new CompositeArtifactCache(l1, httpForComposite);
                string dest = Path.Combine(work, "out", "coldl1.bin");
                var result = composite.TryFetchToFile(key, dest, contentSha, content.Length, CancellationToken.None);
                Require(result.Status == ArtifactCacheFetchStatus.Hit, "cold L1 must hit HTTP L2, got " + result.Status + " " + result.Diagnostic);
                Require(result.BackendId == "http", "cold L1 hit must be attributed to HTTP backend, got " + result.BackendId);
                Require(File.ReadAllBytes(dest).SequenceEqual(content), "HTTP fetched bytes mismatch");
                Require(File.Exists(l1Object) && File.ReadAllBytes(l1Object).SequenceEqual(content), "L2 hit must backfill L1");

                // 5.4 Tamper L1 object -> quarantined, L2 restores, L1 backfilled again.
                byte[] corrupted = File.ReadAllBytes(l1Object);
                corrupted[0] ^= 0xFF;
                File.WriteAllBytes(l1Object, corrupted);
                var restored = composite.TryFetchToFile(key, dest, contentSha, content.Length, CancellationToken.None);
                Require(restored.Status == ArtifactCacheFetchStatus.Hit, "L1 corruption must fall back to HTTP L2, got " + restored.Status);
                Require(File.ReadAllBytes(dest).SequenceEqual(content), "HTTP L2 restore content mismatch");
                Require(File.ReadAllBytes(l1Object).SequenceEqual(content), "healthy HTTP object must re-backfill L1");
                Require(string.Join("\n", composite.DrainDiagnostics()).Contains("隔离"), "L1 quarantine must record diagnostic");
            }
            finally
            {
                SafeDelete(coldL1);
            }

            // 5.5 Tamper L2 storage object 1 byte -> forced IntegrityMismatch, destination untouched.
            string storedObject = Path.Combine(storage, "any", guid, contentSha);
            Require(File.Exists(storedObject), "server storage object missing: " + storedObject);
            byte[] serverBytes = File.ReadAllBytes(storedObject);
            serverBytes[^1] ^= 0xFF;
            File.WriteAllBytes(storedObject, serverBytes);
            string tamperDest = Path.Combine(work, "out", "tampered.bin");
            byte[] sentinel = Encoding.UTF8.GetBytes("sentinel-http-dest");
            File.WriteAllBytes(tamperDest, sentinel);
            var tampered = http.TryFetchToFile(key, tamperDest, contentSha, content.Length, CancellationToken.None);
            Require(tampered.Status == ArtifactCacheFetchStatus.IntegrityMismatch,
                "tampered HTTP object must report IntegrityMismatch, got " + tampered.Status + " " + tampered.Diagnostic);
            Require(File.ReadAllBytes(tamperDest).SequenceEqual(sentinel), "IntegrityMismatch must leave destination untouched");

            // 5.6 Payload over --max-bytes => 413.
            byte[] big = new byte[2048];
            for (int i = 0; i < big.Length; ++i) big[i] = (byte)(i * 31 + 7);
            string bigFile = Path.Combine(work, "big.bin");
            File.WriteAllBytes(bigFile, big);
            var bigKey = new ArtifactCacheKey("any", Guid.NewGuid().ToString("D"), Sha256Hex(big));
            Require(!http.TryPutFromFile(bigKey, bigFile, Sha256Hex(big), CancellationToken.None, out string bigDiag) &&
                    bigDiag.Contains("413"), "oversized object must fail with 413, got: " + bigDiag);

            // 5.7 Redirects are never followed (anti token-leak): local 302 proxy -> main server must yield Unavailable.
            string redirectScript = Path.Combine(work, "redirect_server.py");
            File.WriteAllText(redirectScript,
                "import sys\n" +
                "from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer\n" +
                "TARGET = sys.argv[1]\n" +
                "class H(BaseHTTPRequestHandler):\n" +
                "    def log_message(self, *a): pass\n" +
                "    def _redir(self):\n" +
                "        self.send_response(302)\n" +
                "        self.send_header('Location', TARGET + self.path)\n" +
                "        self.send_header('Content-Length', '0')\n" +
                "        self.end_headers()\n" +
                "    def do_GET(self): self._redir()\n" +
                "    def do_HEAD(self): self._redir()\n" +
                "s = ThreadingHTTPServer(('127.0.0.1', 0), H)\n" +
                "print('READY http://127.0.0.1:%d' % s.server_address[1], flush=True)\n" +
                "s.serve_forever(poll_interval=0.2)\n");
            using (var redirect = new PythonServer(repoRoot, redirectScript, new[] { httpBase }, readyPrefix: "READY "))
            {
                using var aroundRedirect = new HttpArtifactCache(redirect.BaseUrl, envKey);
                string redirectDest = Path.Combine(work, "out", "redirect.bin");
                var redirectResult = aroundRedirect.TryFetchToFile(key, redirectDest, contentSha, content.Length, CancellationToken.None);
                Require(redirectResult.Status == ArtifactCacheFetchStatus.Unavailable,
                    "3xx redirect must not be followed (expected Unavailable, got " + redirectResult.Status + ")");
                Require(redirectResult.Diagnostic == null || !redirectResult.Diagnostic.Contains(tokenValue),
                    "redirect diagnostic must not leak token");
            }

            // 5.8 Read-only server => 403 on PUT, GET still works.
            string roStorage = NewTempDir("cascaded-asset06-rostore");
            try
            {
                byte[] roContent = Encoding.UTF8.GetBytes("readonly-server-content");
                string roSha = Sha256Hex(roContent);
                var roKey = new ArtifactCacheKey("any", Guid.NewGuid().ToString("D"), roSha);
                string roObject = Path.Combine(roStorage, "any", roKey.AssetGuid, roSha);
                Directory.CreateDirectory(Path.GetDirectoryName(roObject));
                File.WriteAllBytes(roObject, roContent);

                using var roServer = new PythonServer(repoRoot, script,
                    new[] { "--storage-dir", roStorage, "--port", "0", "--read-only", "--quiet" });
                using var roHttp = new HttpArtifactCache(roServer.BaseUrl, envKey);
                string roFile = Path.Combine(work, "ro.bin");
                File.WriteAllBytes(roFile, roContent);
                Require(!roHttp.TryPutFromFile(roKey, roFile, roSha, CancellationToken.None, out string roDiag) &&
                        roDiag.Contains("403"), "read-only server must reject PUT with 403, got: " + roDiag);
                string roDest = Path.Combine(work, "out", "ro.bin");
                var roHit = roHttp.TryFetchToFile(roKey, roDest, roSha, roContent.Length, CancellationToken.None);
                Require(roHit.Status == ArtifactCacheFetchStatus.Hit, "read-only server must still serve GET, got " + roHit.Status);
            }
            finally
            {
                SafeDelete(roStorage);
            }

            // 5.9 Offline: server stopped => Unavailable (graceful degradation, no crash).
            string offlineUrl = server.BaseUrl;
            server.Dispose();
            // 5.10 Direct HttpArtifactCache ctor rejects query/fragment URLs (matches ArtifactCacheConfig).
            foreach (string badHttpUrl in new[] { "http://127.0.0.1:8787?token=secret", "http://127.0.0.1:8787#frag" })
            {
                bool badUrlThrew = false;
                try { using var _ = new HttpArtifactCache(badHttpUrl); }
                catch (ArgumentException) { badUrlThrew = true; }
                Require(badUrlThrew, "HttpArtifactCache ctor must reject query/fragment: " + badHttpUrl);
            }
            using (var offline = new HttpArtifactCache(offlineUrl, envKey, requestTimeout: TimeSpan.FromSeconds(2)))
            {
                string offlineDest = Path.Combine(work, "out", "offline.bin");
                var offlineResult = offline.TryFetchToFile(key, offlineDest, contentSha, content.Length, CancellationToken.None);
                Require(offlineResult.Status == ArtifactCacheFetchStatus.Unavailable,
                    "offline HTTP cache must degrade to Unavailable, got " + offlineResult.Status);
                Require(offlineResult.Diagnostic == null || !offlineResult.Diagnostic.Contains(tokenValue),
                    "offline diagnostic must not leak token");
                Require(!offline.TryPutFromFile(key, productFile, contentSha, CancellationToken.None, out _),
                    "offline put must return false, not throw");
            }
            _ = env;
        }
        finally
        {
            Environment.SetEnvironmentVariable(tokenVar, oldToken);
            SafeDelete(storage);
            SafeDelete(work);
        }
    }

    // ------------------------------------------------------------------
    // 6. AssetIdentityIndex.BuildForProject, EnsureIdentity GUID reuse,
    //    1:1 logical merge vs E_ARTIFACT_GUID_MISMATCH, and Scene consumption
    // ------------------------------------------------------------------
    private static void RunGuidIndexAndSceneConsumptionTests()
    {
        string proj = NewTempDir("cascaded-asset06-guid");
        try
        {
            string srcRoot = Path.Combine(proj, "CAResources");
            string dstRoot = Path.Combine(proj, "CAAssets");
            Directory.CreateDirectory(Path.Combine(dstRoot, "Models", "Moved"));
            Directory.CreateDirectory(Path.Combine(dstRoot, "Scenes"));

            string movedMeshRel = "Models/Moved/Hero.mesh";
            string movedMeshFull = Path.Combine(dstRoot, "Models", "Moved", "Hero.mesh");
            byte[] meshBytes = Encoding.UTF8.GetBytes("CAMH-moved-mesh-payload");
            File.WriteAllBytes(movedMeshFull, meshBytes);
            string meshSha = Sha256Hex(meshBytes);
            string meshGuid = Guid.NewGuid().ToString("D");

            var entry = AssetArtifactEntry.Create(
                meshGuid,
                movedMeshRel,
                "Models/Moved/Hero.obj",
                "builtin.obj",
                1,
                "any",
                Sha256Hex(Encoding.UTF8.GetBytes("fake-obj-source")),
                string.Empty,
                meshSha,
                meshBytes.Length);
            new AssetArtifactManifest(new[] { entry }).Save(proj);

            // 6.1 Sourceless BuildForProject resolves moved product by GUID even when stale path no longer exists.
            var sparseIdx = AssetIdentityIndex.BuildForProject(proj);
            Require(sparseIdx.DuplicateGuids.Count == 0, "sparse index must have 0 duplicate GUIDs");
            Require(sparseIdx.MalformedMetas.Count == 0, "sparse index must have 0 malformed entries");
            var res = sparseIdx.ResolveRuntimeAsset(meshGuid, "Models/OldGone.mesh");
            Require(res.Kind == AssetReferenceResolutionKind.ResolvedByGuid && res.ResolvedPath == movedMeshRel,
                $"expected ResolvedByGuid -> {movedMeshRel}, got {res.Kind} ({res.ResolvedPath})");

            // 6.2 SceneCodec.ResolveAssetReferences rebinds stale MeshPath to moved product in memory (disk untouched).
            var scene = SceneModel.Create("SparseScene");
            var ent = scene.AddEntity("Hero");
            ent.MeshRenderer = new MeshRenderer
            {
                ShaderPath = "Shaders/Basic",
                MeshPath = "Models/OldGone.mesh",
                MeshGuid = meshGuid,
            };
            string sceneFull = Path.Combine(dstRoot, "Scenes", "Main.scene");
            byte[] rawSceneBytes = SceneCodec.Encode(scene);
            File.WriteAllBytes(sceneFull, rawSceneBytes);

            var diags = SceneCodec.ResolveAssetReferences(scene, dstRoot);
            Require(diags.Count == 0, "scene GUID resolution must succeed cleanly, got: " + string.Join("; ", diags.Select(d => d.Diagnostic)));
            Require(ent.MeshRenderer.MeshPath == movedMeshRel,
                $"SceneCodec.ResolveAssetReferences must update MeshPath to {movedMeshRel}, got {ent.MeshRenderer.MeshPath}");
            Require(File.ReadAllBytes(sceneFull).SequenceEqual(rawSceneBytes),
                "SceneCodec.ResolveAssetReferences must not silently rewrite disk .scene");

            // 6.3 EnsureIdentity reuses manifest assetGuid when creating .meta later (no second conflicting GUID G2!).
            Directory.CreateDirectory(Path.Combine(srcRoot, "Models", "Moved"));
            string objFull = Path.Combine(srcRoot, "Models", "Moved", "Hero.obj");
            File.WriteAllText(objFull, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
            string ensuredGuid = AssetIdentityIndex.EnsureIdentity(srcRoot, "Models/Moved/Hero.obj");
            Require(string.Equals(ensuredGuid, meshGuid, StringComparison.OrdinalIgnoreCase),
                $"EnsureIdentity must reuse manifest GUID {meshGuid}, got {ensuredGuid}");

            // Same GUID in .meta + AssetArtifacts.json => legal 1:1 logical merge (zero duplicates!).
            var mergedIdx = AssetIdentityIndex.BuildForProject(proj);
            Require(mergedIdx.DuplicateGuids.Count == 0 && mergedIdx.MalformedMetas.Count == 0,
                $"1:1 .meta + manifest merge must have zero errors (dups={mergedIdx.DuplicateGuids.Count}, malformed={mergedIdx.MalformedMetas.Count})");

            // 6.4 Conflicting GUID in .meta vs AssetArtifacts.json => explicit E_ARTIFACT_GUID_MISMATCH conflict.
            string conflictingGuid = Guid.NewGuid().ToString("D");
            AssetMeta.WriteSidecarMeta(objFull, conflictingGuid);
            var conflictIdx = AssetIdentityIndex.BuildForProject(proj);
            Require(conflictIdx.MalformedMetas.Any(m => m.Reason.Contains(AssetArtifactErrorCodes.GuidMismatch, StringComparison.Ordinal)),
                "GUID mismatch must be reported with E_ARTIFACT_GUID_MISMATCH");
            var conflictRes = conflictIdx.ResolveRuntimeAsset(meshGuid, "Models/OldGone.mesh");
            Require(conflictRes.Kind == AssetReferenceResolutionKind.Conflict,
                $"conflicting GUID must resolve to Conflict, got {conflictRes.Kind}");

            // 6.5 Sourceless .mesh add-mesh (MeshGuid + Undo/Redo + Save + Reopen + GUID rebind across move)
            //     AND AssetRef<Texture2D> sourceless GUID resolution (Task 6.1).
            string sparseProj = NewTempDir("cascaded-asset06-addmesh");
            try
            {
                string sparseAssets = Path.Combine(sparseProj, "CAAssets");
                Directory.CreateDirectory(Path.Combine(sparseAssets, "Models"));
                Directory.CreateDirectory(Path.Combine(sparseAssets, "Textures", "Moved"));
                Directory.CreateDirectory(Path.Combine(sparseAssets, "Scenes"));

                var triMesh = new Mesh
                {
                    VertexCount = 3,
                    IndexCount = 3,
                    VertexData = new byte[3 * (int)Mesh.VertexStride],
                    IndexData = new byte[3 * 4],
                };
                System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(triMesh.IndexData.AsSpan(0), 0);
                System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(triMesh.IndexData.AsSpan(4), 1);
                System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(triMesh.IndexData.AsSpan(8), 2);
                byte[] camhBytes = triMesh.Serialize();
                string crateRel = "Models/Crate.mesh";
                string crateFull = Path.Combine(sparseAssets, "Models", "Crate.mesh");
                File.WriteAllBytes(crateFull, camhBytes);
                string crateGuid = Guid.NewGuid().ToString("D");

                var texObj = new Texture2D { Width = 1, Height = 1, Pixels = new byte[] { 255, 128, 0, 255 } };
                byte[] catxBytes = texObj.Serialize();
                string texRel = "Textures/Moved/Icon.tex";
                string texFull = Path.Combine(sparseAssets, "Textures", "Moved", "Icon.tex");
                File.WriteAllBytes(texFull, catxBytes);
                string texGuid = Guid.NewGuid().ToString("D");

                var crateEntry = AssetArtifactEntry.Create(crateGuid, crateRel, "Models/Crate.obj", "builtin.obj", 1, "any",
                    Sha256Hex(Encoding.UTF8.GetBytes("src-crate")), string.Empty, Sha256Hex(camhBytes), camhBytes.Length);
                var texEntry = AssetArtifactEntry.Create(texGuid, texRel, "Textures/Moved/Icon.png", "builtin.png", 1, "any",
                    Sha256Hex(Encoding.UTF8.GetBytes("src-tex")), string.Empty, Sha256Hex(catxBytes), catxBytes.Length);
                new AssetArtifactManifest(new[] { crateEntry, texEntry }).Save(sparseProj);

                // Sourceless AssetRef<Texture2D> dual-write JSON + GUID resolution across moved .tex.
                var texRef = AssetRef<Texture2D>.FromKeyAndGuid("Textures/OldGone.tex", texGuid);
                using (var ms = new MemoryStream())
                {
                    using (var jw = new System.Text.Json.Utf8JsonWriter(ms))
                        texRef.WriteJson(jw);
                    var jr = new System.Text.Json.Utf8JsonReader(ms.ToArray());
                    Require(jr.Read(), "AssetRef JSON read");
                    var decodedRef = AssetRef<Texture2D>.FromJson(ref jr);
                    Require(decodedRef.Guid == texGuid && decodedRef.Key == "Textures/OldGone.tex", "AssetRef round-trip");
                    var sparseTexRes = AssetIdentityIndex.BuildForProject(sparseProj).ResolveRuntimeAsset(decodedRef.Guid, decodedRef.Key);
                    Require(sparseTexRes.Kind == AssetReferenceResolutionKind.ResolvedByGuid && sparseTexRes.ResolvedPath == texRel,
                        $"AssetRef sourceless GUID resolution failed: {sparseTexRes}");
                    var parsedTex = Texture2D.Parse(File.ReadAllBytes(Path.Combine(sparseAssets, sparseTexRes.ResolvedPath.Replace('/', Path.DirectorySeparatorChar))), sparseTexRes.ResolvedPath);
                    Require(parsedTex.Width == 1 && parsedTex.Height == 1 && parsedTex.Pixels.Length == 4, "parsed sourceless .tex payload");
                }

                // Sourceless .mesh add-mesh -> MeshGuid populated -> Undo -> Redo -> Save -> Reopen -> Resolve after move.
                string prevAsm = Environment.GetEnvironmentVariable("CASCADED_GAME_ASSEMBLY");
                string prevEd = Environment.GetEnvironmentVariable("CASCADED_EDITOR");
                try
                {
                    Environment.SetEnvironmentVariable("CASCADED_EDITOR", "1");
                    Environment.SetEnvironmentVariable("CASCADED_GAME_ASSEMBLY", typeof(RecordingScript).Assembly.Location);
                    Require(Scripting.Managed.GameAssembly.Load(out string loadReason), "GameAssembly.Load failed: " + loadReason);
                    var doc = new EditorSceneDocument(SceneModel.Create("SparseAddMesh"));
                    string applyMsg = doc.Apply(doc.Generation, "add-mesh", sparseAssets, crateRel);
                    Require(applyMsg.Contains("网格"), "add-mesh reply mismatch: " + applyMsg);
                    Require(doc.Instance.Entities.Count == 1, "add-mesh must create 1 entity");
                    var addedMesh = doc.Instance.Entities[0].MeshRenderer;
                    Require(addedMesh != null && addedMesh.MeshPath == crateRel && addedMesh.MeshGuid == crateGuid,
                        $"sourceless add-mesh must populate MeshPath and MeshGuid ({crateGuid}), got path={addedMesh?.MeshPath}, guid={addedMesh?.MeshGuid}");
                    Require(doc.Undo() && doc.Instance.Entities.Count == 0, "Undo after add-mesh must remove entity");
                    Require(doc.Redo() && doc.Instance.Entities.Count == 1 && doc.Instance.Entities[0].MeshRenderer?.MeshGuid == crateGuid,
                        "Redo after add-mesh must restore entity with MeshGuid");

                    string savedScenePath = Path.Combine(sparseAssets, "Scenes", "SparseAddMesh.scene");
                    File.WriteAllBytes(savedScenePath, SceneCodec.Encode(doc.Instance));
                    var reopened = SceneCodec.Load(savedScenePath);
                    Require(reopened.Entities.Count == 1 && reopened.Entities[0].MeshRenderer?.MeshGuid == crateGuid &&
                            reopened.Entities[0].MeshRenderer?.MeshPath == crateRel,
                        "reopened scene must retain sourceless MeshGuid + MeshPath");

                    // Relocate .mesh in sparse project & update manifest => ResolveAssetReferences rebinds cleanly!
                    Directory.CreateDirectory(Path.Combine(sparseAssets, "Models", "Relocated"));
                    string movedCrateRel = "Models/Relocated/Crate.mesh";
                    File.Move(crateFull, Path.Combine(sparseAssets, "Models", "Relocated", "Crate.mesh"));
                    var movedCrateEntry = AssetArtifactEntry.Create(crateGuid, movedCrateRel, "Models/Relocated/Crate.obj", "builtin.obj", 1, "any",
                        Sha256Hex(Encoding.UTF8.GetBytes("src-crate")), string.Empty, Sha256Hex(camhBytes), camhBytes.Length);
                    new AssetArtifactManifest(new[] { movedCrateEntry, texEntry }).Save(sparseProj);
                    var rebindDiags = SceneCodec.ResolveAssetReferences(reopened, sparseAssets);
                    Require(rebindDiags.Count == 0 && reopened.Entities[0].MeshRenderer?.MeshPath == movedCrateRel,
                        "reopened sourceless scene must rebind moved .mesh via MeshGuid");
                }
                finally
                {
                    Scripting.Managed.GameAssembly.Shutdown();
                    Environment.SetEnvironmentVariable("CASCADED_GAME_ASSEMBLY", prevAsm);
                    Environment.SetEnvironmentVariable("CASCADED_EDITOR", prevEd);
                }
            }
            finally
            {
                SafeDelete(sparseProj);
            }
        }
        finally
        {
            SafeDelete(proj);
        }
    }

    // ------------------------------------------------------------------
    // 7. EditorAssetReimporter state machine (hydration, hand-edit guard,
    //    DDC read-through, version/platform invalidation, non-deterministic,
    //    I2 live delete + manifest prune anti-resurrection, Play abort,
    //    fullRescan sparse safety, script generation cancel)
    // ------------------------------------------------------------------
    private sealed class CountingReimporter : ISourceAssetReimporter
    {
        public string ImporterId { get; }
        public IReadOnlyList<string> SourceExtensions { get; }
        public string ProductExtension => ".res";
        public int ImporterVersion { get; set; }
        public string TargetPlatform { get; set; }
        public bool IsDeterministicForSharedCache { get; set; }
        public int ImportCalls;
        public byte[] OutputBytes { get; set; }
        public Action<AssetReimportContext, CancellationToken> OnImport { get; set; }

        public CountingReimporter(string id, string ext, int version = 1, string platform = "any", bool deterministic = true)
        {
            ImporterId = id;
            SourceExtensions = new[] { ext };
            ImporterVersion = version;
            TargetPlatform = platform;
            IsDeterministicForSharedCache = deterministic;
        }

        public string GetProductRelativePath(string relativeSourcePath) =>
            Path.ChangeExtension(relativeSourcePath, ProductExtension).Replace('\\', '/');

        public void Import(AssetReimportContext context, CancellationToken ct)
        {
            OnImport?.Invoke(context, ct);
            ct.ThrowIfCancellationRequested();
            Interlocked.Increment(ref ImportCalls);
            byte[] payload = OutputBytes ?? Encoding.UTF8.GetBytes($"v{ImporterVersion}|{TargetPlatform}|" + File.ReadAllText(context.SourceFullPath));
            Directory.CreateDirectory(Path.GetDirectoryName(context.ProductFullPath));
            File.WriteAllBytes(context.ProductFullPath, payload);
        }
    }

    private static void PumpUntil(EditorAssetReimporter reimporter, Func<bool> done, bool playBusy = false, int timeoutMs = 4000)
    {
        var sw = Stopwatch.StartNew();
        while (sw.ElapsedMilliseconds < timeoutMs)
        {
            reimporter.FlushMainThread(playBusy: playBusy);
            if (done()) return;
            Thread.Sleep(25);
        }
        reimporter.FlushMainThread(playBusy: playBusy);
    }

    private static void RunReimporterStateMachineTests()
    {
        string proj = NewTempDir("cascaded-asset06-reimporter");
        string ddcDir = NewTempDir("cascaded-asset06-reimporter-ddc");
        string extTag = ".z06test";
        string impId = "test.asset06.counting";
        var counting = new CountingReimporter(impId, extTag);
        try
        {
            AssetTypeCapabilities.RegisterReimporter(counting);

            string srcRoot = Path.Combine(proj, "CAResources");
            string dstRoot = Path.Combine(proj, "CAAssets");
            Directory.CreateDirectory(dstRoot);
            using var sharedCache = new FileSystemArtifactCache(ddcDir, readOnly: false, backendId: "test-ddc");

            // 7.1 Startup auto-hydration in sourceless sparse project (must NOT create CAResources/ and must protect hand-edits).
            byte[] hydratedPayload = Encoding.UTF8.GetBytes("hydrated-texture-bytes");
            string hydratedSha = Sha256Hex(hydratedPayload);
            string hydratedGuid = Guid.NewGuid().ToString("D");
            string hydratedRel = "Textures/Hydrated.tex";
            var hydratedEntry = AssetArtifactEntry.Create(
                hydratedGuid, hydratedRel, "Textures/Hydrated.png", "builtin.png", 1, "any",
                Sha256Hex(Encoding.UTF8.GetBytes("src-png")), string.Empty, hydratedSha, hydratedPayload.Length);

            byte[] handEditOriginal = Encoding.UTF8.GetBytes("original-cached-bytes");
            string handEditSha = Sha256Hex(handEditOriginal);
            string handEditGuid = Guid.NewGuid().ToString("D");
            string handEditRel = "Textures/HandEdited.tex";
            var handEditEntry = AssetArtifactEntry.Create(
                handEditGuid, handEditRel, "Textures/HandEdited.png", "builtin.png", 1, "any",
                Sha256Hex(Encoding.UTF8.GetBytes("src-png-2")), string.Empty, handEditSha, handEditOriginal.Length);

            new AssetArtifactManifest(new[] { hydratedEntry, handEditEntry }).Save(proj);

            // Seed both objects into DDC.
            string tmpSeed1 = Path.Combine(proj, "seed1.bin");
            string tmpSeed2 = Path.Combine(proj, "seed2.bin");
            File.WriteAllBytes(tmpSeed1, hydratedPayload);
            File.WriteAllBytes(tmpSeed2, handEditOriginal);
            Require(sharedCache.TryPutFromFile(new ArtifactCacheKey("any", hydratedGuid, hydratedEntry.ImportHash), tmpSeed1, hydratedSha, CancellationToken.None, out _), "seed1 put");
            Require(sharedCache.TryPutFromFile(new ArtifactCacheKey("any", handEditGuid, handEditEntry.ImportHash), tmpSeed2, handEditSha, CancellationToken.None, out _), "seed2 put");
            File.Delete(tmpSeed1);
            File.Delete(tmpSeed2);

            // Pre-populate HandEdited.tex with custom hand-edited bytes.
            string handEditFull = Path.Combine(dstRoot, "Textures", "HandEdited.tex");
            Directory.CreateDirectory(Path.GetDirectoryName(handEditFull));
            byte[] customLocal = Encoding.UTF8.GetBytes("HAND-EDITED-DO-NOT-CLOBBER");
            File.WriteAllBytes(handEditFull, customLocal);

            using (var sparseReimporter = new EditorAssetReimporter(
                       srcRoot, dstRoot, debounceMsOverride: 25, projectRootOverride: proj,
                       manifestWritableOverride: true, cacheBackendOverride: sharedCache, pushToCacheOverride: false))
            {
                string hydratedFull = Path.Combine(dstRoot, "Textures", "Hydrated.tex");
                PumpUntil(sparseReimporter, () => File.Exists(hydratedFull) && !sparseReimporter.HasPendingWork);
                Require(!Directory.Exists(srcRoot), "sourceless EditorAssetReimporter must NEVER create empty CAResources/");
                Require(File.Exists(hydratedFull) && File.ReadAllBytes(hydratedFull).SequenceEqual(hydratedPayload),
                    "startup hydration must restore missing artifact from DDC");
                Require(sparseReimporter.HydratedCount >= 1, "HydratedCount must be >= 1");
                Require(File.ReadAllBytes(handEditFull).SequenceEqual(customLocal),
                    "startup hydration must NOT overwrite hand-edited product without force");

                // 7.2 fullRescan on sparse project must NEVER delete tracked products!
                sparseReimporter.RequestFullRescan();
                PumpUntil(sparseReimporter, () => !sparseReimporter.HasPendingWork);
                Require(File.Exists(hydratedFull), "fullRescan must NEVER delete sparse sourceless product");
            }

            // 7.3 With-source DDC read-through skips local importer + version/platform invalidation + I2 live delete manifest prune.
            Directory.CreateDirectory(Path.Combine(srcRoot, "Custom"));
            string srcFile = Path.Combine(srcRoot, "Custom", "Alpha" + extTag);
            string prodFile = Path.Combine(dstRoot, "Custom", "Alpha.res");
            File.WriteAllText(srcFile, "hello-world");

            // First import populates manifest + DDC.
            using (var reimp1 = new EditorAssetReimporter(
                       srcRoot, dstRoot, debounceMsOverride: 25, projectRootOverride: proj,
                       manifestWritableOverride: true, cacheBackendOverride: sharedCache, pushToCacheOverride: true))
            {
                reimp1.RequestFullRescan();
                PumpUntil(reimp1, () => File.Exists(prodFile) && !reimp1.HasPendingWork);
                Require(counting.ImportCalls == 1, $"initial import should call importer once, got {counting.ImportCalls}");
                var m1 = AssetArtifactManifest.Load(proj);
                Require(m1.FindByProductPath("Custom/Alpha.res") != null, "manifest must record newly imported Custom/Alpha.res");
            }

            // Delete local product + local incremental cache, keep source + manifest + DDC => read-through hit skips local Import()!
            File.Delete(prodFile);
            string incCache = Path.Combine(proj, ".cascaded", "asset-import-cache.json");
            if (File.Exists(incCache)) File.Delete(incCache);
            using (var reimp2 = new EditorAssetReimporter(
                       srcRoot, dstRoot, debounceMsOverride: 25, projectRootOverride: proj,
                       manifestWritableOverride: true, cacheBackendOverride: sharedCache, pushToCacheOverride: true))
            {
                reimp2.RequestFullRescan();
                PumpUntil(reimp2, () => File.Exists(prodFile) && !reimp2.HasPendingWork);
                Require(counting.ImportCalls == 1, $"DDC read-through must skip local Import(), calls={counting.ImportCalls}");
                Require(reimp2.CacheHitCount >= 1, "CacheHitCount must increment on read-through");

                // 7.4 ImporterVersion bump & TargetPlatform switch invalidate cache and force local reimport.
                counting.ImporterVersion = 2;
                reimp2.RequestFullRescan();
                PumpUntil(reimp2, () => counting.ImportCalls == 2 && !reimp2.HasPendingWork);
                Require(counting.ImportCalls == 2, "ImporterVersion bump must invalidate cache and reimport");

                counting.TargetPlatform = "win64";
                reimp2.RequestFullRescan();
                PumpUntil(reimp2, () => counting.ImportCalls == 3 && !reimp2.HasPendingWork);
                Require(counting.ImportCalls == 3, "TargetPlatform switch must invalidate cache and reimport");
                var mPlatform = AssetArtifactManifest.Load(proj);
                Require(mPlatform.FindByProductPath("Custom/Alpha.res")?.Platform == "win64",
                    "manifest must record updated TargetPlatform=win64 after platform switch");

                // 7.4b Directory rename (Directory.Move) preserves assetGuid and prunes old manifest entry!
                string dirA = Path.Combine(srcRoot, "DirMoveA");
                string dirB = Path.Combine(srcRoot, "DirMoveB");
                Directory.CreateDirectory(dirA);
                string dirSrcA = Path.Combine(dirA, "Hero" + extTag);
                File.WriteAllText(dirSrcA, "dir-move-payload");
                string dirProdA = Path.Combine(dstRoot, "DirMoveA", "Hero.res");
                string dirProdB = Path.Combine(dstRoot, "DirMoveB", "Hero.res");
                reimp2.RequestFullRescan();
                PumpUntil(reimp2, () => File.Exists(dirProdA) && !reimp2.HasPendingWork);
                string guidBeforeMove = AssetArtifactManifest.Load(proj).FindByProductPath("DirMoveA/Hero.res")?.AssetGuid;
                Require(!string.IsNullOrEmpty(guidBeforeMove), "DirMoveA/Hero.res must have manifest GUID before Directory.Move");
                Directory.Move(dirA, dirB);
                PumpUntil(reimp2, () => File.Exists(dirProdB) && !File.Exists(dirProdA) && !reimp2.HasPendingWork, timeoutMs: 5000);
                var mAfterDirMove = AssetArtifactManifest.Load(proj);
                Require(mAfterDirMove.FindByProductPath("DirMoveA/Hero.res") == null,
                    "Directory.Move must prune old DirMoveA/Hero.res entry from manifest");
                var movedEntry = mAfterDirMove.FindByProductPath("DirMoveB/Hero.res");
                Require(movedEntry != null && movedEntry.AssetGuid == guidBeforeMove,
                    $"Directory.Move must preserve assetGuid ({guidBeforeMove}), got {movedEntry?.AssetGuid}");

                // 7.5 Play-deferred deletion abort: delete during Play, restore before Play ends => product survives!
                File.Delete(srcFile);
                Thread.Sleep(120);
                reimp2.FlushMainThread(playBusy: true);
                File.WriteAllText(srcFile, "hello-world");
                PumpUntil(reimp2, () => !reimp2.HasPendingWork, playBusy: false);
                Require(File.Exists(prodFile), "restoring source before Play ends must abort mirror delete");

                // 7.6 Live I2 deletion removes product AND prunes AssetArtifacts.json so restart never resurrects!
                File.Delete(srcFile);
                PumpUntil(reimp2, () => !File.Exists(prodFile) && !reimp2.HasPendingWork, playBusy: false);
                Require(!File.Exists(prodFile), "live Watcher.Deleted must remove unmodified mirror product");
                var mAfterDelete = AssetArtifactManifest.Load(proj);
                Require(mAfterDelete.FindByProductPath("Custom/Alpha.res") == null,
                    "I2 live deletion must remove entry from writable AssetArtifacts.json to prevent resurrection");

                // 7.7 Real in-flight CancelGenerationAndWait stress test: block worker inside Import, then cancel!
                string cancelSrc = Path.Combine(srcRoot, "Custom", "InFlightCancel" + extTag);
                File.WriteAllText(cancelSrc, "cancel-me");
                using var enteredImport = new ManualResetEventSlim(false);
                bool sawCancellation = false;
                counting.OnImport = (ctx, ct) =>
                {
                    if (ctx.SourceFullPath.EndsWith("InFlightCancel" + extTag, StringComparison.OrdinalIgnoreCase))
                    {
                        enteredImport.Set();
                        try { WaitHandle.WaitAny(new[] { ct.WaitHandle }, 5000); }
                        catch (Exception) { }
                        if (ct.IsCancellationRequested) sawCancellation = true;
                        ct.ThrowIfCancellationRequested();
                    }
                };
                try
                {
                    reimp2.RequestReimportSource("Custom/InFlightCancel" + extTag);
                    var swCancel = Stopwatch.StartNew();
                    while (!enteredImport.IsSet && swCancel.ElapsedMilliseconds < 4000)
                    {
                        reimp2.FlushMainThread(playBusy: false);
                        Thread.Sleep(20);
                    }
                    Require(enteredImport.IsSet, "in-flight import worker never started");
                    reimp2.CancelGenerationAndWait();
                    Require(sawCancellation, "CancelGenerationAndWait must cancel active in-flight import worker via CancellationToken");
                }
                finally
                {
                    counting.OnImport = null;
                }
            }

            // Restarting EditorAssetReimporter must NOT resurrect the deleted Alpha.res!
            using (var reimp3 = new EditorAssetReimporter(
                       srcRoot, dstRoot, debounceMsOverride: 25, projectRootOverride: proj,
                       manifestWritableOverride: true, cacheBackendOverride: sharedCache, pushToCacheOverride: false))
            {
                PumpUntil(reimp3, () => !reimp3.HasPendingWork);
                Require(!File.Exists(prodFile), "restarting editor must NOT resurrect I2-deleted artifact");
            }

            // 7.8 Non-deterministic importer (IsDeterministicForSharedCache = false) never pushes to DDC.
            counting.IsDeterministicForSharedCache = false;
            string nonDetSrc = Path.Combine(srcRoot, "Custom", "NonDet" + extTag);
            string nonDetProd = Path.Combine(dstRoot, "Custom", "NonDet.res");
            File.WriteAllText(nonDetSrc, "nondet");
            using (var reimpNd = new EditorAssetReimporter(
                       srcRoot, dstRoot, debounceMsOverride: 25, projectRootOverride: proj,
                       manifestWritableOverride: true, cacheBackendOverride: sharedCache, pushToCacheOverride: true))
            {
                reimpNd.RequestFullRescan();
                PumpUntil(reimpNd, () => File.Exists(nonDetProd) && !reimpNd.HasPendingWork);
                Require(reimpNd.CachePushCount == 0, "IsDeterministicForSharedCache=false must NEVER push to DDC");
            }
        }
        finally
        {
            AssetTypeCapabilities.UnregisterReimporter(impId);
            SafeDelete(proj);
            SafeDelete(ddcDir);
        }
    }

    // ------------------------------------------------------------------
    // 8. Backend read-only guards, native authoring, protocol actions,
    //    ArtifactDisplayProvider details, and ProjectManagerStore sparse check
    // ------------------------------------------------------------------
    private static void RunReadOnlyAuthoringAndProtocolTests()
    {
        string proj = NewTempDir("cascaded-asset06-ro");
        try
        {
            string dstRoot = Path.Combine(proj, "CAAssets");
            Directory.CreateDirectory(Path.Combine(dstRoot, "Textures", "Sub"));
            Directory.CreateDirectory(Path.Combine(dstRoot, "Scenes"));

            // Empty/partial dirs rejected by ProjectManagerStore, sparse with manifest accepted.
            Require(!ProjectManagerStore.IsValidProjectDirectory(proj), "CAAssets-only dir without manifest must be rejected");

            byte[] texBytes = Encoding.UTF8.GetBytes("CATX-ro-bytes");
            string texSha = Sha256Hex(texBytes);
            string texGuid = Guid.NewGuid().ToString("D");
            string texRel = "Textures/Sub/Locked.tex";
            string texFull = Path.Combine(dstRoot, "Textures", "Sub", "Locked.tex");
            File.WriteAllBytes(texFull, texBytes);

            string missingRel = "Textures/Missing.tex";
            var e1 = AssetArtifactEntry.Create(texGuid, texRel, "Textures/Sub/Locked.png", "builtin.png", 1, "any",
                Sha256Hex(Encoding.UTF8.GetBytes("s1")), string.Empty, texSha, texBytes.Length);
            var e2 = AssetArtifactEntry.Create(Guid.NewGuid().ToString("D"), missingRel, "Textures/Missing.png", "builtin.png", 1, "any",
                Sha256Hex(Encoding.UTF8.GetBytes("s2")), string.Empty, Sha256Hex(Encoding.UTF8.GetBytes("m2")), 12);
            new AssetArtifactManifest(new[] { e1, e2 }).Save(proj);

            Require(ProjectManagerStore.IsValidProjectDirectory(proj), "sparse project with CAAssets + AssetArtifacts.json must be valid");

            // 8.1 Backend AssetAuthoring blocks delete/rename/move on sourceless product AND ancestor directories!
            static void ExpectBlocked(Action act, string label)
            {
                bool threw = false;
                try { act(); }
                catch (InvalidOperationException ex)
                {
                    threw = ex.Message.Contains("CAResources/", StringComparison.Ordinal);
                }
                Require(threw, label + " must throw InvalidOperationException with CAResources/ guidance");
            }

            ExpectBlocked(() => AssetDatabase.DeleteEntry(dstRoot, texRel), "delete sourceless product");
            ExpectBlocked(() => AssetDatabase.RenameEntry(dstRoot, texRel, "Renamed.tex"), "rename sourceless product");
            ExpectBlocked(() => AssetDatabase.MoveEntry(dstRoot, texRel, "Scenes"), "move sourceless product");
            ExpectBlocked(() => AssetDatabase.DeleteEntry(dstRoot, "Textures"), "delete ancestor dir of sourceless product");
            ExpectBlocked(() => AssetDatabase.RenameEntry(dstRoot, "Textures/Sub", "SubRenamed"), "rename ancestor dir of sourceless product");
            ExpectBlocked(() => AssetDatabase.MoveEntry(dstRoot, "Textures/Sub", "Scenes"), "move ancestor dir of sourceless product");
            Require(File.Exists(texFull), "blocked authoring actions must leave sourceless product intact");

            // Native scene authoring in same sparse project works normally!
            var sceneCreator = AssetTypeCapabilities.Find("builtin.scene", out _);
            Require(sceneCreator != null, "builtin.scene creator missing");
            string createdScene = AssetDatabase.CreateWithCreator(dstRoot, "Scenes", "SparseNew", sceneCreator);
            Require(createdScene == "Scenes/SparseNew.scene" && File.Exists(Path.Combine(dstRoot, "Scenes", "SparseNew.scene")),
                "native .scene authoring must succeed in sparse project");

            // 8.2 ArtifactDisplayProvider details: product-only, product-missing (legal exists=false), unregistered => null.
            var dPresent = ArtifactDisplayProvider.Shared.DescribeDetails(new AssetDetailsContext
            {
                Path = texRel, Kind = EditorProtocol.AssetKindTextureArtifact,
                ContentRoot = dstRoot, ProjectRoot = proj, AssetRoot = dstRoot,
            });
            Require(dPresent != null && dPresent.Exists && dPresent.SourceState == "product-only" &&
                    dPresent.AssetGuid == texGuid && !string.IsNullOrEmpty(dPresent.ReadOnlyHint),
                "product-only details mismatch");

            var dMissing = ArtifactDisplayProvider.Shared.DescribeDetails(new AssetDetailsContext
            {
                Path = missingRel, Kind = EditorProtocol.AssetKindTextureArtifact,
                ContentRoot = dstRoot, ProjectRoot = proj, AssetRoot = dstRoot,
            });
            Require(dMissing != null && !dMissing.Exists && dMissing.SourceState == "product-missing" && dMissing.ProductExists == false,
                "product-missing details mismatch");

            var dUnregistered = ArtifactDisplayProvider.Shared.DescribeDetails(new AssetDetailsContext
            {
                Path = "Textures/NeverRegistered.tex", Kind = EditorProtocol.AssetKindTextureArtifact,
                ContentRoot = dstRoot, ProjectRoot = proj, AssetRoot = dstRoot,
            });
            Require(dUnregistered == null, "unregistered missing artifact path must return null (E_ASSET_DETAILS)");

            // 8.3 Protocol TryParse for reimport-artifact & sync-artifact.
            Require(EditorProtocol.TryParse(
                "{\"type\":\"command\",\"requestId\":91,\"command\":\"asset-authoring\",\"args\":{\"action\":\"reimport-artifact\",\"path\":\"Textures/Sub/Locked.tex\"}}",
                out var in1, out _, out _, out _) && in1.Command.AssetAction == "reimport-artifact",
                "reimport-artifact parse failed");
            Require(EditorProtocol.TryParse(
                "{\"type\":\"command\",\"requestId\":92,\"command\":\"asset-authoring\",\"args\":{\"action\":\"sync-artifact\",\"path\":\"Textures/Missing.tex\",\"force\":true}}",
                out var in2, out _, out _, out _) && in2.Command.AssetAction == "sync-artifact" && in2.Command.Force,
                "sync-artifact parse failed");
            Require(!EditorProtocol.TryParse(
                "{\"type\":\"command\",\"requestId\":93,\"command\":\"asset-authoring\",\"args\":{\"action\":\"sync-artifact\",\"path\":\"Textures/Missing.tex\",\"force\":\"yes\"}}",
                out _, out _, out string badCode, out _) && badCode == EditorProtocol.ErrorBadMessage,
                "sync-artifact non-bool force must fail with E_BAD_MESSAGE");

            // 8.4 ExecuteReimportArtifact rejects sourceless product without touching disk & rejects during Play.
            ExpectBlocked(() => Scripting.Managed.Editor.AssetAuthoring.ExecuteReimportArtifact(
                texRel, dstRoot, Path.Combine(proj, "CAResources"), playBusyOverride: false),
                "reimport-artifact on sourceless product");
            bool playRejected = false;
            try
            {
                Scripting.Managed.Editor.AssetAuthoring.ExecuteSyncArtifact(
                    missingRel, false, dstRoot, Path.Combine(proj, "CAResources"), playBusyOverride: true);
            }
            catch (InvalidOperationException) { playRejected = true; }
            Require(playRejected, "sync-artifact during Play must be rejected");

            // 8.5 Partial sparse mirror guard: CAResources/Textures exists, CAAssets/Textures/Sub/Locked.tex is sourceless =>
            //     DeleteEntry / RenameEntry / MoveEntry on CAResources with resourceRoot=CAAssets MUST be blocked!
            string partialSrcRoot = Path.Combine(proj, "CAResources");
            Directory.CreateDirectory(Path.Combine(partialSrcRoot, "Textures", "Sub"));
            Directory.CreateDirectory(Path.Combine(partialSrcRoot, "Other"));
            File.WriteAllText(Path.Combine(partialSrcRoot, "Textures", "Sub", "Unrelated.txt"), "note");
            ExpectBlocked(() => AssetDatabase.DeleteEntry(partialSrcRoot, "Textures", resourceRoot: dstRoot),
                "partial sparse delete CAResources/Textures mirroring sourceless CAAssets/Textures/Sub/Locked.tex");
            ExpectBlocked(() => AssetDatabase.RenameEntry(partialSrcRoot, "Textures/Sub", "SubMoved", resourceRoot: dstRoot),
                "partial sparse rename CAResources/Textures/Sub mirroring sourceless CAAssets/Textures/Sub/Locked.tex");
            ExpectBlocked(() => AssetDatabase.MoveEntry(partialSrcRoot, "Textures/Sub", "Other", resourceRoot: dstRoot),
                "partial sparse move CAResources/Textures/Sub mirroring sourceless CAAssets/Textures/Sub/Locked.tex");
            Require(File.Exists(texFull), "partial sparse blocked operations must preserve sourceless product");

            // 8.6 CompositeArtifactCache unwrapping in ArtifactDisplayProvider.ProbeCacheStatus (L1 hit/miss with HTTP L2)
            //     AND positive ExecuteSyncArtifact (product-missing -> product-only) + positive ExecuteReimportArtifact!
            string ddcL1 = NewTempDir("cascaded-asset06-ro-l1");
            string extPos = ".z06pos";
            string impPosId = "test.asset06.pos";
            var posImporter = new CountingReimporter(impPosId, extPos);
            AssetTypeCapabilities.RegisterReimporter(posImporter);
            try
            {
                using var l1 = new FileSystemArtifactCache(ddcL1, readOnly: false, backendId: "l1");
                using var dummyHttpL2 = new HttpArtifactCache("http://127.0.0.1:1", readOnly: true, requestTimeout: TimeSpan.FromMilliseconds(200));
                using var composite = new CompositeArtifactCache(l1, dummyHttpL2);

                byte[] missingPayload = Encoding.UTF8.GetBytes("hydrated-via-sync-artifact");
                string missingSha = Sha256Hex(missingPayload);
                var syncEntry = AssetArtifactEntry.Create(e2.AssetGuid, missingRel, "Textures/Missing.png", "builtin.png", 1, "any",
                    Sha256Hex(Encoding.UTF8.GetBytes("s2")), string.Empty, missingSha, missingPayload.Length);
                new AssetArtifactManifest(new[] { e1, syncEntry }).Save(proj);

                // Before seeding L1: CompositeArtifactCache must report "miss" (NOT "unknown")!
                var detailsMiss = ArtifactDisplayProvider.Shared.DescribeDetails(new AssetDetailsContext
                {
                    Path = missingRel, Kind = EditorProtocol.AssetKindTextureArtifact,
                    ContentRoot = dstRoot, ProjectRoot = proj, AssetRoot = dstRoot,
                    ArtifactCacheBackend = composite,
                });
                Require(detailsMiss != null && detailsMiss.CacheStatus == "miss",
                    $"CompositeArtifactCache unseeded L1 must report cacheStatus='miss', got '{detailsMiss?.CacheStatus}'");

                // Seed L1 => CompositeArtifactCache reports "hit" without probing HTTP L2!
                string seedTmp = Path.Combine(proj, "sync-seed.bin");
                File.WriteAllBytes(seedTmp, missingPayload);
                Require(l1.TryPutFromFile(new ArtifactCacheKey("any", syncEntry.AssetGuid, syncEntry.ImportHash),
                    seedTmp, missingSha, CancellationToken.None, out _), "seed L1 for ExecuteSyncArtifact");
                File.Delete(seedTmp);

                var detailsHit = ArtifactDisplayProvider.Shared.DescribeDetails(new AssetDetailsContext
                {
                    Path = missingRel, Kind = EditorProtocol.AssetKindTextureArtifact,
                    ContentRoot = dstRoot, ProjectRoot = proj, AssetRoot = dstRoot,
                    ArtifactCacheBackend = composite,
                });
                Require(detailsHit != null && detailsHit.CacheStatus == "hit",
                    $"CompositeArtifactCache seeded L1 must report cacheStatus='hit', got '{detailsHit?.CacheStatus}'");

                // Positive ExecuteSyncArtifact hydrates product-missing -> product-only!
                string hydratedMissingFull = Path.Combine(dstRoot, "Textures", "Missing.tex");
                using var actionReimp = new EditorAssetReimporter(
                    partialSrcRoot, dstRoot, debounceMsOverride: 25, projectRootOverride: proj,
                    manifestWritableOverride: true, cacheBackendOverride: l1, pushToCacheOverride: false);
                var syncReply = Scripting.Managed.Editor.AssetAuthoring.ExecuteSyncArtifact(
                    missingRel, force: false, dstRoot, partialSrcRoot, reimporterOverride: actionReimp, playBusyOverride: false);
                Require(syncReply != null, "ExecuteSyncArtifact returned null");
                PumpUntil(actionReimp, () => File.Exists(hydratedMissingFull) && !actionReimp.HasPendingWork);
                Require(File.Exists(hydratedMissingFull) && File.ReadAllBytes(hydratedMissingFull).SequenceEqual(missingPayload),
                    "positive ExecuteSyncArtifact must hydrate product-missing -> product-only");

                // Positive with-source ExecuteReimportArtifact reimports source and writes product!
                Directory.CreateDirectory(Path.Combine(partialSrcRoot, "Reimp"));
                string posSrcRel = "Reimp/Item" + extPos;
                string posSrcFull = Path.Combine(partialSrcRoot, "Reimp", "Item" + extPos);
                string posProdFull = Path.Combine(dstRoot, "Reimp", "Item.res");
                File.WriteAllText(posSrcFull, "reimport-v1");
                var reimpReply = Scripting.Managed.Editor.AssetAuthoring.ExecuteReimportArtifact(
                    posSrcRel, dstRoot, partialSrcRoot, reimporterOverride: actionReimp, playBusyOverride: false);
                Require(reimpReply != null, "ExecuteReimportArtifact returned null");
                PumpUntil(actionReimp, () => File.Exists(posProdFull) && posImporter.ImportCalls >= 1 && !actionReimp.HasPendingWork);
                Require(File.Exists(posProdFull) && posImporter.ImportCalls >= 1,
                    "positive ExecuteReimportArtifact must execute local reimport and produce output");
            }
            finally
            {
                AssetTypeCapabilities.UnregisterReimporter(impPosId);
                SafeDelete(ddcL1);
            }

            // 8.7 Corrupt AssetArtifacts.json must fail closed (refuse write instead of silently bypassing guard).
            File.WriteAllText(AssetArtifactManifest.PathFor(proj), "{ broken manifest json");
            bool corruptBlocked = false;
            try { AssetDatabase.DeleteEntry(dstRoot, texRel); }
            catch (InvalidOperationException ex) when (ex.Message.Contains("AssetArtifacts.json", StringComparison.Ordinal))
            {
                corruptBlocked = true;
            }
            Require(corruptBlocked, "corrupt AssetArtifacts.json must fail closed on write operations");
        }
        finally
        {
            SafeDelete(proj);
        }
    }
}
