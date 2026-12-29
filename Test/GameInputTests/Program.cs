using System;
using System.IO;
using Scripting.Managed;

internal sealed class RecordingScript : IGameScript, Scripting.Managed.Scene.IProjectSceneComponents
{
    public void RegisterSceneComponents(Scripting.Managed.Scene.SceneComponentRegistry registry) =>
        Cascaded.Generated.GameInputTests.SceneComponents.Register(registry);
    internal GameUpdateContext Last;
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) => Last = update;
}

internal static class Program
{
    private static void Check(bool ok, string message)
    {
        if (!ok) throw new InvalidOperationException(message);
    }

    private static void Main(string[] args)
    {
        if (Array.IndexOf(args, "--script-compiler") >= 0) GameScriptCompilerTests.Run();
        AssetAuthoringTests.Run();
        AssetCapabilitiesTests.Run();
        AssetIdentityTests.Run();
        SceneInstancingTests.Run();
        ReferenceTests.Run();
        EditorPlayTests.Run();
        FixedStepTests.Run();
        ComponentPersistenceTests.Run();
        const int device = 17;
        const int button = 3;
        var input = new GameInput(device, forwardControl: button);
        uint count = 0;
        bool down = false;
        void SetButton(bool value)
        {
            if (down == value) return;
            down = value;
            count++;
        }
        uint Read(int source, int control)
        {
            Check(source == device && control == button, "source assignment or binding changed");
            return count;
        }

        input.RouteTo(Read);
        SetButton(true);
        SetButton(true);
        SetButton(false);
        var first = new RecordingScript();
        var second = new RecordingScript();
        var scripts = new[] { first, second };
        GameAssembly.DispatchUpdate(scripts, input.BeginUpdate(.025));
        var retained = first.Last.Input;
        Check(ReferenceEquals(retained, second.Last.Input) && first.Last.DeltaSeconds == .025 &&
              retained.MoveForward == new ButtonState(true, false, true), "shared short press");

        GameAssembly.DispatchUpdate(scripts, input.BeginUpdate(.016));
        Check(second.Last.Input.Update == retained.Update + 1 && second.Last.Input.MoveForward == default &&
              retained.MoveForward.Released, "edges replayed or older snapshot changed");

        SetButton(true);
        Check(input.BeginUpdate(.016).Input.MoveForward.Held, "held");
        input.RouteTo(null);
        Check(input.BeginUpdate(.016).Input.MoveForward == new ButtonState(false, false, true), "target revoked");
        input.RouteTo(Read);
        Check(input.BeginUpdate(.016).Input.MoveForward == default, "held key reactivated on target change");
        SetButton(false);
        SetButton(true);
        Check(input.BeginUpdate(.016).Input.MoveForward == new ButtonState(true, true, false), "fresh press");

        // 3D-13: 5-action gameplay input snapshot (W/S/A/D/Space) with independent edge tracking & target switch.
        var counts = new System.Collections.Generic.Dictionary<int, uint>
        {
            ['W'] = 0, ['S'] = 0, ['A'] = 0, ['D'] = 0, [32] = 0
        };
        var multi = new GameInput(device, 'W', 'S', 'A', 'D', 32);
        multi.RouteTo((src, ctrl) => { Check(src == device, "multi source"); return counts[ctrl]; });
        counts['D'] = 1; // held right
        counts['S'] = 1; // held backward
        counts['A'] = 2; // short press left
        counts[32] = 2;  // short press jump (down+up in one frame)
        var sMulti = multi.BeginUpdate(.016).Input;
        Check(sMulti.MoveRight == new ButtonState(true, true, false) &&
              sMulti.MoveBackward == new ButtonState(true, true, false) &&
              sMulti.MoveLeft == new ButtonState(true, false, true) &&
              sMulti.Jump == new ButtonState(true, false, true) &&
              sMulti.MoveForward == default,
              "5-action edge snapshot mismatch");
        counts['S'] = 2; // release backward
        var sReleaseBack = multi.BeginUpdate(.016).Input;
        Check(sReleaseBack.MoveBackward == new ButtonState(false, false, true) &&
              sReleaseBack.MoveRight == new ButtonState(false, true, false) &&
              sReleaseBack.MoveLeft == default && sReleaseBack.Jump == default,
              "5-action MoveBackward release mismatch");
        multi.RouteTo(null);
        var sRevoked = multi.BeginUpdate(.016).Input;
        Check(sRevoked.MoveRight == new ButtonState(false, false, true) &&
              sRevoked.MoveBackward == default && sRevoked.MoveLeft == default && sRevoked.Jump == default,
              "5-action target revoke did not release held MoveRight");
        // Re-routing while 'D' is still held must wait for release before firing again.
        multi.RouteTo((_, ctrl) => counts[ctrl]);
        Check(multi.BeginUpdate(.016).Input.MoveRight == default, "held MoveRight fired without fresh press");
        // PKG-01: StandaloneWindowNavigationTracker unit test (single-frame fast click, drag hold, focus loss, Esc edge, 1:1 coords)
        var navTracker = new StandaloneWindowNavigationTracker();
        uint mouseLeft = 0, escCount = 0;
        uint ReadNav(int src, int key) => (src, key) switch
        {
            (2, 0) => mouseLeft,
            (1, 256) => escCount,
            _ => 0,
        };
        static ViewportNavigation ToNav(Scripting.Generated.Bindings.ImguiDisplay.SceneViewRect r) => new(
            r.orbitX, r.orbitY, r.altOrbitX, r.altOrbitY, r.panX, r.panY, r.zoom,
            r.moveRight, r.moveUp, r.moveForward, r.deltaSeconds, r.pointerX, r.pointerY,
            (ViewportNavFlags)r.navFlags);

        var navOwner = new object();
        var n0 = ToNav(navTracker.Sample(navOwner, true, 1280, 720, 120f, 80f, ReadNav, 0.016));
        Check(n0.Focused && n0.Hovered && !n0.LeftPressed && !n0.LeftDown && !n0.LeftReleased && !n0.CancelPressed &&
              n0.PointerX == 120f && n0.PointerY == 80f && MathF.Abs(n0.DeltaSeconds - 0.016f) < 1e-5f,
              "standalone nav initial frame");

        // Single-frame fast click (down + up -> mouseLeft += 2) + Esc tap (escCount += 2)
        mouseLeft += 2;
        escCount += 2;
        var nFast = ToNav(navTracker.Sample(navOwner, true, 1280, 720, 120f, 80f, ReadNav, 0.016));
        Check(nFast.LeftPressed && nFast.LeftReleased && nFast.LeftClicked && !nFast.LeftDown && nFast.CancelPressed,
              "standalone nav single-frame fast click & Esc edge");

        // Next frame: edges must NOT replay
        var nNext = ToNav(navTracker.Sample(navOwner, true, 1280, 720, 120f, 80f, ReadNav, 0.016));
        Check(!nNext.LeftPressed && !nNext.LeftReleased && !nNext.LeftDown && !nNext.CancelPressed,
              "standalone nav no edge replay");

        // Hold drag then lose focus -> emits LeftReleased and clears LeftDown
        mouseLeft += 1;
        var nHold = ToNav(navTracker.Sample(navOwner, true, 1280, 720, 200f, 90f, ReadNav, 0.016));
        Check(nHold.LeftPressed && nHold.LeftDown && !nHold.LeftReleased, "standalone nav drag start");
        var nLost = ToNav(navTracker.Sample(navOwner, false, 1280, 720, 200f, 90f, ReadNav, 0.016));
        Check(!nLost.Focused && !nLost.Hovered && !nLost.LeftDown && nLost.LeftReleased, "standalone nav focus loss releases drag");

        // ASSET-05a: split-root authoring routes pure source (.cs/.slang) -> CAResources and runtime (.scene/.rml/.rcss/.cue) -> CAAssets
        VerifySplitRootAssetRouting();

        // PKG-01 Req 3 Scenario 3: Editor ImGuiEditorShell async standalone export (positive + negative + document preservation)
        VerifyEditorStandaloneExportAsync();

        Console.WriteLine("PASS: windowless source, two scripts, short press, snapshot retention, target switch, 5-action input, standalone nav, split-root authoring and editor async export");
    }

