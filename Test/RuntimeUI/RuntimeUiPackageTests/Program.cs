using System;
using System.IO;
using Cascaded.RuntimeUI;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

internal static class Program
{
    private static void Require(bool cond, string msg)
    {
        if (!cond) throw new InvalidOperationException("RuntimeUiPackageTests: " + msg);
    }

    private static string TempDir()
    {
        string d = Path.Combine(Path.GetTempPath(), "cascaded-runtimeui-pkg-tests-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(d);
        return d;
    }

    private static void Main()
    {
        TestMvvmNavigationInputIsolationAndEvents();
        TestHotReloadAndCorruptStylesheetDiagnostics();
        TestUiAssetCreatorsAndSceneComponentRegistration();
        TestRepeatedCreateDisposeAndPathTraversal();
        TestReviewRegressionsFastClickSiblingWatchDeleteLinkAndExceptions();
        TestAssetHotReloadHubPushReload();
        TestDefaultShaderParityAndRenderToTargetGuards();
        Console.WriteLine("PASS: RuntimeUiPackageTests (MVVM & two-way slider, ViewportNavigation input isolation, hot-reload & corrupt CSS diagnostics, .rml/.rcss asset creators, ui.document component, repeated Dispose, B2/B4/NB3/NB4 regressions, AssetHotReloadHub push, default shader parity & RenderToTarget guards)");
    }

    private static void TestMvvmNavigationInputIsolationAndEvents()
    {
        string root = TempDir();
        try
        {
            using var ctx = new RuntimeUiContext("pkg_mvvm", root, 640, 360, 1.0f);
            ctx.TryLoadDefaultSystemFonts();

            string lastAction = null;
            float lastVol = -1f;
            var model = ctx.CreateDataModel("hud")
                .BindFloat("vol", 0.4f, v => lastVol = v)
                .BindBool("paused", false)
                .BindString("status", "地面")
                .BindAction("go", arg => lastAction = arg)
                .Seal();

            string rml = """
                <rml>
                <head>
                <style>
                  body, div, button, input { display: block; }
                  body { margin: 0; padding: 0; width: 100%; height: 100%; pointer-events: none; font-family: sans-serif; font-size: 14px; color: #ffffff; }
                  #btn { position: absolute; left: 20px; top: 20px; width: 140px; height: 40px; background-color: #2060e0; pointer-events: auto; }
                  #rng { position: absolute; left: 20px; top: 80px; width: 200px; height: 24px; background-color: #333333; pointer-events: auto; }
                  #rng sliderbar { display: block; width: 16px; height: 24px; background-color: #ffffff; }
                </style>
                </head>
                <body data-model="hud">
                  <button id="btn" data-event-click="go('ok')">{{ status }}</button>
                  <input id="rng" type="range" min="0" max="1" step="0.05" data-value="vol" />
                </body>
                </rml>
                """;
            ctx.LoadDocumentFromMemory(rml, showImmediately: true);
            ctx.Update(0.016);

            // Empty area -> pointer NOT over interactive, gameplay NOT blocked
            var navEmpty = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 400f, 250f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused);
            Require(!ctx.FeedViewportNavigation(in navEmpty), "No Esc expected");
            ctx.Update(0.016);
            Require(!ctx.IsPointerOverInteractive && !ctx.BlocksGameplayInput, "Empty HUD background must not block gameplay input");

            // Hover & click button via ViewportNavigation
            var navDown = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 60f, 36f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftDown);
            ctx.FeedViewportNavigation(in navDown);
            Require(ctx.IsPointerOverInteractive && ctx.BlocksGameplayInput, "Button hover must capture pointer & block gameplay");

            var navUp = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 60f, 36f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftReleased);
            ctx.FeedViewportNavigation(in navUp);
            ctx.Update(0.016);
            Require(lastAction == "ok", $"Expected action 'ok', got '{lastAction}'");

