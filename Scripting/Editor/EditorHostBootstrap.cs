using System;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.CefWebview;
using Scripting.Generated.Bindings.ImguiDisplay;

namespace Scripting.Managed.Editor;

/// <summary>
/// Dynamic bootstrap registered by Scripting.Managed.EditorHostBridge when Scripting.Editor.dll loads.
/// Also provides zero-allocation conversions between ImGui SceneViewRect and pure-runtime ViewportInputState.
/// </summary>
internal static unsafe class EditorHostBootstrap
{
    private static readonly BridgeImpl s_instance = new();

    internal static void Register()
    {
        EditorHostBridge.Register(s_instance);
    }

    internal static ViewportInputState ToViewportInput(SceneViewRect r) => new()
    {
        x = r.x,
        y = r.y,
        width = r.width,
        height = r.height,
        orbitX = r.orbitX,
        orbitY = r.orbitY,
        altOrbitX = r.altOrbitX,
        altOrbitY = r.altOrbitY,
        panX = r.panX,
        panY = r.panY,
        zoom = r.zoom,
        moveRight = r.moveRight,
        moveUp = r.moveUp,
        moveForward = r.moveForward,
        deltaSeconds = r.deltaSeconds,
        pointerX = r.pointerX,
        pointerY = r.pointerY,
        navFlags = r.navFlags,
    };

    private sealed class PanelEvents : CefPanelCallbackBase
    {
        private readonly string prefix;
        private readonly Action<string, object> write;
        internal PanelEvents(string key, Action<string, object> writer) { prefix = key; write = writer; }
        public override void OnFrameReady(int index) => write(prefix + "_frame", index);
        public override void OnLoadEnd(int status) => write(prefix + "_load", status);
        public override void OnConsoleMessage() => write(prefix + "_console", 1);
    }

    private sealed class UiEvents : ImGuiUIBase
    {
        private readonly Action<string, object> write;
        internal UiEvents(Action<string, object> writer) => write = writer;
        public override void OnFrame() => write("ui_frame", 1);
    }

    private sealed class BridgeImpl : IEditorHostBridge
    {
        public bool IsEditorEnabled => EditorService.Enabled;

        public void TickProbes(EngineApiMirror* api)
        {
            ImGuiBindingProbe.Tick(api);
            DockingFrameProbe.Tick(api);
            SceneViewSpikeProbe.Tick(api);
            WebViewPanelProbe.Tick(api);
            AssetBrowserProbe.Tick(api);
        }

        public void TickEditor(IWindowSystem system, ScriptRenderBackend backend, bool renderTablesBound)
            => EditorService.Tick(system, backend, renderTablesBound);

        public bool AdvanceScripts() => EditorService.AdvanceScripts();

        public GameSession AdvancePlay(IWindowSystem system, IWindow hostWindow, bool offscreen)
            => ImGuiEditorShell.AdvancePlay(system, hostWindow, offscreen);

        public bool PlayDockedActive => ImGuiEditorShell.PlayDockedActive;
        public bool GameInputAllowed => ImGuiEditorShell.GameInputAllowed;
        public RenderViewport PlayViewport => ImGuiEditorShell.PlayViewport;
        public void FinishPlay() => ImGuiEditorShell.FinishPlay();
        public double LastCefTickMs => CefPanelHost.LastTickMs;
        public void RecordConsoleLog(string text) => EditorConsoleLog.Global.RecordUnstructured(text);
        public void ClearUndoForOwner(long ownerInstance) => ImGuiEditorShell.ClearUndoForOwner(ownerInstance);
        public void CancelReimportAndWait() => EditorService.AssetReimporter?.CancelGenerationAndWait();

        public (int Imported, int CacheHits, int Skipped, int Pushed, int ManifestEntries) RunUnattendedImport(
            string projectRoot, bool pushCache)
        {
            var s = EditorAssetReimporter.RunUnattendedImport(projectRoot, pushCache);
            return (s.Imported, s.CacheHits, s.Skipped, s.Pushed, s.ManifestEntries);
        }

        public void Shutdown(string reason)
        {
            EditorService.Shutdown(reason);
            WebViewPanelProbe.Shutdown();
            AssetBrowserProbe.Shutdown();
            ImGuiEditorShell.Shutdown();
            ProjectManagerShell.Shutdown();
        }

        public bool TryRunEditorReverseRoute(EngineApiMirror* api, string phase, Action<string, object> write)
        {
            if (phase == "route-start")
            {
                ResourceProbe.BindOne(api, EngineApiBindings.CefWebview__CefPanelCallbackInterfaceId,
                    "ICefPanelCallback", ICefPanelCallbackBindings.Bind);
                ResourceProbe.BindOne(api, EngineApiBindings.ImguiDisplay__ImGuiUIInterfaceId,
                    "IImGuiUI", IImGuiUIBindings.Bind);
                write("panel", ICefPanelCallbackBindings.Create(new PanelEvents("first", write)));
                write("ui", IImGuiUIBindings.Create(new UiEvents(write)));
                return true;
            }
            if (phase == "route-reuse")
            {
                write("next", ICefPanelCallbackBindings.Create(new PanelEvents("second", write)));
                return true;
            }
            return false;
        }
    }
}