    private static void VerifySplitRootAssetRouting()
    {
        string tempProject = Path.Combine(Path.GetTempPath(), "cascaded-splitroot-test-" + Guid.NewGuid().ToString("N"));
        string carRoot = Path.Combine(tempProject, "CAResources");
        string caRoot = Path.Combine(tempProject, "CAAssets");
        Directory.CreateDirectory(carRoot);
        Directory.CreateDirectory(caRoot);
        try
        {
            var csCreator = Scripting.Managed.Assets.AssetTypeCapabilities.Find("builtin.csharp-script", out _);
            var slangCreator = Scripting.Managed.Assets.AssetTypeCapabilities.Find("builtin.shader", out _);
            var sceneCreator = Scripting.Managed.Assets.AssetTypeCapabilities.Find("builtin.scene", out _);
            Check(csCreator != null && slangCreator != null && sceneCreator != null, "builtin creators missing");
            Check(csCreator.Descriptor.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.SourceFiles, "cs must target SourceFiles");
            Check(slangCreator.Descriptor.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.SourceFiles, "slang must target SourceFiles");
            Check(sceneCreator.Descriptor.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.RuntimeAssets, "scene must target RuntimeAssets");

            string csTargetRoot = csCreator.Descriptor.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.SourceFiles ? carRoot : caRoot;
            string slangTargetRoot = slangCreator.Descriptor.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.SourceFiles ? carRoot : caRoot;
            string sceneTargetRoot = sceneCreator.Descriptor.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.SourceFiles ? carRoot : caRoot;

            string csRel = Scripting.Managed.Assets.AssetDatabase.CreateWithCreator(csTargetRoot, "Scripts", "HeroController", csCreator, autoCreateParent: true);
            string slangRel = Scripting.Managed.Assets.AssetDatabase.CreateWithCreator(slangTargetRoot, "Shaders", "UnlitTint", slangCreator, autoCreateParent: true);
            string sceneRel = Scripting.Managed.Assets.AssetDatabase.CreateWithCreator(sceneTargetRoot, "Scenes", "LevelOne", sceneCreator, autoCreateParent: true);
            Check(File.Exists(Path.Combine(carRoot, csRel.Replace('/', Path.DirectorySeparatorChar))), "cs not written to CAResources");
            Check(!File.Exists(Path.Combine(caRoot, csRel.Replace('/', Path.DirectorySeparatorChar))), "cs leaked into CAAssets");
            Check(File.Exists(Path.Combine(carRoot, slangRel.Replace('/', Path.DirectorySeparatorChar))), "slang not written to CAResources");
            Check(!File.Exists(Path.Combine(caRoot, slangRel.Replace('/', Path.DirectorySeparatorChar))), "slang leaked into CAAssets");
            Check(File.Exists(Path.Combine(caRoot, sceneRel.Replace('/', Path.DirectorySeparatorChar))), "scene not written to CAAssets");
            Check(!File.Exists(Path.Combine(carRoot, sceneRel.Replace('/', Path.DirectorySeparatorChar))), "scene leaked into CAResources");

            // Default AssetCreatorDescriptor (used by runtime assets such as .rml / .rcss / .cue) targets RuntimeAssets
            var rmlDesc = new Scripting.Managed.Assets.AssetCreatorDescriptor("test.rml", "UI 文档", "UI", "ui", ".rml", "NewHud", false);
            var rcssDesc = new Scripting.Managed.Assets.AssetCreatorDescriptor("test.rcss", "UI 样式", "UI", "ui", ".rcss", "NewStyle", false);
            var cueDesc = new Scripting.Managed.Assets.AssetCreatorDescriptor("test.cue", "音效 Cue", "音效", "audio", ".cue", "NewCue", false);
            Check(rmlDesc.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.RuntimeAssets, ".rml default TargetRoot must be RuntimeAssets");
            Check(rcssDesc.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.RuntimeAssets, ".rcss default TargetRoot must be RuntimeAssets");
            Check(cueDesc.TargetRoot == Scripting.Managed.Assets.AssetTargetRoot.RuntimeAssets, ".cue default TargetRoot must be RuntimeAssets");
        }
        finally
        {
            if (Directory.Exists(tempProject)) Directory.Delete(tempProject, recursive: true);
        }
    }