            // Drag slider via ViewportNavigation
            var sDown = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 100f, 92f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftDown);
            ctx.FeedViewportNavigation(in sDown);
            var sDrag = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 200f, 92f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftDown);
            ctx.FeedViewportNavigation(in sDrag);
            var sUp = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 200f, 92f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftReleased);
            ctx.FeedViewportNavigation(in sUp);
            ctx.Update(0.016);
            Require(lastVol > 0.7f && model.GetFloat("vol") > 0.7f, $"Slider drag failed (lastVol={lastVol})");

            // Esc (CancelPressed) reported cleanly & ModalOpen blocks gameplay even over empty area
            var navEsc = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 400f, 250f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.CancelPressed);
            Require(ctx.FeedViewportNavigation(in navEsc), "CancelPressed must return true from FeedViewportNavigation");
            ctx.ModalOpen = true;
            Require(ctx.BlocksGameplayInput, "ModalOpen=true must block gameplay input even over empty background");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestHotReloadAndCorruptStylesheetDiagnostics()
    {
        string root = TempDir();
        try
        {
            string uiDir = Path.Combine(root, "UI");
            Directory.CreateDirectory(uiDir);
            string rcssPath = Path.Combine(uiDir, "Panel.rcss");
            string rmlPath = Path.Combine(uiDir, "Panel.rml");

            File.WriteAllText(rcssPath, "body, div { display: block; } body { margin: 0; width: 100%; height: 100%; } #p { width: 100px; height: 50px; background-color: #ff0000; }");
            File.WriteAllText(rmlPath, "<rml><head><link type=\"text/rcss\" href=\"Panel.rcss\" /></head><body><div id=\"p\"></div></body></rml>");

            using var ctx = new RuntimeUiContext("hotreload_test", root, 400, 300, 1.0f);
            uint docId = ctx.LoadDocument("UI/Panel.rml", showImmediately: true);
            ctx.Update(0.016);

            // Modify .rcss on disk -> PollHotReload must detect change & reload automatically!
            File.WriteAllText(rcssPath, "body, div { display: block; } body { margin: 0; width: 100%; height: 100%; } #p { width: 180px; height: 90px; background-color: #00ff00; }");
            File.SetLastWriteTimeUtc(rcssPath, DateTime.UtcNow.AddSeconds(2));
            int reloaded = ctx.PollHotReload(0.5, pollIntervalSeconds: 0.1);
            Require(reloaded == 1, $"Expected 1 reloaded document after .rcss edit, got {reloaded}");

            // Write invalid CSS property -> hot-reload must NOT crash and MUST emit diagnostic!
            File.WriteAllText(rcssPath, "body, div { display: block; } #p { totally-invalid-css-prop: 999px; background-color: #0000ff; }");
            File.SetLastWriteTimeUtc(rcssPath, DateTime.UtcNow.AddSeconds(4));
            ctx.PollHotReload(0.5, pollIntervalSeconds: 0.1);
            ctx.Update(0.016);
            Require(ctx.Diagnostics.Count > 0, "Expected readable diagnostic warning for invalid CSS property after hot-reload");
            ctx.UnloadDocument(docId);
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestUiAssetCreatorsAndSceneComponentRegistration()
    {
        string root = TempDir();
        try
        {
            UiAssetCreators.Register();
            UiAssetCreators.Register(); // idempotent in standalone process

            IAssetCreator rmlCreator = null, rcssCreator = null;
            foreach (var c in UiAssetCreators.Creators)
            {
                if (c.Descriptor.TypeId == UiAssetCreators.RmlTypeId) rmlCreator = c;
                else if (c.Descriptor.TypeId == UiAssetCreators.RcssTypeId) rcssCreator = c;
            }
            Require(rmlCreator != null && rcssCreator != null, "Missing RML or RCSS asset creator");

            string uiDir = Path.Combine(root, "UI");
            Directory.CreateDirectory(uiDir);
            byte[] rmlBytes = rmlCreator.CreateContent(new AssetCreationContext(root, "UI", "MainMenu", "UI/MainMenu.rml"));
            byte[] rcssBytes = rcssCreator.CreateContent(new AssetCreationContext(root, "UI", "MainMenu", "UI/MainMenu.rcss"));
            File.WriteAllBytes(Path.Combine(uiDir, "MainMenu.rml"), rmlBytes);
            File.WriteAllBytes(Path.Combine(uiDir, "MainMenu.rcss"), rcssBytes);
            string rmlRel = "UI/MainMenu.rml";

            // Verify generated .rml template loads cleanly in RuntimeUiContext!
            using var ctx = new RuntimeUiContext("template_verify", root, 400, 300, 1.0f);
            uint docId = ctx.LoadDocument(rmlRel, showImmediately: true);
            Require(docId != 0, "Generated .rml template failed to load in RmlUi");

            // Verify [SceneComponent("ui.document")] codec round-trip
            var registry = new SceneComponentRegistry();
            UiSceneComponents.Register(registry);
            var scene = SceneModel.Create("UiScene");
            var e = scene.AddEntity("HudEntity");
            e.AddComponent(new UiDocumentComponent
            {
                DocumentPath = "UI/MainMenu.rml",
                VisibleOnStart = true,
                BlockGameplayInput = true,
                SortOrder = 5
            }, registry);
            string sceneFile = Path.Combine(root, "UiScene.scene");
            SceneCodec.Save(scene, sceneFile);
            var decoded = SceneCodec.Load(sceneFile);
            Require(decoded.Entities[0].TryGetComponent<UiDocumentComponent>(out var comp, registry) &&
                    comp.DocumentPath == "UI/MainMenu.rml" && comp.BlockGameplayInput && comp.SortOrder == 5,
                "UiDocumentComponent SceneCodec round-trip mismatch");

            UiAssetCreators.Unregister();
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestRepeatedCreateDisposeAndPathTraversal()
    {
        string root = TempDir();
        try
        {
            for (int i = 0; i < 4; ++i)
            {
                using var ctx = new RuntimeUiContext("cycle", root, 320, 240, 1.0f);
                bool blocked = false;
                try { ctx.LoadDocument("../escape.rml"); }
                catch (InvalidDataException) { blocked = true; }
                Require(blocked, "Path traversal must throw InvalidDataException");
                ctx.Dispose();
                ctx.Dispose(); // idempotent Dispose
            }
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestReviewRegressionsFastClickSiblingWatchDeleteLinkAndExceptions()
    {
        string parent = TempDir();
        string root = Path.Combine(parent, "CAResources");
        string evilRoot = Path.Combine(parent, "CAResourcesEvil");
        Directory.CreateDirectory(Path.Combine(root, "UI"));
        Directory.CreateDirectory(evilRoot);
        try
        {
            // B2: Sibling prefix collision in RegisterWatchFile
            string evilCss = Path.Combine(evilRoot, "evil.rcss");
            File.WriteAllText(evilCss, "body { background-color: #111; }");
            string s1Css = Path.Combine(root, "UI", "S1.rcss");
            string s2Css = Path.Combine(root, "UI", "S2.rcss");
            string rmlPath = Path.Combine(root, "UI", "Panel.rml");
            File.WriteAllText(s1Css, "body, div { display: block; } #p { width: 80px; height: 40px; background-color: #4488ff; }");
            File.WriteAllText(s2Css, "body, div { display: block; } #p { width: 120px; height: 60px; background-color: #44ff88; }");
            File.WriteAllText(rmlPath,
                "<rml><head>" +
                "<link type=\"text/rcss\" href=\"S1.rcss\" />" +
                "<link type=\"text/rcss\" href=\"../../CAResourcesEvil/evil.rcss\" />" +
                "</head><body><div id=\"p\"></div></body></rml>");

            using var ctx = new RuntimeUiContext("regressions", root, 400, 300, 1.0f);
            ctx.LoadDocument("UI/Panel.rml", showImmediately: true, extraWatchRelativePaths: new[] { "../../CAResourcesEvil/evil.rcss" });
            ctx.Update(0.016);

            File.WriteAllText(evilCss, "body { background-color: #999; }");
            File.SetLastWriteTimeUtc(evilCss, DateTime.UtcNow.AddSeconds(2));
            Require(ctx.PollHotReload(0.5, pollIntervalSeconds: 0.1) == 0,
                "B2 regression: editing sibling CAResourcesEvil file must NOT trigger hot-reload watch!");

            // NB3a: Deleting a watched .rcss must trigger hot-reload
            File.Delete(s1Css);
            Require(ctx.PollHotReload(0.5, pollIntervalSeconds: 0.1) == 1,
                "NB3 regression: deleting watched S1.rcss must trigger hot-reload!");

            // NB3b: Dynamically adding a newly-linked single-quoted .rcss after reload must be watched
            File.WriteAllText(rmlPath,
                "<rml><head><link type='text/rcss' href='S2.rcss' /></head><body><div id='p'></div></body></rml>");
            File.SetLastWriteTimeUtc(rmlPath, DateTime.UtcNow.AddSeconds(4));
            Require(ctx.PollHotReload(0.5, pollIntervalSeconds: 0.1) == 1,
                "NB3 regression: editing Panel.rml to add S2.rcss must reload");

            File.WriteAllText(s2Css, "body, div { display: block; } #p { width: 140px; height: 70px; background-color: #ff8844; }");
            File.SetLastWriteTimeUtc(s2Css, DateTime.UtcNow.AddSeconds(6));
            Require(ctx.PollHotReload(0.5, pollIntervalSeconds: 0.1) == 1,
                "NB3 regression: newly linked S2.rcss was not watched after reload!");

            // NB3c: Empty/whitespace .rml save must NOT unload valid document
            File.WriteAllText(rmlPath, "   \r\n\t  ");
            File.SetLastWriteTimeUtc(rmlPath, DateTime.UtcNow.AddSeconds(8));
            Require(ctx.PollHotReload(0.5, pollIntervalSeconds: 0.1) == 0,
                "NB3 regression: whitespace-only RML must refuse reload and preserve existing document");

            // B4 & NB4: Single-frame fast click (LeftPressed | LeftReleased in same frame) + exception resilience across multiple queued events
            int fastClicks = 0;
            bool secondRan = false;
            var model = ctx.CreateDataModel("fast")
                .BindString("label", "init")
                .BindAction("hit", _ => fastClicks++)
                .BindAction("boom", _ => throw new InvalidOperationException("intentional test exception"))
                .BindAction("after", _ => secondRan = true)
                .Seal();
            ctx.LoadDocumentFromMemory("""
                <rml><head><style>
                  body, button { display: block; }
                  body { margin: 0; width: 100%; height: 100%; }
                  #b1 { position: absolute; left: 10px; top: 10px; width: 100px; height: 40px; }
                  #b2 { position: absolute; left: 120px; top: 10px; width: 100px; height: 40px; }
                  #b3 { position: absolute; left: 230px; top: 10px; width: 100px; height: 40px; }
                </style></head>
                <body data-model="fast">
                  <button id="b1" data-event-click="hit()">Hit</button>
                  <button id="b2" data-event-click="boom()">Boom</button>
                  <button id="b3" data-event-click="after()">After</button>
                </body></rml>
                """, showImmediately: true);
            ctx.Update(0.016);

            // B4: Single-frame fast click on #b1
            var fastNav = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 50f, 25f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftReleased);
            ctx.FeedViewportNavigation(in fastNav);
            ctx.Update(0.016);
            Require(fastClicks == 1, $"B4 regression: single-frame fast click did not trigger action (fastClicks={fastClicks})");

            // NB4: Queue both #b2 (throws) and #b3 (succeeds) in same tick -> #b3 must STILL run and exception must propagate
            var click2 = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 160f, 25f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftReleased);
            var click3 = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 270f, 25f,
                ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftReleased);
            ctx.FeedViewportNavigation(in click2);
            ctx.FeedViewportNavigation(in click3);
            bool caught = false;
            try { ctx.Update(0.016); }
            catch (InvalidOperationException ex) when (ex.Message == "intentional test exception") { caught = true; }
            Require(caught && secondRan, $"NB4 regression: handler exception blocked subsequent queued event (caught={caught}, secondRan={secondRan})");
            model.SetString("label", "post-exception-ok");
            ctx.Update(0.016);
        }
        finally
        {
            Directory.Delete(parent, true);
        }
    }

    private static void TestAssetHotReloadHubPushReload()
    {
        string root = TempDir();
        try
        {
            Directory.CreateDirectory(Path.Combine(root, "UI"));
            string rmlPath = Path.Combine(root, "UI", "PushTest.rml");
            File.WriteAllText(rmlPath,
                "<rml><head><style>body, div { display: block; } #box { width: 100px; height: 40px; background-color: #ff2222; }</style></head><body><div id=\"box\">A</div></body></rml>");

            using var ctx = new RuntimeUiContext("pkg_push", root, 320, 180, 1.0f);
            ctx.LoadDocument("UI/PushTest.rml", showImmediately: true);
            ctx.Update(0.016);
            var statsBefore = ctx.GetStats();

            // Modify on disk and push via AssetHotReloadHub WITHOUT calling PollHotReload!
            File.WriteAllText(rmlPath,
                "<rml><head><style>body, div { display: block; } #box { width: 220px; height: 90px; background-color: #22cc44; } #extra { width: 50px; height: 20px; background-color: #2244ff; }</style></head><body><div id=\"box\">B</div><div id=\"extra\">C</div></body></rml>");
            AssetHotReloadHub.PublishOnMainThread(new[] { "UI/PushTest.rml" }, Array.Empty<string>());
            ctx.Update(0.016);
            var statsAfter = ctx.GetStats();
            Require(statsAfter.LoadedDocuments == 1 && statsAfter.LiveGeometries >= statsBefore.LiveGeometries,
                $"AssetHotReloadHub push reload did not keep document healthy (before={statsBefore.LiveGeometries}, after={statsAfter.LiveGeometries})");
            // Because AssetHotReloadHub already reloaded the document and rebuilt its watched file stamps,
            // an immediate PollHotReload must find 0 pending changes (proving push reload actually ran!).
            Require(ctx.PollHotReload(0.5, pollIntervalSeconds: 0.1) == 0,
                "Expected PollHotReload to return 0 immediately after AssetHotReloadHub push reload");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestDefaultShaderParityAndRenderToTargetGuards()
    {
        // Walk up from BaseDirectory to locate repository root containing Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang
        DirectoryInfo dir = new(AppContext.BaseDirectory);
        string pkgShader = null;
        string sampleShader = null;
        while (dir != null)
        {
            string candidate = Path.Combine(dir.FullName, "Packages", "RuntimeUI", "Resources", "Shaders", "RuntimeUi.slang");
            if (File.Exists(candidate))
            {
                pkgShader = candidate;
                sampleShader = Path.Combine(dir.FullName, "Samples", "PhysicsSandbox3D", "CAResources", "Shaders", "RuntimeUi.slang");
                break;
            }
            dir = dir.Parent;
        }
        Require(pkgShader != null && File.Exists(pkgShader),
            "Missing single-source-of-truth Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang");
        Require(sampleShader != null && File.Exists(sampleShader),
            "Missing Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang");

        byte[] pkgBytes = File.ReadAllBytes(pkgShader);
        byte[] sampleBytes = File.ReadAllBytes(sampleShader);
        Require(pkgBytes.Length > 0, "Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang must not be empty");
        Require(pkgBytes.AsSpan().SequenceEqual(sampleBytes),
            "Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang and Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang must be byte-identical");

        // Verify null-argument guards on RuntimeUiGpuRenderer public entry points
        using var renderer = new RuntimeUiGpuRenderer();
        bool threwFrameOverlay = false;
        try { renderer.RenderOverlay(null, null); }
        catch (ArgumentNullException) { threwFrameOverlay = true; }
        Require(threwFrameOverlay, "RenderOverlay(null, ...) must throw ArgumentNullException");

        bool threwFrameTarget = false;
        try { renderer.RenderToTarget(null, null, null, 320, 240); }
        catch (ArgumentNullException) { threwFrameTarget = true; }
        Require(threwFrameTarget, "RenderToTarget(null, ...) must throw ArgumentNullException");
    }
}
