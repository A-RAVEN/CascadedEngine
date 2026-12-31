using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using Scripting.Managed.Editor;

internal static class EditorPublishSettingsTests
{
    private static void Require(bool cond, string msg)
    {
        if (!cond) throw new InvalidOperationException("EditorPublishSettingsTests: " + msg);
    }

    private static void WriteUtf8(string path, string text)
    {
        string dir = Path.GetDirectoryName(path);
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        File.WriteAllText(path, text, new UTF8Encoding(false));
    }

    private static string ValueAfter(IReadOnlyList<string> args, string flag)
    {
        for (int i = 0; i + 1 < args.Count; ++i)
        {
            if (string.Equals(args[i], flag, StringComparison.Ordinal)) return args[i + 1];
        }
        return null;
    }

    private static bool TryCreateJunction(string linkPath, string targetPath)
    {
        if (Directory.Exists(linkPath)) return true;
        var psi = new ProcessStartInfo
        {
            FileName = "cmd.exe",
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            CreateNoWindow = true,
        };
        psi.ArgumentList.Add("/c");
        psi.ArgumentList.Add("mklink");
        psi.ArgumentList.Add("/J");
        psi.ArgumentList.Add(linkPath);
        psi.ArgumentList.Add(targetPath);
        using var proc = Process.Start(psi);
        if (proc == null) return false;
        proc.WaitForExit(10000);
        return proc.ExitCode == 0 && Directory.Exists(linkPath);
    }

    private static void RemoveJunction(string linkPath)
    {
        if (string.IsNullOrEmpty(linkPath) || !Directory.Exists(linkPath)) return;
        try
        {
            var psi = new ProcessStartInfo
            {
                FileName = "cmd.exe",
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true,
            };
            psi.ArgumentList.Add("/c");
            psi.ArgumentList.Add("rmdir");
            psi.ArgumentList.Add(linkPath);
            using var proc = Process.Start(psi);
            proc?.WaitForExit(10000);
        }
        catch (Exception)
        {
        }
    }

    private static string CreateProject(string scratch, string name)
    {
        string root = Path.Combine(scratch, name);
        WriteUtf8(Path.Combine(root, "CAAssets", "Scenes", "Main.scene"), "{\"formatVersion\":4,\"scene\":{\"entities\":[]}}\n");
        WriteUtf8(Path.Combine(root, "CAAssets", "Scenes", "Extra.scene"), "{\"formatVersion\":4,\"scene\":{\"entities\":[]}}\n");
        WriteUtf8(Path.Combine(root, "CAAssets", "UI", "Hud.rml"), "<rml></rml>\n");
        return root;
    }