    private static void VerifyEditorStandaloneExportAsync()
    {
        // Locate repo root + RelWithDebInfo build dir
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
        Check(!string.IsNullOrEmpty(repoRoot), "Could not locate repo root for editor export test");
        string buildDir = Path.Combine(repoRoot, "out", "build", "x64-relWithDebugInfo");
        if (!File.Exists(Path.Combine(buildDir, "bin", "CascadedPlayer.exe")))
        {
            buildDir = Path.Combine(repoRoot, "out", "build", "x64-debug");
        }
        Check(File.Exists(Path.Combine(buildDir, "bin", "CascadedPlayer.exe")), "CascadedPlayer.exe not built for editor export test");

        string scratch = Path.Combine(Path.GetTempPath(), "cascaded-editor-export-test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(scratch);
        try
        {
            // Keep an active EditorSceneDocument in memory to prove export never mutates or corrupts it.
            var doc = new Scripting.Managed.Editor.EditorSceneDocument();
            string sandboxProject = Path.Combine(repoRoot, "Samples", "PhysicsSandbox3D");
            string sandboxAssets = Path.Combine(sandboxProject, "CAAssets");
            doc.RequestNew(sandboxAssets);
            Check(doc.Instance != null, "Failed to create active EditorSceneDocument");
            int entityCountBefore = doc.Instance.Entities.Count;
            string keyBefore = doc.Key;
            bool dirtyBefore = doc.Dirty;

            // 1. Positive async export
            string okOut = Path.Combine(scratch, "ExportedSandbox");
            var okRes = Scripting.Managed.Editor.ImGuiEditorShell
                .RunStandaloneExportAsync(sandboxProject, okOut, backend: "vulkan", buildDirOverride: buildDir)
                .GetAwaiter().GetResult();
            Check(okRes.Success, $"Editor async export failed: {okRes.Status}");
            Check(okRes.Status.StartsWith("[导出成功]", StringComparison.Ordinal), $"Unexpected success status: {okRes.Status}");
            Check(!Scripting.Managed.Editor.ImGuiEditorShell.IsStandaloneExportRunning, "Export flag remained set after success");
            Check(File.Exists(Path.Combine(okOut, "CascadedPlayer.exe")), "Missing exported CascadedPlayer.exe");
            Check(File.Exists(Path.Combine(okOut, "PlayerManifest.json")), "Missing exported PlayerManifest.json");
            Check(File.Exists(Path.Combine(okOut, "CAAssets", "Audio", "Jump.aud")), "Missing exported Jump.aud");
            Check(!Directory.Exists(Path.Combine(okOut, "CAResources")), "Exported dir must not contain CAResources");
            string[] okLogs = Scripting.Managed.Editor.ImGuiEditorShell.DrainExportLogsForTest();
            Check(okLogs.Length >= 1 && okLogs[^1].Contains("[导出成功]"), "Main-thread export log queue missing success summary");

            // 2. Negative async export (broken project missing CAAssets/) must report readable error and preserve EditorSceneDocument
            string brokenProject = Path.Combine(scratch, "BrokenProject");
            Directory.CreateDirectory(brokenProject);
            string failOut = Path.Combine(scratch, "FailedExport");
            var failRes = Scripting.Managed.Editor.ImGuiEditorShell
                .RunStandaloneExportAsync(brokenProject, failOut, backend: "vulkan", buildDirOverride: buildDir)
                .GetAwaiter().GetResult();
            Check(!failRes.Success, "Expected broken project export to fail");
            Check(failRes.Status.StartsWith("[导出失败", StringComparison.Ordinal), $"Unexpected failure status: {failRes.Status}");
            Check(!Scripting.Managed.Editor.ImGuiEditorShell.IsStandaloneExportRunning, "Export flag remained set after failure");
            string[] failLogs = Scripting.Managed.Editor.ImGuiEditorShell.DrainExportLogsForTest();
            Check(failLogs.Length >= 1 && failLogs[^1].Contains("[导出失败"), "Main-thread export log queue missing failure diagnostic");

            // 3. Early missing-root failure must also queue/log cleanly without leaving running flag stuck
            var missingRes = Scripting.Managed.Editor.ImGuiEditorShell
                .RunStandaloneExportAsync(Path.Combine(scratch, "DoesNotExist"), failOut, backend: "vulkan", buildDirOverride: buildDir)
                .GetAwaiter().GetResult();
            Check(!missingRes.Success && missingRes.Status.StartsWith("[导出失败]", StringComparison.Ordinal), "Missing root did not report failure");
            Check(!Scripting.Managed.Editor.ImGuiEditorShell.IsStandaloneExportRunning, "Export flag stuck after missing root");
            _ = Scripting.Managed.Editor.ImGuiEditorShell.DrainExportLogsForTest();

            // Scene document completely intact
            Check(doc.Key == keyBefore && doc.Dirty == dirtyBefore && doc.Instance.Entities.Count == entityCountBefore,
                "Active EditorSceneDocument was altered during standalone export");
        }
        finally
        {
            if (Directory.Exists(scratch)) Directory.Delete(scratch, recursive: true);
        }
    }
}
