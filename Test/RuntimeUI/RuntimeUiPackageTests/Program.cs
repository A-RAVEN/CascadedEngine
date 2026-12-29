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
        Console.WriteLine("PASS: RuntimeUiPackageTests (MVVM & two-way slider, ViewportNavigation input isolation, hot-reload & corrupt CSS diagnostics, .rml/.rcss asset creators, ui.document component, repeated Dispose)");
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
}