    public static void Run()
    {
        string scratch = Path.Combine(Path.GetTempPath(), "cascaded-publish-settings-test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(scratch);
        try
        {
            TestLoadDefaultsAndAtomicRoundTrip(scratch);
            TestValidationRejections(scratch);
            TestBuildExportArguments(scratch);
            TestExportProgressParsing();
            TestConcurrentReentryAndSettingsValidation(scratch);
        }
        finally
        {
            if (Directory.Exists(scratch)) Directory.Delete(scratch, recursive: true);
        }
    }

    private static void TestLoadDefaultsAndAtomicRoundTrip(string scratch)
    {
        string root = CreateProject(scratch, "RoundTripGame");
        string manifestPath = Path.Combine(root, "EditorProject.json");
        string manifest =
            "{\n" +
            "  \"schemaVersion\": 2,\n" +
            "  \"name\": \"MyGame\",\n" +
            "  \"defaultScene\": \"Scenes/Main.scene\",\n" +
            "  \"packages\": [\"Audio\"],\n" +
            "  \"artifactCache\": { \"push\": false, \"localDir\": \".cascaded/ddc\" },\n" +
            "  \"publish\": { \"futurePluginFlag\": { \"enabled\": true } },\n" +
            "  \"customUnknown\": { \"nested\": [1, 2, { \"k\": \"保留值\" }] }\n" +
            "}\n";
        WriteUtf8(manifestPath, manifest);

        var loaded = EditorPublishSettings.Load(root, out string loadError);
        Require(string.IsNullOrEmpty(loadError), "default load reported error: " + loadError);
        Require(loaded.Title == "MyGame", "title should default to root name: " + loaded.Title);
        Require(loaded.DefaultScene == "Scenes/Main.scene", "defaultScene should read root field");
        Require(loaded.Backends == "all", "default backends must be all: " + loaded.Backends);
        Require(loaded.DefaultBackend == "vulkan", "default backend must be vulkan");
        Require(loaded.WindowWidth == 1280 && loaded.WindowHeight == 720, "default window size must be 1280x720");
        Require(!loaded.Fullscreen && !loaded.PruneAssets, "defaults fullscreen/prune must be false");
        Require(loaded.OutputDir == "Export/RoundTripGame", "default outputDir mismatch: " + loaded.OutputDir);
        Require(loaded.IncludedScenes.Count == 0 && loaded.AlwaysInclude.Count == 0, "default lists must be empty");
        Require(loaded.Profile == "release", "default profile must be release: " + loaded.Profile);
        Require(loaded.ExcludeAssemblies.Count == 0 && loaded.IncludeModules.Count == 0 && loaded.ExcludeModules.Count == 0,
            "default assembly/module rule lists must be empty");
        Require(string.IsNullOrEmpty(loaded.Validate(root)), "defaults must validate cleanly");

        loaded.Title = "我的游戏";
        loaded.IncludedScenes = new List<string> { "Scenes/Extra.scene" };
        loaded.AlwaysInclude = new List<string> { "UI/" };
        loaded.Backends = "vulkan";
        loaded.DefaultBackend = "vulkan";
        loaded.WindowWidth = 1920;
        loaded.WindowHeight = 1080;
        loaded.Fullscreen = true;
        loaded.OutputDir = "Export/Custom";
        loaded.PruneAssets = true;
        loaded.Profile = "development";
        loaded.ExcludeAssemblies = new List<string> { "*.DebugTools" };
        loaded.IncludeModules = new List<string> { "Profiler_Builtin" };
        loaded.ExcludeModules = new List<string> { "UnusedOptional" };
        string validation = loaded.Validate(root);
        Require(string.IsNullOrEmpty(validation), "valid settings reported: " + validation);
        loaded.Save(root);

        string[] leftovers = Directory.GetFiles(root, "EditorProject.json.*.tmp");
        Require(leftovers.Length == 0, "atomic save left temp files: " + string.Join(",", leftovers));

        using (var doc = JsonDocument.Parse(File.ReadAllText(manifestPath, Encoding.UTF8)))
        {
            var r = doc.RootElement;
            Require(r.GetProperty("schemaVersion").GetInt32() == 2, "schemaVersion changed");
            Require(r.GetProperty("name").GetString() == "MyGame", "name changed");
            Require(r.GetProperty("defaultScene").GetString() == "Scenes/Main.scene", "root defaultScene changed");
            Require(r.GetProperty("packages").GetArrayLength() == 1 && r.GetProperty("packages")[0].GetString() == "Audio",
                "packages array changed");
            Require(!r.GetProperty("artifactCache").GetProperty("push").GetBoolean() &&
                    r.GetProperty("artifactCache").GetProperty("localDir").GetString() == ".cascaded/ddc",
                "artifactCache preserved?");
            var unknown = r.GetProperty("customUnknown").GetProperty("nested");
            Require(unknown.GetArrayLength() == 3 && unknown[0].GetInt32() == 1 &&
                    unknown[2].GetProperty("k").GetString() == "保留值", "unknown keys not preserved");
            var publish = r.GetProperty("publish");
            Require(publish.GetProperty("futurePluginFlag").GetProperty("enabled").GetBoolean(),
                "unknown keys nested inside publish must be preserved");
            Require(publish.GetProperty("title").GetString() == "我的游戏", "publish.title roundtrip");
            Require(publish.GetProperty("windowWidth").GetInt32() == 1920 &&
                    publish.GetProperty("windowHeight").GetInt32() == 1080, "publish dimensions roundtrip");
            Require(publish.GetProperty("fullscreen").GetBoolean() && publish.GetProperty("pruneAssets").GetBoolean(),
                "publish booleans roundtrip");
            Require(publish.GetProperty("alwaysInclude").GetArrayLength() == 1 &&
                    publish.GetProperty("alwaysInclude")[0].GetString() == "UI/", "publish.alwaysInclude roundtrip");
            Require(publish.GetProperty("includedScenes").GetArrayLength() == 1, "publish.includedScenes roundtrip");
            Require(publish.GetProperty("outputDir").GetString() == "Export/Custom", "publish.outputDir roundtrip");
        }

        var reloaded = EditorPublishSettings.Load(root, out string reloadError);
        Require(string.IsNullOrEmpty(reloadError), "reload error: " + reloadError);
        Require(reloaded.Title == "我的游戏" && reloaded.DefaultScene == "Scenes/Main.scene", "reloaded scene/title mismatch");
        Require(reloaded.IncludedScenes.Count == 1 && reloaded.IncludedScenes[0] == "Scenes/Extra.scene", "reloaded includedScenes");
        Require(reloaded.AlwaysInclude.Count == 1 && reloaded.AlwaysInclude[0] == "UI/", "reloaded alwaysInclude");
        Require(reloaded.Backends == "vulkan" && reloaded.DefaultBackend == "vulkan", "reloaded backends");
        Require(reloaded.WindowWidth == 1920 && reloaded.WindowHeight == 1080, "reloaded size");
        Require(reloaded.Fullscreen && reloaded.PruneAssets, "reloaded booleans");
        Require(reloaded.OutputDir == "Export/Custom", "reloaded outputDir");
        Require(reloaded.Profile == "development", "reloaded profile: " + reloaded.Profile);
        Require(reloaded.ExcludeAssemblies.Count == 1 && reloaded.ExcludeAssemblies[0] == "*.DebugTools", "reloaded excludeAssemblies");
        Require(reloaded.IncludeModules.Count == 1 && reloaded.IncludeModules[0] == "Profiler_Builtin", "reloaded includeModules");
        Require(reloaded.ExcludeModules.Count == 1 && reloaded.ExcludeModules[0] == "UnusedOptional", "reloaded excludeModules");
        Require(string.IsNullOrEmpty(reloaded.Validate(root)), "reloaded settings failed validation");

        // Failed Save must leave EditorProject.json byte-identical.
        string before = File.ReadAllText(manifestPath, Encoding.UTF8);
        var bad = EditorPublishSettings.Load(root, out _);
        bad.DefaultScene = "../escape.scene";
        bool threw = false;
        try { bad.Save(root); }
        catch (InvalidOperationException) { threw = true; }
        Require(threw, "invalid settings Save must throw InvalidOperationException");
        Require(File.ReadAllText(manifestPath, Encoding.UTF8) == before, "failed Save modified EditorProject.json");

        // Single-backend publish without defaultBackend derives a compatible default.
        string root2 = CreateProject(scratch, "SingleBackendGame");
        WriteUtf8(Path.Combine(root2, "EditorProject.json"),
            "{\"schemaVersion\":2,\"name\":\"Single\",\"defaultScene\":\"Scenes/Main.scene\",\"publish\":{\"backends\":\"d3d12\",\"defaultScene\":\"Scenes/Main.scene\"}}");
        var single = EditorPublishSettings.Load(root2, out string singleErr);
        Require(string.IsNullOrEmpty(singleErr), "single backend load error: " + singleErr);
        Require(single.Backends == "d3d12" && single.DefaultBackend == "d3d12", "single backend defaultBackend derivation failed");
        Require(string.IsNullOrEmpty(single.Validate(root2)), "single backend settings should validate");
    }

    private static void TestValidationRejections(string scratch)
    {
        string root = CreateProject(scratch, "RejectGame");
        string junction = Path.Combine(root, "JunctionOut");
        string junctionTarget = Path.Combine(scratch, "JunctionTarget");
        Directory.CreateDirectory(junctionTarget);
        WriteUtf8(Path.Combine(junctionTarget, "keep.txt"), "keep\n");
        bool hasJunction = false;
        try
        {
            EditorPublishSettings Fresh()
            {
                var s = EditorPublishSettings.Load(root, out _);
                s.DefaultScene = "Scenes/Main.scene";
                return s;
            }

            void ExpectInvalid(Action<EditorPublishSettings> mutate, string expected, string label)
            {
                var s = Fresh();
                mutate(s);
                string err = s.Validate(root);
                Require(!string.IsNullOrEmpty(err), label + ": expected validation error");
                Require(err.Contains(expected, StringComparison.Ordinal),
                    label + ": error '" + err + "' missing '" + expected + "'");
            }

            ExpectInvalid(s => s.DefaultScene = "../escape.scene", "非法", "escape defaultScene");
            ExpectInvalid(s => s.DefaultScene = "C:/abs/Escape.scene", "非法", "absolute defaultScene");
            ExpectInvalid(s => s.DefaultScene = "Scenes/Missing.scene", "不存在", "missing defaultScene");
            ExpectInvalid(s => s.AlwaysInclude = new List<string> { "../secret" }, "非法", "escape alwaysInclude");
            ExpectInvalid(s => s.AlwaysInclude = new List<string> { "Missing/" }, "不存在", "missing alwaysInclude dir");
            ExpectInvalid(s => s.IncludedScenes = new List<string> { "Scenes/Missing.scene" }, "不存在", "missing includedScenes");
            ExpectInvalid(s => s.OutputDir = "CAAssets/out", "受保护目录", "outputDir CAAssets");
            ExpectInvalid(s => s.OutputDir = "CAResources/out", "受保护目录", "outputDir CAResources");
            ExpectInvalid(s => s.OutputDir = "Scripting/Game", "受保护目录", "outputDir Scripting");
            ExpectInvalid(s => s.OutputDir = "CAAssets.shader-manifests/out", "受保护目录", "outputDir shader manifests");
            ExpectInvalid(s => s.OutputDir = ".cascaded/out", "受保护目录", "outputDir .cascaded");
            ExpectInvalid(s => s.OutputDir = ".", "非法", "outputDir dot");
            ExpectInvalid(s => s.OutputDir = "..", "非法", "outputDir dotdot");
            ExpectInvalid(s => s.OutputDir = "../Outside", "非法", "outputDir traversal");
            ExpectInvalid(s => s.OutputDir = Path.Combine(scratch, "OutsideAbsolute"), "必须是工程内相对路径", "outputDir absolute");
            ExpectInvalid(s => s.WindowWidth = 100, "320", "windowWidth low");
            ExpectInvalid(s => s.WindowWidth = 99999, "7680", "windowWidth high");
            ExpectInvalid(s => s.WindowHeight = 100, "240", "windowHeight low");
            ExpectInvalid(s => s.WindowHeight = 99999, "4320", "windowHeight high");
            ExpectInvalid(s => s.Backends = "metal", "backends", "invalid backends");
            ExpectInvalid(s =>
            {
                s.Backends = "vulkan";
                s.DefaultBackend = "d3d12";
            }, "不属于", "defaultBackend outside backends");
            ExpectInvalid(s =>
            {
                s.PruneAssets = true;
                s.DefaultScene = string.Empty;
            }, "defaultScene 不能为空", "prune requires defaultScene");
            ExpectInvalid(s => s.Profile = "shipping", "profile", "invalid profile");
            ExpectInvalid(s => s.ExcludeAssemblies = new List<string> { "Scripting.Managed" }, "核心运行时", "exclude Scripting.Managed");
            ExpectInvalid(s => s.ExcludeAssemblies = new List<string> { "GameScripts" }, "核心运行时", "exclude GameScripts");
            ExpectInvalid(s => s.ExcludeAssemblies = new List<string> { "a/b" }, "路径字符", "path sep in excludeAssemblies");
            ExpectInvalid(s => s.IncludeModules = new List<string> { "Scripting.Editor" }, "编辑器模块", "include Scripting.Editor");
            ExpectInvalid(s =>
            {
                s.Profile = "development";
                s.IncludeModules = new List<string> { "CefWebView" };
            }, "编辑器模块", "include CefWebView in development");
            ExpectInvalid(s =>
            {
                s.Profile = "release";
                s.IncludeModules = new List<string> { "Profiler_Builtin" };
            }, "development", "diagnostic module in release");
            ExpectInvalid(s =>
            {
                s.Profile = "development";
                s.IncludeModules = new List<string> { "DiagMod" };
                s.ExcludeModules = new List<string> { "DiagMod" };
            }, "冲突", "include/exclude module conflict");

            // Empty defaultScene is allowed when pruning is disabled (compat with pure-script/2D projects).
            var noScene = Fresh();
            noScene.DefaultScene = string.Empty;
            noScene.PruneAssets = false;
            Require(string.IsNullOrEmpty(noScene.Validate(root)), "empty defaultScene without pruning must be allowed");

            // Existing ordinary non-empty directory is refused; existing export package dir is allowed.
            string plainDir = Path.Combine(root, "Export", "Plain");
            WriteUtf8(Path.Combine(plainDir, "user.txt"), "do not delete\n");
            ExpectInvalid(s => s.OutputDir = "Export/Plain", "非空", "non-export non-empty outputDir");
            string exportDir = Path.Combine(root, "Export", "ExistingExport");
            WriteUtf8(Path.Combine(exportDir, "PlayerManifest.json"), "{}\n");
            var reuseExport = Fresh();
            reuseExport.OutputDir = "Export/ExistingExport";
            Require(string.IsNullOrEmpty(reuseExport.Validate(root)), "existing export marker dir should validate");

            string filePath = Path.Combine(root, "Export", "FileOut");
            WriteUtf8(filePath, "not a dir\n");
            ExpectInvalid(s => s.OutputDir = "Export/FileOut", "已存在的文件", "outputDir existing file");

            // Junction output dir must be rejected (and target untouched).
            if (OperatingSystem.IsWindows())
            {
                hasJunction = TryCreateJunction(junction, junctionTarget);
                Require(hasJunction, "failed to create junction for outputDir test");
                ExpectInvalid(s => s.OutputDir = "JunctionOut", "重解析点", "junction outputDir");
                Require(File.Exists(Path.Combine(junctionTarget, "keep.txt")), "junction target was modified");
            }
        }
        finally
        {
            if (hasJunction) RemoveJunction(junction);
        }
    }

    private static void TestBuildExportArguments(string scratch)
    {
        string root = CreateProject(scratch, "ArgsGame");
        var settings = EditorPublishSettings.Load(root, out _);
        settings.Title = "Title X";
        settings.DefaultScene = "Scenes/Main.scene";
        settings.IncludedScenes = new List<string> { "Scenes/Extra.scene" };
        settings.AlwaysInclude = new List<string> { "UI/" };
        settings.Backends = "all";
        settings.DefaultBackend = "d3d12";
        settings.WindowWidth = 1920;
        settings.WindowHeight = 1080;
        settings.Fullscreen = true;
        settings.OutputDir = "Export/Custom";
        settings.PruneAssets = true;
        settings.Profile = "development";
        settings.ExcludeAssemblies = new List<string> { "*.DebugTools" };
        settings.IncludeModules = new List<string> { "Profiler_Builtin" };
        settings.ExcludeModules = new List<string> { "UnusedOptional" };

        var args = settings.BuildExportArguments(root, buildDir: @"C:\fake\build", engineSdk: @"C:\fake\sdk");
        Require(ValueAfter(args, "--profile") == "development", "--profile mismatch");
        Require(ValueAfter(args, "--exclude-assembly") == "*.DebugTools", "--exclude-assembly mismatch");
        Require(ValueAfter(args, "--include-module") == "Profiler_Builtin", "--include-module mismatch");
        Require(ValueAfter(args, "--exclude-module") == "UnusedOptional", "--exclude-module mismatch");
        Require(ValueAfter(args, "--project") == Path.GetFullPath(root), "--project mismatch");
        Require(ValueAfter(args, "--output") == Path.GetFullPath(Path.Combine(root, "Export", "Custom")), "--output mismatch");
        Require(ValueAfter(args, "--backend") == "all", "--backend mismatch");
        Require(ValueAfter(args, "--default-backend") == "d3d12", "--default-backend mismatch");
        Require(ValueAfter(args, "--width") == "1920" && ValueAfter(args, "--height") == "1080", "--width/--height mismatch");
        Require(ValueAfter(args, "--scene") == "Scenes/Main.scene", "--scene mismatch");
        Require(ValueAfter(args, "--include-scene") == "Scenes/Extra.scene", "--include-scene mismatch");
        Require(ValueAfter(args, "--always-include") == "UI/", "--always-include mismatch");
        Require(ValueAfter(args, "--title") == "Title X", "--title mismatch");
        Require(ValueAfter(args, "--build-dir") == @"C:\fake\build", "--build-dir mismatch");
        Require(ValueAfter(args, "--engine-sdk") == @"C:\fake\sdk", "--engine-sdk mismatch");
        Require(args.Contains("--prune-assets") && !args.Contains("--no-prune-assets"), "prune flag mismatch");
        Require(args.Contains("--fullscreen"), "fullscreen flag missing");

        string overrideOut = Path.Combine(scratch, "OverrideOut");
        var args2 = settings.BuildExportArguments(root, outputDirOverride: overrideOut, backendOverride: "vulkan");
        Require(ValueAfter(args2, "--output") == Path.GetFullPath(overrideOut), "output override mismatch");
        Require(ValueAfter(args2, "--backend") == "vulkan", "backend override mismatch");
        Require(ValueAfter(args2, "--default-backend") == "vulkan", "default backend must follow single backend override");

        settings.PruneAssets = false;
        settings.Fullscreen = false;
        settings.Title = string.Empty;
        settings.DefaultScene = string.Empty;
        settings.IncludedScenes.Clear();
        settings.AlwaysInclude.Clear();
        var args3 = settings.BuildExportArguments(root);
        Require(args3.Contains("--no-prune-assets") && !args3.Contains("--prune-assets"), "no-prune flag mismatch");
        Require(!args3.Contains("--fullscreen"), "fullscreen flag must be omitted when false");
        Require(!args3.Contains("--title"), "title flag must be omitted when empty");
        Require(!args3.Contains("--scene"), "scene flag must be omitted when empty");
        Require(!args3.Contains("--include-scene") && !args3.Contains("--always-include"), "empty include flags must be omitted");
    }

    private static void TestExportProgressParsing()
    {
        Require(EditorPublishSettings.TryParseExportProgress("EXPORT_PROGRESS 3/8 拷贝运行时资产", out int step, out int total, out string msg) &&
                step == 3 && total == 8 && msg == "拷贝运行时资产", "valid progress line failed");
        Require(EditorPublishSettings.TryParseExportProgress("EXPORT_PROGRESS 1/8", out step, out total, out msg) &&
                step == 1 && total == 8 && msg.Length == 0, "progress line without message failed");
        foreach (string bad in new[]
                 {
                     "", "null", "EXPORT OK: done", "EXPORT_PROGRESS", "EXPORT_PROGRESS 3/8/9 x",
                     "EXPORT_PROGRESS 0/8 x", "EXPORT_PROGRESS 9/8 x", "EXPORT_PROGRESS 3/0 x",
                     "EXPORT_PROGRESS a/b x", "EXPORT_PROGRESS -1/8 x",
                 })
        {
            Require(!EditorPublishSettings.TryParseExportProgress(bad, out _, out _, out _),
                "invalid progress line accepted: " + bad);
        }
    }

    private static void TestConcurrentReentryAndSettingsValidation(string scratch)
    {
        // 1) Invalid settings fail before spawning python and never leave the running flag stuck.
        string invalidRoot = CreateProject(scratch, "InvalidSettingsGame");
        var invalid = EditorPublishSettings.Load(invalidRoot, out _);
        invalid.DefaultScene = "../escape.scene";
        invalid.PruneAssets = true;
        string invalidOut = Path.Combine(scratch, "InvalidOut");
        var invalidRes = ImGuiEditorShell.RunStandaloneExportAsync(
            invalidRoot, outputDirOverride: invalidOut, backend: "vulkan", buildDirOverride: null,
            emitStartLog: false, settings: invalid).GetAwaiter().GetResult();
        Require(!invalidRes.Success && invalidRes.Status.StartsWith("[导出失败]", StringComparison.Ordinal) &&
                invalidRes.Status.Contains("发布设置校验失败", StringComparison.Ordinal),
            "invalid settings export status mismatch: " + invalidRes.Status);
        Require(!ImGuiEditorShell.IsStandaloneExportRunning, "export flag stuck after settings validation failure");
        _ = ImGuiEditorShell.DrainExportLogsForTest();

        // 2) Concurrent re-entry is rejected while a real export is running.
        string cur = AppContext.BaseDirectory;
        string repoRoot = null;
        for (int i = 0; i < 8 && !string.IsNullOrEmpty(cur); ++i)
        {
            if (File.Exists(Path.Combine(cur, "Tools", "export_standalone.py")))
            {
                repoRoot = cur;
                break;
            }
            cur = Path.GetDirectoryName(cur);
        }
        Require(!string.IsNullOrEmpty(repoRoot), "could not locate repo root for concurrent export test");
        string buildDir = Path.Combine(repoRoot, "out", "build", "x64-relWithDebugInfo");
        if (!File.Exists(Path.Combine(buildDir, "bin", "CascadedPlayer.exe")))
            buildDir = Path.Combine(repoRoot, "out", "build", "x64-debug");
        Require(File.Exists(Path.Combine(buildDir, "bin", "CascadedPlayer.exe")), "CascadedPlayer.exe not built for concurrent export test");

        string project = Path.Combine(repoRoot, "Samples", "PhysicsSandbox3D");
        string outA = Path.Combine(scratch, "ConcurrentA");
        string outB = Path.Combine(scratch, "ConcurrentB");
        var firstTask = ImGuiEditorShell.RunStandaloneExportAsync(project, outA, backend: "vulkan", buildDirOverride: buildDir);
        var second = ImGuiEditorShell.RunStandaloneExportAsync(project, outB, backend: "vulkan", buildDirOverride: buildDir)
            .GetAwaiter().GetResult();
        Require(!second.Success && second.Status.Contains("已有导出任务正在进行中", StringComparison.Ordinal),
            "second concurrent export was not rejected: " + second.Status);
        var first = firstTask.GetAwaiter().GetResult();
        Require(first.Success, "first export failed: " + first.Status);
        Require(!ImGuiEditorShell.IsStandaloneExportRunning, "export flag stuck after concurrent export test");
        Require(ImGuiEditorShell.ExportProgressFraction >= 0.99, "progress fraction did not reach completion");
        Require(!File.Exists(Path.Combine(outB, "CascadedPlayer.exe")), "rejected concurrent export wrote output");
        string[] logs = ImGuiEditorShell.DrainExportLogsForTest();
        Require(logs.Length >= 1 && logs[^1].Contains("[导出成功]", StringComparison.Ordinal),
            "export log queue missing final success line");

        // 3) Export must be rejected during active Play mode.
        var playScene = Scripting.Managed.Scene.Scene.Create("PlayExportGuard");
        lock (ImGuiEditorShell.Document)
        {
            ImGuiEditorShell.Document.Play.Request(playScene, "Scenes/PlayExportGuard.scene");
        }
        try
        {
            Require(ImGuiEditorShell.Document.Play.Busy, "Play mode did not activate for export guard test");
            var playRes = ImGuiEditorShell.RunStandaloneExportAsync(
                project, Path.Combine(scratch, "PlayBlockedOut"), backend: "vulkan", buildDirOverride: buildDir)
                .GetAwaiter().GetResult();
            Require(!playRes.Success && playRes.Status.Contains("试玩运行期间", StringComparison.Ordinal),
                "export during Play must be rejected: " + playRes.Status);
            Require(!ImGuiEditorShell.IsStandaloneExportRunning, "export flag stuck after Play rejection");
            Require(!Directory.Exists(Path.Combine(scratch, "PlayBlockedOut")), "rejected Play export created output dir");
            _ = ImGuiEditorShell.DrainExportLogsForTest();
        }
        finally
        {
            lock (ImGuiEditorShell.Document)
            {
                ImGuiEditorShell.Document.Play.Finish();
            }
        }
        Require(logs.Any(l => l.Contains("[导出进度", StringComparison.Ordinal)),
            "export log queue missing streamed EXPORT_PROGRESS lines");
    }
}
