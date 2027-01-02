using System;
using System.IO;
using Scripting.Managed;

internal sealed class RecordingScript : IGameScript, Scripting.Managed.Scene.IProjectSceneComponents, Scripting.Managed.Editor.IMeshAuthoring
{
    public void RegisterSceneComponents(Scripting.Managed.Scene.SceneComponentRegistry registry) =>
        Cascaded.Generated.GameInputTests.SceneComponents.Register(registry);
    public Scripting.Managed.Scene.MeshRenderer CreateMesh(string assetKey) => new()
    {
        ShaderPath = "Shaders/BasicLit",
        MeshPath = assetKey,
    };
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
        Scripting.Managed.Editor.EditorHostBootstrap.Register();
        if (Array.IndexOf(args, "--script-compiler") >= 0) GameScriptCompilerTests.Run();
        AssetAuthoringTests.Run();
        AssetCapabilitiesTests.Run();
        AssetIdentityTests.Run();
        SceneInstancingTests.Run();
        ReferenceTests.Run();
        EditorPlayTests.Run();
        FixedStepTests.Run();
        ComponentPersistenceTests.Run();
        EngineStatsMonitorTests.Run();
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
        static ViewportNavigation ToNav(ViewportInputState r) => new(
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

        // PROJ-02: ProjectManagerStore persistence, dedup, sort, missing/corrupt recovery, validation & clean handoff env
        VerifyProjectManagerStoreAndHandoff();

        // ASSET-07: EditorAssetReimporter contracts, hash skip, corrupt preservation, I2 protection & Play deferral
        AssetAutoReimportTests.Run();

        // ASSET-06: AssetArtifacts.json manifest, DDC cache backends (filesystem/HTTP/composite) & cache config red lines
        AssetArtifactCacheTests.Run();

        // ED-07: O(k) extensible Undo/Redo transaction stack, Hierarchy CRUD, 10k-entity stress & Play guard
        SceneUndoRedoTests.Run();

        // SCRIPT-01: EntityBehavior discovery, .scene v5 compat, sub-scene overrides, lifecycle/Pause/Step, Undo/Redo & ALC unload
        EntityBehaviorTests.Run();

        // ED-08: Sandboxed image & CATX .tex thumbnail service, ETag 304, LRU cache & query parsing
        AssetThumbnailTests.Run();

        // ED-09: Unified transform.parent & shear guard, ReparentDeltaOp, Camera/MeshRenderer Inspector, ConsoleLog & Snap
        EditorLevelAuthoringTests.Run();

        // PKG-02: EditorPublishSettings validation/atomic save/CLI args, EXPORT_PROGRESS parsing & concurrent reentry
        EditorPublishSettingsTests.Run();

        // ED-10: cross-panel asset drop routing, Hierarchy multi-select + atomic O(k) batch ops, editor prefs & camera speed
        EditorMultiSelectDropPrefsTests.Run();

        // ANIM-01: decoupled glTF 2.0/OBJ IR pipeline, CAMH v2, CASK, CAAN, 1:N manifest, rename/delete, drop & adversarial
        ModelImportPipelineTests.Run();

        // RENDER-01: PBR material codec, directional light/binding components, shadow projection math & PKG-02 prune closure
        ForwardPbrTests.Run();

        // ANIM-02: Step/Linear/CubicSpline, crossfade, loop boundary, FK/socket, ScriptTaskScope.ParallelFor & Preview override
        SkeletalAnimationTests.Run();

        // ANIM-03: declarative FSM, BlendSpace1D sync markers, AvatarMask/PoseOps, Montage/NotifyState must-End,
        // Inertializer quintic decay, TwoBoneIK/LookAt, zero-alloc pipeline runtime & anim.inspect JSON/Mermaid
        AnimPipelineTests.Run();

        // GAME-01: ActionVerticalSlice3D FSM topology/BlendSpace/montage interrupt must-End/slope foot IK/additive input
        ActionVerticalSliceTests.Run();

        // INPUT-01a: declarative InputActionMap, safe runtime rebinding (incl. shared held keys), JSON atomic save & fallback
        InputActionMapTests.Run();

        // ED-12: DebugDraw3D 9 primitives / 65536 cap / 0B steady-state GC, EditorPreferences round-trip, PKG-03 & Templates/3D
        DebugDrawAndTemplateTests.Run();

        Console.WriteLine("PASS: windowless source, two scripts, short press, snapshot retention, target switch, 5-action input, standalone nav, split-root authoring, editor async export, project manager store, auto-reimport, undo/redo, entity behaviors, asset thumbnails and ED-09 level authoring");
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

    private static void VerifyProjectManagerStoreAndHandoff()
    {
        string scratch = Path.Combine(Path.GetTempPath(), "cascaded-pm-store-test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(scratch);
        try
        {
            string storeFile = Path.Combine(scratch, "recent_projects.json");
            string projA = Path.Combine(scratch, "AlphaGame");
            string projB = Path.Combine(scratch, "BetaGame");
            Directory.CreateDirectory(Path.Combine(projA, "CAResources"));
            Directory.CreateDirectory(Path.Combine(projB, "CAResources"));
            File.WriteAllText(Path.Combine(projA, "EditorProject.json"),
                "{\"schemaVersion\":2,\"name\":\"Alpha Custom\",\"defaultScene\":\"Scenes/Main.scene\"}");

            // 1. RecordOpened + atomic write + dedup + descending timestamp sort
            var afterA = Scripting.Managed.Editor.ProjectManagerStore.RecordOpened(projA, storeFile);
            Check(afterA.Count == 1 && afterA[0].Name == "Alpha Custom" && afterA[0].DefaultScene == "Scenes/Main.scene",
                "ProjectManagerStore RecordOpened A mismatch");
            System.Threading.Thread.Sleep(20);
            var afterB = Scripting.Managed.Editor.ProjectManagerStore.RecordOpened(projB, storeFile);
            Check(afterB.Count == 2 && afterB[0].Name == "BetaGame" && afterB[1].Name == "Alpha Custom",
                "ProjectManagerStore descending order mismatch");
            System.Threading.Thread.Sleep(20);
            // Re-open A with different casing on Windows -> deduplicates and moves to top
            string projAAlt = OperatingSystem.IsWindows() ? projA.ToUpperInvariant() : projA;
            var afterA2 = Scripting.Managed.Editor.ProjectManagerStore.RecordOpened(projAAlt, storeFile);
            Check(afterA2.Count == 2 && afterA2[0].Name == "Alpha Custom" && afterA2[1].Name == "BetaGame",
                "ProjectManagerStore case-insensitive dedup/reorder mismatch");

            // 2. Missing directory detection + PruneMissing + Remove
            Directory.Delete(projB, recursive: true);
            var (reloaded, warn1) = Scripting.Managed.Editor.ProjectManagerStore.Load(storeFile);
            Check(string.IsNullOrEmpty(warn1) && reloaded.Count == 2, "ProjectManagerStore reload failed");
            Check(reloaded[0].ExistsOnDisk && !reloaded[1].ExistsOnDisk, "Missing project ExistsOnDisk detection failed");
            var pruned = Scripting.Managed.Editor.ProjectManagerStore.PruneMissing(storeFile);
            Check(pruned.Count == 1 && pruned[0].Name == "Alpha Custom", "PruneMissing failed");
            var removed = Scripting.Managed.Editor.ProjectManagerStore.Remove(projA, storeFile);
            Check(removed.Count == 0, "Remove failed");

            // 3. Corrupt JSON & invalid store path safe recovery (no crash, empty list + warning)
            File.WriteAllText(storeFile, "{ corrupt json !!!");
            var (corruptEntries, corruptWarn) = Scripting.Managed.Editor.ProjectManagerStore.Load(storeFile);
            Check(corruptEntries.Count == 0 && !string.IsNullOrEmpty(corruptWarn), "Corrupt JSON recovery failed");
            var (badPathEntries, badPathWarn) = Scripting.Managed.Editor.ProjectManagerStore.Load("bad\0path\\recent.json");
            Check(badPathEntries.Count == 0 && !string.IsNullOrEmpty(badPathWarn), "Invalid store path recovery failed");

            // 4. Create request validation
            Check(!Scripting.Managed.Editor.ProjectManagerShell.ValidateCreateRequest("", scratch, out _, out _), "Empty name should fail");
            Check(!Scripting.Managed.Editor.ProjectManagerShell.ValidateCreateRequest("Bad/Name", scratch, out _, out _), "Illegal name should fail");
            Check(!Scripting.Managed.Editor.ProjectManagerShell.ValidateCreateRequest("AlphaGame", scratch, out _, out _), "Non-empty target dir should fail");
            Check(Scripting.Managed.Editor.ProjectManagerShell.ValidateCreateRequest("BrandNewGame", scratch, out string validTarget, out _), "Valid name should pass");
            Check(validTarget.EndsWith("BrandNewGame", StringComparison.OrdinalIgnoreCase), "Valid target path mismatch");

            // 5. Handoff environment sanitizer strips all session CASCADED_* and keeps whitelist + OS vars
            var dirtyEnv = new System.Collections.Hashtable
            {
                ["PATH"] = "C:\\Windows\\System32",
                ["CASCADED_ENGINE_SDK"] = "C:\\SDK",
                ["CASCADED_RECENT_PROJECTS_FILE"] = storeFile,
                ["CASCADED_TMP_DIR"] = "C:\\Tmp",
                ["CASCADED_EDITOR_PROJECT_MANAGER"] = "1",
                ["CASCADED_EDITOR_PORT"] = "18599",
                ["CASCADED_EDITOR_UI_HANDLE"] = "1",
                ["CASCADED_EDITOR_STOP"] = "1",
                ["CASCADED_EDITOR_EXIT_REQUEST"] = "1",
                ["CASCADED_EDITOR_PROJECT_ROOT"] = projA,
                ["CASCADED_GAME_ASSEMBLY"] = "GameScripts.dll",
                ["CASCADED_AGENT_DIR"] = "C:\\Agent",
            };
            var clean = Scripting.Managed.Editor.ProjectManagerStore.BuildCleanHandoffEnvironment(dirtyEnv);
            Check(clean.ContainsKey("PATH") && clean["CASCADED_ENGINE_SDK"] == "C:\\SDK" &&
                  clean["CASCADED_RECENT_PROJECTS_FILE"] == storeFile && clean["CASCADED_TMP_DIR"] == "C:\\Tmp",
                  "Handoff env lost whitelisted or OS vars");
            foreach (string forbidden in new[]
            {
                "CASCADED_EDITOR_PROJECT_MANAGER", "CASCADED_EDITOR_PORT", "CASCADED_EDITOR_UI_HANDLE",
                "CASCADED_EDITOR_STOP", "CASCADED_EDITOR_EXIT_REQUEST", "CASCADED_EDITOR_PROJECT_ROOT",
                "CASCADED_GAME_ASSEMBLY", "CASCADED_AGENT_DIR",
            })
            {
                Check(!clean.ContainsKey(forbidden), $"Handoff env leaked session var {forbidden}");
            }
        }
        finally
        {
            if (Directory.Exists(scratch)) Directory.Delete(scratch, recursive: true);
        }
    }
}
