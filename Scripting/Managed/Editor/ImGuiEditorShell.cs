using System;
using System.Globalization;
using System.IO;
using System.Text;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Bindings.ImguiDisplay;

namespace Scripting.Managed.Editor
{
    internal static unsafe class ImGuiEditorShell
    {
        /// <summary>UI 门控：`imgui` 时启用 ImGui 壳（不设 = webview 默认，零行为）。</summary>
        internal const string UiVariable = "CASCADED_EDITOR_UI";

        /// <summary>SceneView 的窗口名（与 IMGUIContext.cpp 的 DockBuilder 名单逐字一致）。</summary>
        internal const string SceneViewWindow = "SceneView";

        /// <summary>Game 视口的窗口名（与 IMGUIContext.cpp 的 DockBuilder 名单逐字一致）。</summary>
        internal const string GameViewWindow = "Game";

        /// <summary>SceneView 的 scene id：0 留给主场景（资产浏览器固定 1，Game 固定 2）。</summary>
        internal const int SceneViewSceneId = 0;
        internal const int GameViewSceneId = 2;
        private const uint SceneViewNavFocused = 1u << 1;

        internal const string HierarchyWindow = "Hierarchy";
        internal const string ConsoleWindow = "Console";
        // editor-unity-layout 1.2：Inspector 占位窗（窗口名 = IMGUIContext.cpp 的既有名单契约，不新增名单）。
        internal const string InspectorWindow = "Inspector";
        internal const string AssetBrowserWindow = CefPanelHost.WindowTitle;

        private static readonly string ReadingsVariable = "CASCADED_EDITOR_READINGS_FILE";

        // 读数文件路径在 Start 时缓存：关停可能在测试异常退出的进程收尾里发生，那时用例的环境守卫
        // 已经清掉了 `CASCADED_EDITOR_READINGS_FILE` —— 实时读环境变量会让关停读数（`shell_shutdown`/
        // `shell_udf_cleanup`）静默丢失（2026-11-30 实测：asset_* 关停块写了、shell_* 关停块没写）。
        private static string s_readingsPath = string.Empty;

        private static IImGui s_imgui;
        private static ShellUI s_uiImplementation;
        private static ulong s_uiHandle;
        private static DockingSceneTarget s_scene;
        private static DockingSceneTarget s_gameTarget;
        internal static readonly EditorSceneDocument Document = new();
        internal static GameSession AdvancePlay(Scripting.Generated.Bindings.Cawindow.IWindowSystem windows,
            Scripting.Generated.Bindings.Cawindow.IWindow host, bool offscreen)
        {
            lock (Document) return Document.Play.Advance(windows, host, offscreen);
        }

        internal static void FinishPlay(string error = null)
        {
            lock (Document) Document.Play.Finish(error);
        }
        internal static bool PlayDockedActive { get { lock (Document) return Document.Play.ActiveDocked; } }
        internal static bool GameInputAllowed =>
            s_active && s_showGameView && s_hasGameRect && s_lastGameRect.visible &&
            (s_lastGameRect.navFlags & SceneViewNavFocused) != 0;
        private static RenderViewport preview;
        private static RenderViewport s_gamePreview;
        internal static RenderViewport PlayViewport => Document.Play.Session?.Viewport;
        internal static void ReloadProject(string assembly, Action<Action> publish)
        {
            // Document access can enter the render gate. Keep this ordering on reload too.
            lock (Document)
            {
                long previousId = GameAssembly.Instance;
                GameAssembly.Reload(assembly, publish,
                    (previous, candidate) => Document.Instance?.ValidateComponents(candidate, previous),
                    () => (Document.Instance?.Snapshot(), Document.Generation));
                if (previousId != GameAssembly.Instance) EditorService.RefreshAssetDescriptions();
            }
        }

        private static readonly AssetInspector AssetsPanel = new();
        internal static readonly ReferenceFields References = new();
        internal static object Drag(EditorClient client, EditorCommand command, string root)
        {
            lock (Document)
            {
                string projectIdentity = ResolveProjectIdentity(root);
                string ticket = References.Session.RequestTicket(
                    client, projectIdentity, root, command.DetailPath, command.Gesture, command.Ticket);
                return new { ticket };
            }
        }

        private static bool IsProtectedOpenScenePath(string relativePath)
        {
            if (Document.Instance == null || !Document.HasSavedKey) return false;
            string current = Document.Key.Replace('\\', '/');
            string target = (relativePath ?? string.Empty).Replace('\\', '/').TrimEnd('/');
            var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
            return string.Equals(current, target, cmp) || current.StartsWith(target + "/", cmp);
        }

        internal static string CreateAsset(string root, EditorCommand command, bool autoCreateParent = false)
        {
            lock (Document)
            {
                if (!Active) throw new InvalidOperationException("资产编辑器未启用");
                if (Document.Play.Busy) throw new InvalidOperationException("试玩期间资产只读，不能新建");
                var creator = Assets.AssetTypeCapabilities.Find(command.TypeId, out _);
                if (creator != null)
                {
                    return Assets.AssetDatabase.Current.CreateWithCreator(root, command.Directory, command.LeafName, creator, autoCreateParent);
                }
                return Assets.AssetDatabase.Current.CreateDeclared(root, command.Directory, command.LeafName,
                    command.Generation, command.TypeId, autoCreateParent);
            }
        }

        internal static string RenameAsset(string root, string path, string newName)
        {
            lock (Document)
            {
                if (!Active) throw new InvalidOperationException("资产编辑器未启用");
                if (Document.Play.Busy) throw new InvalidOperationException("试玩期间资产只读，不能重命名");
                if (IsProtectedOpenScenePath(path))
                    throw new InvalidOperationException("不能重命名当前已打开的场景或其所在目录，请先关闭场景");
                string renamed = Assets.AssetDatabase.Current.RenameEntry(root, path, newName);
                AssetsPanel.Deselect();
                return renamed;
            }
        }

        internal static string MoveAsset(string root, string path, string targetDirectory)
        {
            lock (Document)
            {
                if (!Active) throw new InvalidOperationException("资产编辑器未启用");
                if (Document.Play.Busy) throw new InvalidOperationException("试玩期间资产只读，不能移动");
                if (IsProtectedOpenScenePath(path))
                    throw new InvalidOperationException("不能移动当前已打开的场景或其所在目录，请先关闭场景");
                string moved = Assets.AssetDatabase.Current.MoveEntry(root, path, targetDirectory);
                AssetsPanel.Deselect();
                return moved;
            }
        }

        internal static void DeleteAsset(string root, string path)
        {
            lock (Document)
            {
                if (!Active) throw new InvalidOperationException("资产编辑器未启用");
                if (Document.Play.Busy) throw new InvalidOperationException("试玩期间资产只读，不能删除");
                if (IsProtectedOpenScenePath(path))
                    throw new InvalidOperationException("不能删除当前已打开的场景或其所在目录，请先关闭场景");
                Assets.AssetDatabase.Current.DeleteEntry(root, path);
                AssetsPanel.Deselect();
            }
        }

        internal static (string FullPath, bool Revealed) RevealAsset(string root, string path)
        {
            lock (Document)
            {
                if (!Active) throw new InvalidOperationException("资产编辑器未启用");
                string full = Assets.AssetDatabase.ResolveRevealPath(root, path);
                bool quietOrTest =
                    Environment.GetEnvironmentVariable("CASCADED_EDITOR_HEADLESS") == "1" ||
                    Environment.GetEnvironmentVariable("CASCADED_TEST_OFFSCREEN") == "1" ||
                    Environment.GetEnvironmentVariable("CASCADED_EDITOR_NO_REVEAL") == "1" ||
                    Environment.GetEnvironmentVariable("CASCADED_EDITOR_AGENT") == "1";
                if (quietOrTest || !OperatingSystem.IsWindows())
                    return (full, false);
                try
                {
                    System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo
                    {
                        FileName = "explorer.exe",
                        Arguments = "/select,\"" + full + "\"",
                        UseShellExecute = true,
                    });
                    return (full, true);
                }
                catch
                {
                    return (full, false);
                }
            }
        }

        internal static string InspectAsset(string root, string key)
        {
            lock (Document)
            {
                if (!Active) throw new InvalidOperationException("资产编辑器未启用");
                return AssetsPanel.Select(root, key);
            }
        }

        internal static void RefreshReferences()
        {
            lock (Document)
            {
                References.Invalidate();
                if (Document.Instance != null) ++Document.Instance.ReferenceRevision;
            }
        }

        internal static int DocumentGeneration { get { lock (Document) return Document.Generation; } }
        internal static string ApplySceneAction(int generation, string action, string root, string path)
        {
            lock (Document)
            {
                if (!Active) throw new InvalidOperationException("场景编辑器未启用");
                var result = Document.Apply(generation, action, root, path);
                if (action == "open") s_initialSceneError = string.Empty;
                AssetsPanel.Deselect();
                return result;
            }
        }

        private static void ResetPreview()
        {
            preview?.Dispose();
            preview = null;
            s_gamePreview?.Dispose();
            s_gamePreview = null;
        }

        private static string projectShaderConsole;

        private static bool RenderDocument(out string error)
        {
            using var scope = Profiler.Scope("Editor.RenderDocument");
            bool observeLivePlay = Document.Play.ActiveDocked && Scene.SceneRuntime.Active != null;
            Scene.Scene Snapshot() => observeLivePlay
                ? Scene.SceneRuntime.Active?.Snapshot()
                : Document.Instance?.Snapshot();
            preview ??= new RenderViewport(ViewportPurpose.Preview);
            string selected = Document.Selection == "-" ? null : Document.Selection;
            Action<string> onSelect = Document.Play.Busy
                ? null
                : id => Document.SelectFromPreview(id, AssetsPanel.Deselect);
            Action<string, TransformEditPhase, float3, float3, float3> onTransformEdit = Document.Play.Busy
                ? null
                : (id, phase, pos, rot, scale) => Document.ApplyPreviewTransformEdit(id, phase, pos, rot, scale);
            int generation = observeLivePlay ? Scene.SceneRuntime.Generation : Document.Generation;
            return preview.Draw(s_scene.Target, (uint)s_scene.Width, (uint)s_scene.Height, out error,
                Snapshot, generation, Document.Play.Busy ? default : EditorHostBootstrap.ToViewportInput(s_lastSceneRect), selected, onSelect, onTransformEdit,
                CurrentSnapSettings, s_sceneCameraSpeed, Document.GetAnimationPreviewOverride(), CurrentDebugDrawOptions);
        }
        private static bool s_initialized;
        private static bool s_active;
        private static bool s_shutdown;
        private static bool s_initialSceneAttempted;
        private static string s_error = string.Empty;
        private static string s_sceneError = string.Empty;
        private static string s_gameError = string.Empty;
        private static string s_initialSceneError = string.Empty;
        private static string s_shutdownCleanup = "-";
        private static int s_frame;
        private static int s_draw;
        private static int s_sceneRenders;
        private static int s_gameRenders;
        private static int s_windowSceneView;
        private static int s_windowGame;
        private static int s_windowAsset;
        private static int s_windowHierarchy;
        private static int s_windowConsole;
        private static int s_windowInspector;
        private static SceneViewRect s_lastSceneRect;
        private static bool s_hasSceneRect;
        private static SceneViewRect s_lastGameRect;
        private static bool s_hasGameRect;
        private static string s_lastReadingsStateKey = string.Empty;
        private static bool s_showSceneView = true;
        private static bool s_showGameView = true;
        private static bool s_showHierarchy = true;
        private static bool s_showInspector = true;
        private static bool s_showAssetBrowser = true;
        private static bool s_showConsole = true;
        private static int s_focusGameFrames;
        private static int s_gamePreset;
        private static readonly string[] s_gamePresetNames = { "Free", "16:9", "16:10", "4:3", "1280x720" };
        private static bool s_fileMenuWasOpen;
        private static string s_cachedScenesRoot = string.Empty;
        private static System.Collections.Generic.List<string> s_cachedProjectScenes = new();
        private static ItemRect? s_menuFileRect;
        private static ItemRect? s_menuWindowRect;
        private static ItemRect? s_menuViewRect;
        private static ItemRect? s_menuViewAnimGraphRect;
        private static ItemRect? s_animMonitorOpenTopologyRect;
        private static ItemRect? s_animMonitorBackAssetsRect;
        private static ItemRect? s_menuSaveRect;
        private static ItemRect? s_menuCloseRect;
        private static ItemRect? s_menuProjectManagerRect;
        private static bool s_confirmProjectManager;
        private static ItemRect? s_menuWindowConsoleRect;
        private static ItemRect? s_menuWindowResetRect;
        private static ItemRect? s_menuWindowMonitorRect;
        private static readonly EngineStatsMonitor s_statsMonitor = new();
        private static bool s_showAnimMonitor;
        internal const string AnimMonitorWindow = "动画监视器##AnimMonitor";
        private static ItemRect? s_toolbarPlayRect;
        private static ItemRect? s_toolbarPauseRect;
        private static ItemRect? s_toolbarStepRect;
        private static ItemRect? s_toolbarSnapToggleRect;
        private static ItemRect? s_toolbarSnapStepRect;
        private static ItemRect? s_consoleClearRect;
        private static ItemRect? s_consoleCollapseRect;
        private static bool s_snapEnabled;
        private static int s_snapPresetIndex = 1; // 0=0.25, 1=0.5, 2=1.0
        private static float s_sceneCameraSpeed = 1.0f;
        private static bool s_debugDrawEnabled = true;
        private static bool s_debugDrawShowGrid = true;
        private static bool s_debugDrawShowLights = true;
        private static bool s_debugDrawShowColliders;
        private static bool s_debugDrawShowCameras = true;
        private static bool s_debugDrawShowSkeletons;
        private static ItemRect? s_toolbarDebugDrawRect;
        private static EditorPreferencesStore s_preferences;
        private static string s_preferencesProjectRoot = string.Empty;
        private static readonly float[] s_snapTranslatePresets = { 0.25f, 0.5f, 1.0f };
        private static readonly float[] s_snapRotatePresets = { 5.0f, 15.0f, 45.0f };
        private static readonly float[] s_snapScalePresets = { 0.05f, 0.1f, 0.25f };
        private static bool s_consoleShowInfo = true;
        private static bool s_consoleShowWarn = true;
        private static bool s_consoleShowError = true;
        private static bool s_consoleCollapse = true;
        private static string s_consoleFilter = string.Empty;
        private static string s_lastLoggedScriptStatus = string.Empty;
        private static string s_lastLoggedShaderStatus = string.Empty;
        private static ItemRect? s_gamePresetFreeRect;

        internal static ViewportSnapSettings CurrentSnapSettings =>
            new ViewportSnapSettings(
                s_snapEnabled,
                s_snapTranslatePresets[s_snapPresetIndex],
                s_snapRotatePresets[s_snapPresetIndex],
                s_snapScalePresets[s_snapPresetIndex]).Normalize();

        internal static DebugDrawOptions CurrentDebugDrawOptions =>
            new DebugDrawOptions(
                s_debugDrawEnabled,
                s_debugDrawShowGrid,
                s_debugDrawShowLights,
                s_debugDrawShowColliders,
                s_debugDrawShowCameras,
                s_debugDrawShowSkeletons);
        private static ItemRect? s_gamePreset16x9Rect;
        private static ItemRect? s_gamePreset1280x720Rect;
        private static ItemRect? s_gameModeToggleRect;
        private static int s_exportRunning;
        private static volatile string s_exportStatus = string.Empty;
        private static readonly System.Collections.Concurrent.ConcurrentQueue<string> s_pendingExportLogs = new();
        private static int s_exportProgressStep;
        private static int s_exportProgressTotal;
        private static volatile string s_exportProgressStage = string.Empty;
        private static volatile string s_exportReportSummary = string.Empty;
        private static volatile string s_exportLastOutputDir = string.Empty;
        private static bool s_publishDialogOpen;
        private static bool s_inspectorFocused;
        private static bool s_commandPaletteOpen;
        private static string s_commandPaletteFilter = string.Empty;
        private static string s_commandPaletteSelected = string.Empty;
        private static string s_commandPaletteArgs = "{}";
        private static string s_commandPaletteOutput = string.Empty;
        private static bool s_commandPaletteNeedsRefresh = true;
        private static readonly System.Collections.Generic.List<(string Name, string Source, string Description)> s_commandPaletteItems = new();
        private static Scripting.Generated.Bindings.CsScript.IProfilerControl s_profilerControl;
        private static bool s_profilerControlProbed;
        private static bool s_profilerSelfTestStarted;
        private static bool s_profilerSelfTestStopped;
        private static EditorPublishSettings s_publishDraft;
        private static string s_publishDialogProjectRoot = string.Empty;
        private static string s_publishDialogError = string.Empty;
        private static string s_publishNewAlwaysInclude = string.Empty;
        private static string s_publishNewExcludeAssembly = string.Empty;
        private static string s_publishNewIncludeModule = string.Empty;
        // ImGuiWindowFlags: NoCollapse (1<<5) | NoDocking (1<<19)
        private const int PublishDialogFlags = (1 << 5) | (1 << 19);

        internal static bool IsStandaloneExportRunning => System.Threading.Volatile.Read(ref s_exportRunning) != 0;
        internal static string LastStandaloneExportStatus => s_exportStatus;
        internal static double ExportProgressFraction
        {
            get
            {
                int total = System.Threading.Volatile.Read(ref s_exportProgressTotal);
                int step = System.Threading.Volatile.Read(ref s_exportProgressStep);
                return total > 0 ? Math.Clamp((double)step / total, 0.0, 1.0) : 0.0;
            }
        }
        internal static string ExportProgressStage => s_exportProgressStage;
        internal static string LastExportReportSummary => s_exportReportSummary;
        internal static string LastExportOutputDir => s_exportLastOutputDir;

        internal static string[] DrainExportLogsForTest()
        {
            var list = new System.Collections.Generic.List<string>();
            while (s_pendingExportLogs.TryDequeue(out string msg))
                list.Add(msg);
            return list.ToArray();
        }

        private static void DrainPendingExportLogsOnMainThread()
        {
            if (s_shutdown) return;
            while (s_pendingExportLogs.TryDequeue(out string msg))
            {
                if (!string.IsNullOrEmpty(msg))
                    Host.LogFromEditor(msg);
            }
        }

        private static string ResolveContentRoot()
        {
            if (!string.IsNullOrWhiteSpace(Document.Root)) return Document.Root;
            if (!string.IsNullOrWhiteSpace(EditorService.AssetRootCache) && Directory.Exists(EditorService.AssetRootCache))
                return EditorService.AssetRootCache;
            var registry = Host.EnsureEditorResourceFacade();
            string resRoot = registry?.GetResourceRootPath();
            if (!string.IsNullOrWhiteSpace(resRoot) && EditorService.UsesSplitAssetRoot(resRoot) && Directory.Exists(resRoot))
                return resRoot;
            if (!string.IsNullOrWhiteSpace(EditorService.ContentRootCache)) return EditorService.ContentRootCache;
            string projectRoot = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT")
                ?? Environment.GetEnvironmentVariable("CASCADED_MOUNTED_PROJECT_ROOT");
            if (!string.IsNullOrWhiteSpace(projectRoot))
            {
                string assetsDir = Path.Combine(projectRoot, "CAAssets");
                if (Directory.Exists(assetsDir)) return assetsDir;
                string candidate = Path.Combine(projectRoot, "CAResources");
                if (Directory.Exists(candidate)) return candidate;
            }
            return null;
        }

        internal static bool IsPlayBusy
        {
            get
            {
                lock (Document) return Document.Play.Busy;
            }
        }

        internal static (bool SkippedDirty, string Error) TryReloadExternalGameAsset(string relativePath)
        {
            lock (Document)
            {
                string assetRoot = ResolveContentRoot();
                AssetsPanel.TryReloadExternal(assetRoot, relativePath, out bool skippedDirty, out string diagnostic);
                return (skippedDirty, diagnostic);
            }
        }

        internal static bool CanDeleteMirrorProductAndRelease(string relativePath)
        {
            lock (Document)
            {
                if (Document.Play.Busy) return false;
                if (AssetsPanel.HasOpenDocumentForKey(relativePath)) return false;
                var db = Host.GameAssets();
                if (db != null && db.Registry.HasResource(relativePath))
                {
                    if (!db.Registry.ReleaseResource(relativePath)) return false;
                    Assets.GameResourceReload.Entries.GetOrCreateValue(db.Registry).Remove(relativePath);
                }
                return true;
            }
        }

        internal static void ClearUndoForOwner(long ownerInstance)
        {
            lock (Document) Document.ClearUndoForOwner(ownerInstance);
        }

        private static string CurrentStateKey()
        {
            string rt = s_scene == null ? "0x0" : s_scene.Width + "x" + s_scene.Height;
            string rect = s_hasSceneRect ? RectText(s_lastSceneRect) : "-";
            string gameRt = s_gameTarget == null || !s_gameTarget.Ready ? "0x0" : s_gameTarget.Width + "x" + s_gameTarget.Height;
            string gameRect = s_hasGameRect && s_lastGameRect.visible ? RectText(s_lastGameRect) : "-";
            var reimp = EditorService.AssetReimporter;
            string reimpKey = (reimp?.Active == true ? "1" : "0") + "," +
                              (reimp?.ReimportCount ?? 0) + "," +
                              (reimp?.SkippedCount ?? 0) + "," +
                              (reimp?.ErrorCount ?? 0) + "," +
                              Assets.AssetHotReloadHub.Generation;
            lock (Document)
            {
                ulong stepIdx = Document.Play.Session?.Simulation.StepIndex ?? 0UL;
                return rt + "|" + rect + "|" + gameRt + "|" + gameRect + "|" +
                       (s_hasGameRect && s_lastGameRect.visible ? "1" : "0") + "|" +
                       (GameInputAllowed ? "1" : "0") + "|" +
                       (Document.Play.DockedMode ? "docked" : "popup") + "|" + s_gamePreset + "|" +
                       Document.Key + "|" + (Document.Instance?.Entities.Count ?? 0) + "|" +
                       Document.Selection + "|" + (Document.Dirty ? "1" : "0") + "|" +
                       Document.UndoCount + "|" + Document.RedoCount + "|" +
                       (Document.Play.Busy ? "1" : "0") + "|" + (Document.Play.Paused ? "1" : "0") + "|" +
                       stepIdx + "|" + s_windowConsole + "|" +
                       (Document.PendingConfirm ? "1" : "0") + "|" + (Document.SaveAsOpen ? "1" : "0") + "|" +
                       (s_snapEnabled ? "1" : "0") + ":" + s_snapPresetIndex + "|" +
                       EditorConsoleLog.Global.Version + "|" +
                       (s_fileMenuWasOpen ? "1" : "0") + "|" + reimpKey;
            }
        }

        internal static System.Collections.Generic.Dictionary<string, object> AgentShellSnapshot()
        {
            string rt = s_scene == null
                ? "0x0"
                : s_scene.Width.ToString(CultureInfo.InvariantCulture) + "x" +
                  s_scene.Height.ToString(CultureInfo.InvariantCulture);
            string svRect = s_hasSceneRect ? RectText(s_lastSceneRect) : "-";
            string gameRt = s_gameTarget == null || !s_gameTarget.Ready
                ? "0x0"
                : s_gameTarget.Width.ToString(CultureInfo.InvariantCulture) + "x" +
                  s_gameTarget.Height.ToString(CultureInfo.InvariantCulture);
            string gameRect = s_hasGameRect && s_lastGameRect.visible ? RectText(s_lastGameRect) : "-";
            int gameVisible = s_hasGameRect && s_lastGameRect.visible ? 1 : 0;
            int gameFocused = GameInputAllowed ? 1 : 0;
            string selection;
            int play;
            int paused;
            ulong playStepIndex;
            string playMode;
            int hasDocument;
            int entityCount;
            int sceneUndo;
            int sceneRedo;
            int pendingConfirm;
            int saveAsOpen;
            string confirmSaveRect;
            string confirmDiscardRect;
            string confirmCancelRect;
            string emptyNewRect;
            string emptyOpenDefaultRect;
            string playTransformsDigest = "-";
            string hierarchyFoldRect = "-";
            int hierarchyFoldCollapsed = 0;
            string inspectorKeepWorldRect = "-";
            int inspectorKeepWorldEnabled = 1;
            lock (Document)
            {
                selection = Document.Selection ?? "-";
                play = Document.Play.Busy ? 1 : 0;
                paused = Document.Play.Paused ? 1 : 0;
                playStepIndex = Document.Play.Session?.Simulation.StepIndex ?? 0UL;
                playMode = Document.Play.DockedMode ? "docked" : "popup";
                hasDocument = Document.Instance != null ? 1 : 0;
                entityCount = Document.Instance?.Entities.Count ?? 0;
                sceneUndo = Document.UndoCount;
                sceneRedo = Document.RedoCount;
                pendingConfirm = Document.PendingConfirm ? 1 : 0;
                saveAsOpen = Document.SaveAsOpen ? 1 : 0;
                confirmSaveRect = Document.ConfirmSaveRect is { } cs ? ItemRectText(cs) : "-";
                confirmDiscardRect = Document.ConfirmDiscardRect is { } cd ? ItemRectText(cd) : "-";
                confirmCancelRect = Document.ConfirmCancelRect is { } cc ? ItemRectText(cc) : "-";
                emptyNewRect = Document.EmptyNewSceneRect is { } en ? ItemRectText(en) : "-";
                emptyOpenDefaultRect = Document.EmptyOpenDefaultRect is { } eo ? ItemRectText(eo) : "-";
                hierarchyFoldRect = Document.FirstHierarchyFoldRect is { } hf ? ItemRectText(hf) : "-";
                hierarchyFoldCollapsed = Document.FirstHierarchyFoldCollapsed ? 1 : 0;
                inspectorKeepWorldRect = Document.InspectorKeepWorldRect is { } ikw ? ItemRectText(ikw) : "-";
                inspectorKeepWorldEnabled = Document.KeepWorldOnReparent ? 1 : 0;
                if (Document.Play.Busy && Scene.SceneRuntime.Active is { } activePlayScene)
                {
                    ulong h = 14695981039346656037UL;
                    foreach (var entity in activePlayScene.Entities)
                    {
                        var p = entity.Transform.Position;
                        var r3 = entity.Transform.Rotation;
                        h = (h ^ (uint)BitConverter.SingleToInt32Bits(p.x)) * 1099511628211UL;
                        h = (h ^ (uint)BitConverter.SingleToInt32Bits(p.y)) * 1099511628211UL;
                        h = (h ^ (uint)BitConverter.SingleToInt32Bits(p.z)) * 1099511628211UL;
                        h = (h ^ (uint)BitConverter.SingleToInt32Bits(r3.x)) * 1099511628211UL;
                        h = (h ^ (uint)BitConverter.SingleToInt32Bits(r3.y)) * 1099511628211UL;
                        h = (h ^ (uint)BitConverter.SingleToInt32Bits(r3.z)) * 1099511628211UL;
                    }
                    playTransformsDigest = h.ToString("x16", CultureInfo.InvariantCulture);
                }
            }
            return new System.Collections.Generic.Dictionary<string, object>(StringComparer.Ordinal)
            {
                ["shell_scene_rt"] = rt,
                ["shell_rect_sceneview"] = svRect,
                ["shell_window_game"] = s_windowGame,
                ["shell_window_console"] = s_windowConsole,
                ["shell_rect_game"] = gameRect,
                ["shell_game_rt"] = gameRt,
                ["shell_game_renders"] = s_gameRenders,
                ["shell_game_visible"] = gameVisible,
                ["shell_game_focused"] = gameFocused,
                ["scene_play_mode"] = playMode,
                ["game_aspect_preset"] = s_gamePresetNames[s_gamePreset],
                ["game_preset_free_rect"] = s_gamePresetFreeRect is { } gpf ? ItemRectText(gpf) : "-",
                ["game_preset_16_9_rect"] = s_gamePreset16x9Rect is { } gp169 ? ItemRectText(gp169) : "-",
                ["game_preset_1280x720_rect"] = s_gamePreset1280x720Rect is { } gp720 ? ItemRectText(gp720) : "-",
                ["game_mode_toggle_rect"] = s_gameModeToggleRect is { } gmt ? ItemRectText(gmt) : "-",
                ["scene_selection"] = selection,
                ["scene_play"] = play,
                ["scene_paused"] = paused,
                ["scene_play_step_index"] = playStepIndex,
                ["scene_has_document"] = hasDocument,
                ["scene_entity_count"] = entityCount,
                ["scene_entities"] = entityCount,
                ["scene_undo"] = sceneUndo,
                ["scene_redo"] = sceneRedo,
                ["scene_pending_confirm"] = pendingConfirm,
                ["scene_save_as_open"] = saveAsOpen,
                ["scene_play_transforms_digest"] = playTransformsDigest,
                ["dpi_scale"] = Host.MainWindowDpiScale(),
                ["toolbar_play_rect"] = s_toolbarPlayRect is { } tpr ? ItemRectText(tpr) : "-",
                ["toolbar_pause_rect"] = s_toolbarPauseRect is { } tpar ? ItemRectText(tpar) : "-",
                ["toolbar_step_rect"] = s_toolbarStepRect is { } tsr ? ItemRectText(tsr) : "-",
                ["toolbar_snap_toggle_rect"] = s_toolbarSnapToggleRect is { } tstr ? ItemRectText(tstr) : "-",
                ["toolbar_snap_step_rect"] = s_toolbarSnapStepRect is { } tssr ? ItemRectText(tssr) : "-",
                ["scene_snap_enabled"] = s_snapEnabled ? 1 : 0,
                ["scene_snap_step"] = s_snapTranslatePresets[s_snapPresetIndex].ToString("0.##", CultureInfo.InvariantCulture),
                ["console_clear_rect"] = s_consoleClearRect is { } cclr ? ItemRectText(cclr) : "-",
                ["console_collapse_rect"] = s_consoleCollapseRect is { } ccolr ? ItemRectText(ccolr) : "-",
                ["console_collapse_enabled"] = s_consoleCollapse ? 1 : 0,
                ["console_entry_count"] = EditorConsoleLog.Global.GetCounts().Total,
                ["hierarchy_fold_rect"] = hierarchyFoldRect,
                ["hierarchy_fold_collapsed"] = hierarchyFoldCollapsed,
                ["inspector_keep_world_rect"] = inspectorKeepWorldRect,
                ["inspector_keep_world_enabled"] = inspectorKeepWorldEnabled,
                ["inspector_focused"] = s_inspectorFocused ? 1 : 0,
                ["menu_file_rect"] = s_menuFileRect is { } mfr ? ItemRectText(mfr) : "-",
                ["menu_window_rect"] = s_menuWindowRect is { } mwr ? ItemRectText(mwr) : "-",
                ["menu_view_rect"] = s_menuViewRect is { } mvr ? ItemRectText(mvr) : "-",
                ["menu_view_anim_graph_rect"] = s_menuViewAnimGraphRect is { } mvgr ? ItemRectText(mvgr) : "-",
                ["anim_monitor_open_topology_rect"] = s_animMonitorOpenTopologyRect is { } amot ? ItemRectText(amot) : "-",
                ["anim_monitor_back_assets_rect"] = s_animMonitorBackAssetsRect is { } amba ? ItemRectText(amba) : "-",
                ["menu_save_rect"] = s_menuSaveRect is { } msr ? ItemRectText(msr) : "-",
                ["menu_close_rect"] = s_menuCloseRect is { } mcr ? ItemRectText(mcr) : "-",
                ["menu_project_manager_rect"] = s_menuProjectManagerRect is { } mpm ? ItemRectText(mpm) : "-",
                ["menu_window_console_rect"] = s_menuWindowConsoleRect is { } mwc ? ItemRectText(mwc) : "-",
                ["menu_window_reset_rect"] = s_menuWindowResetRect is { } mwrst ? ItemRectText(mwrst) : "-",
                ["menu_window_monitor_rect"] = s_menuWindowMonitorRect is { } mwm ? ItemRectText(mwm) : "-",
                ["monitor_open"] = s_statsMonitor.IsOpen ? 1 : 0,
                ["monitor_paused"] = s_statsMonitor.IsPaused ? 1 : 0,
                ["monitor_samples"] = s_statsMonitor.SampleCount,
                ["monitor_selected"] = s_statsMonitor.SelectedIndex,
                ["monitor_chart_rect"] = s_statsMonitor.LastChartRect is { } mcr2 ? ItemRectText(mcr2) : "-",
                ["monitor_first_behavior_rect"] = s_statsMonitor.LastFirstBehaviorRowRect is { } mfbr ? ItemRectText(mfbr) : "-",
                ["monitor_gpu_status"] = s_statsMonitor.LatestGpuMemoryStatus,
                ["confirm_save_rect"] = confirmSaveRect,
                ["confirm_discard_rect"] = confirmDiscardRect,
                ["confirm_cancel_rect"] = confirmCancelRect,
                ["empty_new_scene_rect"] = emptyNewRect,
                ["empty_open_default_rect"] = emptyOpenDefaultRect,
                ["asset_watch_active"] = EditorService.AssetReimporter?.Active == true ? 1 : 0,
                ["asset_reimport_count"] = EditorService.AssetReimporter?.ReimportCount ?? 0L,
                ["asset_reimport_skipped"] = EditorService.AssetReimporter?.SkippedCount ?? 0L,
                ["asset_reimport_errors"] = EditorService.AssetReimporter?.ErrorCount ?? 0L,
                ["asset_hot_reload_gen"] = Assets.AssetHotReloadHub.Generation,
                ["asset_last_error"] = EditorService.AssetReimporter?.LastError ?? "-",
            };
        }

        private static string ItemRectText(ItemRect rect)
        {
            return rect.x.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.y.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.width.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.height.ToString("F2", CultureInfo.InvariantCulture);
        }

        /// <summary>实现类：C++ 门控帧路径每帧调用一次（主线程）。</summary>
        private sealed class ShellUI : ImGuiUIBase
        {
            public override void OnFrame()
            {
                using var scope = Profiler.Scope("Editor.OnFrame");
                ++s_frame;
                try
                {
                    Draw();
                }
                catch (Exception ex)
                {
                    // OnFrame 是反向代理回调：托管异常穿到 C++ 未捕获会终止进程（与既有探针同一原则）。
                    s_error = "E_EDITOR_SHELL_ONFRAME：OnFrame 异常：" + ex.GetType().Name + ":" + ex.Message;
                }
                string stateKey = CurrentStateKey();
                bool stateChanged = !string.Equals(stateKey, s_lastReadingsStateKey, StringComparison.Ordinal);
                if (!EditorService.FrameReadingsDue && !stateChanged) return;
                s_lastReadingsStateKey = stateKey;
                try
                {
                    using var readings = Profiler.Scope("Editor.ShellReadings");
                    WriteBlock();
                }
                catch (Exception ex)
                {
                    s_error = "E_EDITOR_SHELL_READINGS：OnFrame 读数异常：" + ex.GetType().Name + ":" + ex.Message;
                }
            }
        }

        /// <summary>UI 门控（不区分大小写）：只有 `imgui` 启用。</summary>
        internal static bool Enabled =>
            string.Equals(Environment.GetEnvironmentVariable(UiVariable), "imgui", StringComparison.OrdinalIgnoreCase);

        /// <summary>壳已启动（读数通道 / 资产面板可用）。</summary>
        internal static bool Active => s_active;

        internal static string LastError => s_error;

        /// <summary>本壳是否处于嵌入资产面板模式（沿用旧判据的名字，语义 = CEF 面板活跃）。</summary>
        internal static bool EmbeddedAssetPanel => s_active && CefPanelHost.Active;

        /// <summary>
        /// 启动壳（由 `EditorService` 在 UI=imgui 且状态机进入运行态时调用一次）：绑定 IImGui / IImGuiUI
        /// 反向表、造 IImGuiUI 反向实现并写句柄、建 SceneView 外部纹理、把资产面板切到嵌入模式。
        /// 失败写命名错误码并保持 `Active=false`（EditorService 据此禁用服务，不静默降级）。
        /// </summary>
        internal static void Start(ScriptRenderBackend backend)
        {
            if (!Enabled || s_initialized)
            {
                return;
            }
            s_initialized = true;
            // 读数路径**在启动时缓存**：关停可能发生在用例环境守卫之后（进程收尾），实时读环境变量会是空串。
            s_readingsPath = Environment.GetEnvironmentVariable(ReadingsVariable) ?? string.Empty;
            try
            {
                if (backend == null)
                {
                    s_error = "E_EDITOR_SHELL_BACKEND：渲染后端糖层为空（SceneView 外部纹理无法建）";
                    return;
                }
                EngineApiMirror* api = Host.EngineApi();
                if (api == null)
                {
                    s_error = "E_EDITOR_SHELL_API：引擎函数表未就绪";
                    return;
                }
                BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiInterfaceId, "IImGui",
                    table => IImGuiBindings.Bind(table), out void* imguiInstance);
                s_imgui = new IImGui(new IImGuiLease { Self = imguiInstance });
                BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiUIInterfaceId, "IImGuiUI",
                    table => IImGuiUIBindings.Bind(table), out _);
                s_uiImplementation = new ShellUI();
                s_uiHandle = IImGuiUIBindings.Create(s_uiImplementation);
                Write("shell_ui_handle=" + s_uiHandle.ToString(CultureInfo.InvariantCulture));
                Write("shell_ui_created=1");
                s_scene = new DockingSceneTarget(backend);
                if (!s_scene.EnsureSize(DockingSceneTarget.InitialSize, DockingSceneTarget.InitialSize,
                        out string sceneError))
                {
                    s_sceneError = "E_EDITOR_SHELL_SCENE：" + sceneError;
                    s_scene.Dispose();
                    s_scene = null;
                }
                // Game 视口离屏目标（ED-04）：延迟到 Game 页签首次可见时再分配纹理，默认隐藏零 GPU 开销。
                s_gameTarget = new DockingSceneTarget(backend);
                // 资产浏览器面板：CEF 实时帧（cef-realtime-web-panel 3.2）。失败时面板画显式错误态。
                CefPanelHost.Start(s_imgui, ReadingsPath());
                s_active = true;
                s_initialSceneAttempted = false;
                s_initialSceneError = string.Empty;
                Environment.SetEnvironmentVariable("CASCADED_EDITOR_UI_HANDLE",
                    s_uiHandle.ToString(CultureInfo.InvariantCulture));
                RegisterEditorCommands();
                Write("shell_asset_source=cef");
                Host.LogFromEditor("[ImGui 壳] 已启动：SceneView(id=" + SceneViewSceneId + ") + CEF 资产浏览器(id=" +
                                   CefPanelHost.SceneId + ") + Hierarchy/Console/Inspector 占位；IImGuiUI 句柄 " + s_uiHandle);
            }
            catch (Exception ex)
            {
                s_error = "E_EDITOR_SHELL_START：壳启动异常：" + ex.GetType().Name + ":" + ex.Message;
                Host.LogFromEditor("[ImGui 壳] " + s_error);
            }
        }

        /// <summary>
        /// 每帧推进（编辑器服务 Tick 里调一次）：CEF 消息泵、输入转发与 oracle 轮询都由
        /// `CefPanelHost.Tick` 完成（面板的帧回调同样在它的 `Pump` 内分派）。
        /// </summary>
        internal static void Tick()
        {
            if (!s_active)
            {
                return;
            }
            CefPanelHost.Tick();
        }

        /// <summary>关闭壳（`EditorService.Shutdown` / `Host.Shutdown`，先于 hostfxr_close）：关控制器 + UDF 收尾。</summary>
        internal static void Shutdown()
        {
            if (!s_initialized)
            {
                return; // 壳没启动过：零行为（负控/未启用路径不留任何 shell_* 读数）
            }
            // 关停入口标记：区分「关停钩子没被调」与「调了但中途失败」（证据里可直接核）。
            Write("shell_shutdown_entry=1");
            if (s_shutdown)
            {
                return;
            }
            s_active = false;
            s_shutdown = true;
            s_initialSceneAttempted = false;
            s_initialSceneError = string.Empty;
            SyncPreferencesFromUi();
            s_preferences?.Flush();
            s_preferences = null;
            s_preferencesProjectRoot = string.Empty;
            s_sceneCameraSpeed = 1.0f;
            s_showSceneView = s_showGameView = s_showHierarchy = s_showInspector = s_showAssetBrowser = s_showConsole = true;
            s_focusGameFrames = 0;
            s_gamePreset = 0;
            s_hasGameRect = false;
            s_lastGameRect = default;
            s_windowGame = 0;
            s_gameRenders = 0;
            s_gameError = string.Empty;
            s_fileMenuWasOpen = false;
            s_publishDialogOpen = false;
            s_publishDraft = null;
            s_publishDialogProjectRoot = string.Empty;
            s_publishDialogError = string.Empty;
            s_publishNewAlwaysInclude = string.Empty;
            s_exportProgressStep = 0;
            s_exportProgressTotal = 0;
            s_exportProgressStage = string.Empty;
            s_exportReportSummary = string.Empty;
            s_exportLastOutputDir = string.Empty;
            s_cachedScenesRoot = string.Empty;
            s_cachedProjectScenes.Clear();
            s_snapEnabled = false;
            s_debugDrawEnabled = true;
            s_debugDrawShowGrid = true;
            s_debugDrawShowLights = true;
            s_debugDrawShowColliders = false;
            s_debugDrawShowCameras = true;
            s_debugDrawShowSkeletons = false;
            s_snapPresetIndex = 1;
            s_consoleShowInfo = s_consoleShowWarn = s_consoleShowError = true;
            s_consoleCollapse = true;
            if (s_profilerControl != null)
            {
                s_profilerControl.Dispose();
                s_profilerControl = null;
            }
            s_profilerControlProbed = false;
            s_profilerSelfTestStarted = false;
            s_profilerSelfTestStopped = false;
            s_inspectorFocused = false;
            s_showAnimMonitor = false;
            s_statsMonitor.Shutdown();
            s_commandPaletteOpen = false;
            s_commandPaletteFilter = string.Empty;
            s_commandPaletteSelected = string.Empty;
            s_commandPaletteArgs = "{}";
            s_commandPaletteOutput = string.Empty;
            s_commandPaletteItems.Clear();
            s_commandPaletteNeedsRefresh = true;
            EngineCommands.UnregisterOwner("editor.shell");
            s_consoleFilter = string.Empty;
            s_lastLoggedScriptStatus = string.Empty;
            s_lastLoggedShaderStatus = string.Empty;
            s_consoleClearRect = null;
            s_consoleCollapseRect = null;
            EditorConsoleLog.Global.Clear();
            Environment.SetEnvironmentVariable("CASCADED_EDITOR_UI_HANDLE", null);
            FinishPlay();
            lock (Document) { References.Begin(null, null, null); References.ResetSession(); AssetsPanel.Shutdown(); }
            // 资产面板：CEF 关浏览器 + CDP 断开（读数 cef_closed/cef_browser_closed 由面板自己写）。
            CefPanelHost.Shutdown();
            s_shutdownCleanup = CefPanelHost.Active ? "cef-shutdown-partial" : "cef-closed";
            if (s_gameTarget != null)
            {
                s_gamePreview?.Dispose();
                s_gamePreview = null;
                s_gameTarget.Dispose();
                s_gameTarget = null;
            }
            if (s_scene != null)
            {
                ResetPreview();
                s_scene.Dispose();
                s_scene = null;
            }
            WriteBlock();
            Host.LogFromEditor("[ImGui 壳] 已关闭（资产面板收尾：" + s_shutdownCleanup + "）");
        }

        // ------------------------------------------------------------------------------------
        // OnFrame：画四个窗（D3）
        // ------------------------------------------------------------------------------------

        private static void TryOpenInitialScene()
        {
            if (s_initialSceneAttempted || !s_active) return;
            s_initialSceneAttempted = true;
            string initialScene = Environment.GetEnvironmentVariable("CASCADED_EDITOR_INITIAL_SCENE");
            if (string.IsNullOrWhiteSpace(initialScene)) return;
            string contentRoot = ResolveContentRoot();
            if (string.IsNullOrWhiteSpace(contentRoot))
            {
                string projectRoot = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT")
                    ?? Environment.GetEnvironmentVariable("CASCADED_MOUNTED_PROJECT_ROOT");
                if (string.IsNullOrWhiteSpace(projectRoot)) return;
                string assetsDir = Path.Combine(projectRoot, "CAAssets");
                contentRoot = Directory.Exists(assetsDir) ? assetsDir : Path.Combine(projectRoot, "CAResources");
            }
            string trimmed = initialScene.Trim();
            try
            {
                string message = ApplySceneAction(DocumentGeneration, "open", contentRoot, trimmed);
                Host.LogFromEditor($"[ImGui 壳] 已自动打开初始场景：{trimmed}（{message}）");
            }
            catch (Exception ex)
            {
                s_initialSceneError = "E_EDITOR_INITIAL_SCENE：" + ex.Message;
                Host.LogFromEditor($"[ImGui 壳] 打开初始场景失败（{trimmed}）：{ex.Message}");
            }
        }

        private static string ResolveEditorProjectRoot(string contentRoot = null)
        {
            string projectRoot = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT")
                ?? Environment.GetEnvironmentVariable("CASCADED_MOUNTED_PROJECT_ROOT");
            if (!string.IsNullOrWhiteSpace(projectRoot)) return projectRoot;
            if (!string.IsNullOrWhiteSpace(contentRoot))
            {
                string trimmed = Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot));
                string leaf = Path.GetFileName(trimmed);
                if (string.Equals(leaf, "CAAssets", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(leaf, "CAResources", StringComparison.OrdinalIgnoreCase))
                    return Path.GetDirectoryName(trimmed);
            }
            return null;
        }

        private static string ResolveProjectIdentity(string root)
        {
            string projectRoot = ResolveEditorProjectRoot(root);
            if (!string.IsNullOrWhiteSpace(projectRoot))
            {
                try { return Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot)); }
                catch (Exception) { return projectRoot; }
            }
            if (string.IsNullOrWhiteSpace(root)) return string.Empty;
            try { return Path.TrimEndingDirectorySeparator(Path.GetFullPath(root)); }
            catch (Exception) { return root; }
        }

        private static void EnsurePreferencesLoaded(string contentRoot)
        {
            string projectRoot = ResolveEditorProjectRoot(contentRoot);
            if (string.IsNullOrWhiteSpace(projectRoot) || !Directory.Exists(projectRoot)) return;
            string normalized;
            try { normalized = Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot)); }
            catch (Exception) { return; }
            if (s_preferences != null &&
                string.Equals(s_preferencesProjectRoot, normalized, OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal))
                return;
            s_preferences?.Flush();
            s_preferencesProjectRoot = normalized;
            s_preferences = EditorPreferencesStore.Open(normalized);
            var data = s_preferences.Current;
            s_snapEnabled = data.SnapEnabled;
            s_snapPresetIndex = Math.Clamp(data.SnapPresetIndex, 0, s_snapTranslatePresets.Length - 1);
            s_sceneCameraSpeed = ViewportNavigation.NormalizeCameraSpeed(data.SceneCameraSpeed);
            s_consoleShowInfo = data.ConsoleShowInfo;
            s_consoleShowWarn = data.ConsoleShowWarn;
            s_consoleShowError = data.ConsoleShowError;
            s_consoleCollapse = data.ConsoleCollapse;
            s_consoleFilter = data.ConsoleFilter ?? string.Empty;
            lock (Document) Document.KeepWorldOnReparent = data.KeepWorldOnReparent;
            s_showSceneView = data.ShowSceneView;
            s_showGameView = data.ShowGameView;
            s_showHierarchy = data.ShowHierarchy;
            s_showInspector = data.ShowInspector;
            s_showAssetBrowser = data.ShowAssetBrowser;
            s_showConsole = data.ShowConsole;
            s_debugDrawEnabled = data.DebugDrawEnabled;
            s_debugDrawShowGrid = data.DebugDrawShowGrid;
            s_debugDrawShowLights = data.DebugDrawShowLights;
            s_debugDrawShowColliders = data.DebugDrawShowColliders;
            s_debugDrawShowCameras = data.DebugDrawShowCameras;
            s_debugDrawShowSkeletons = data.DebugDrawShowSkeletons;
            if (!string.IsNullOrEmpty(s_preferences.LastWarning))
            {
                string warning = "编辑器偏好已安全降级：" + s_preferences.LastWarning;
                EditorConsoleLog.Global.Record(EditorLogLevel.Warning, "Prefs", warning);
                Host.LogFromEditor("[偏好] " + warning);
            }
        }

        private static EditorPreferencesData CapturePreferences()
        {
            bool keepWorld;
            lock (Document) keepWorld = Document.KeepWorldOnReparent;
            return new EditorPreferencesData
            {
                SchemaVersion = EditorPreferencesData.CurrentSchemaVersion,
                SnapEnabled = s_snapEnabled,
                SnapPresetIndex = Math.Clamp(s_snapPresetIndex, 0, s_snapTranslatePresets.Length - 1),
                SceneCameraSpeed = ViewportNavigation.NormalizeCameraSpeed(s_sceneCameraSpeed),
                ConsoleShowInfo = s_consoleShowInfo,
                ConsoleShowWarn = s_consoleShowWarn,
                ConsoleShowError = s_consoleShowError,
                ConsoleCollapse = s_consoleCollapse,
                ConsoleFilter = s_consoleFilter ?? string.Empty,
                KeepWorldOnReparent = keepWorld,
                ShowSceneView = s_showSceneView,
                ShowGameView = s_showGameView,
                ShowHierarchy = s_showHierarchy,
                ShowInspector = s_showInspector,
                ShowAssetBrowser = s_showAssetBrowser,
                ShowConsole = s_showConsole,
                DebugDrawEnabled = s_debugDrawEnabled,
                DebugDrawShowGrid = s_debugDrawShowGrid,
                DebugDrawShowLights = s_debugDrawShowLights,
                DebugDrawShowColliders = s_debugDrawShowColliders,
                DebugDrawShowCameras = s_debugDrawShowCameras,
                DebugDrawShowSkeletons = s_debugDrawShowSkeletons,
            };
        }

        private static void SyncPreferencesFromUi()
        {
            if (s_preferences == null) return;
            long now = Environment.TickCount64;
            s_preferences.Update(CapturePreferences(), now);
            s_preferences.Tick(now);
        }

        /// <summary>
        /// Routes a released cross-panel asset drop that was not consumed by a hovered Inspector reference field.
        /// Priority: hovered Hierarchy entity row -> Hierarchy root drop area / SceneView viewport.
        /// </summary>
        internal static bool RouteReleasedAssetDrop(ReleasedAssetDrop drop, string hoveredEntityId,
            bool hierarchyRootHovered, bool sceneViewHovered)
        {
            if (drop == null) return false;
            bool hasRowTarget = !string.IsNullOrWhiteSpace(hoveredEntityId);
            if (!hasRowTarget && !hierarchyRootHovered && !sceneViewHovered) return false;
            lock (Document)
            {
                bool accepted = Document.DropAssetFromBrowser(drop.AssetRoot, drop.Path, hasRowTarget ? hoveredEntityId : null);
                if (accepted) AssetsPanel.Deselect();
                return accepted;
            }
        }

        private static void StartStandaloneExportAsync()
        {
            string projectRoot = ResolveEditorProjectRoot();
            string outputOverride = Environment.GetEnvironmentVariable("CASCADED_EDITOR_EXPORT_OUTPUT");
            EditorPublishSettings settings = null;
            string settingsError = null;
            if (!string.IsNullOrWhiteSpace(projectRoot) && Directory.Exists(projectRoot))
            {
                settings = EditorPublishSettings.Load(projectRoot, out settingsError);
                if (string.IsNullOrEmpty(settingsError)) settingsError = settings.Validate(projectRoot);
            }
            if (!string.IsNullOrEmpty(settingsError))
            {
                string err = "[导出失败] 发布设置校验失败：" + settingsError.Replace("\n", "；");
                s_exportStatus = err;
                Host.LogFromEditor(err);
                return;
            }
            _ = RunStandaloneExportAsync(projectRoot, outputOverride, backend: null, buildDirOverride: null, emitStartLog: true, settings: settings);
        }

        private static void OpenPublishSettingsDialog(string contentRoot)
        {
            string projectRoot = ResolveEditorProjectRoot(contentRoot);
            s_publishNewAlwaysInclude = string.Empty;
            if (string.IsNullOrWhiteSpace(projectRoot) || !Directory.Exists(projectRoot))
            {
                s_publishDraft = new EditorPublishSettings();
                s_publishDialogProjectRoot = string.Empty;
                s_publishDialogError = "无法定位当前工程根目录";
                s_publishDialogOpen = true;
                return;
            }
            s_publishDialogProjectRoot = projectRoot;
            s_publishDraft = EditorPublishSettings.Load(projectRoot, out string loadError);
            s_publishDialogError = loadError ?? string.Empty;
            if (string.IsNullOrEmpty(s_publishDialogError))
                s_publishDialogError = s_publishDraft.Validate(projectRoot) ?? string.Empty;
            s_publishDialogOpen = true;
        }

        private static void OpenPublishDirectory(string directory)
        {
            if (string.IsNullOrWhiteSpace(directory) || !Directory.Exists(directory))
            {
                Host.LogFromEditor("[发布设置] 发布目录尚不存在：" + (directory ?? string.Empty));
                return;
            }
            bool quiet = Environment.GetEnvironmentVariable("CASCADED_EDITOR_HEADLESS") == "1" ||
                         Environment.GetEnvironmentVariable("CASCADED_TEST_OFFSCREEN") == "1" ||
                         Environment.GetEnvironmentVariable("CASCADED_EDITOR_NO_REVEAL") == "1" ||
                         Environment.GetEnvironmentVariable("CASCADED_EDITOR_AGENT") == "1";
            Host.LogFromEditor("[发布设置] 打开发布目录：" + directory);
            if (quiet || !OperatingSystem.IsWindows()) return;
            try
            {
                System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo
                {
                    FileName = "explorer.exe",
                    Arguments = "\"" + directory + "\"",
                    UseShellExecute = true,
                });
            }
            catch (Exception ex)
            {
                Host.LogFromEditor("[发布设置] 打开发布目录失败：" + ex.Message);
            }
        }

        internal static System.Threading.Tasks.Task<(bool Success, string Status)> RunStandaloneExportAsync(
            string projectRoot,
            string outputDirOverride = null,
            string backend = null,
            string buildDirOverride = null,
            bool emitStartLog = false,
            EditorPublishSettings settings = null)
        {
            bool playBusy;
            lock (Document) playBusy = Document.Play.Busy;
            if (playBusy)
            {
                string err = "[导出失败] 试玩运行期间禁止导出独立游戏";
                s_exportStatus = err;
                if (emitStartLog) Host.LogFromEditor(err);
                else s_pendingExportLogs.Enqueue(err);
                return System.Threading.Tasks.Task.FromResult((false, err));
            }
            if (System.Threading.Interlocked.CompareExchange(ref s_exportRunning, 1, 0) != 0)
                return System.Threading.Tasks.Task.FromResult((false, "[导出失败] 已有导出任务正在进行中"));

            if (string.IsNullOrWhiteSpace(projectRoot) || !Directory.Exists(projectRoot))
            {
                string err = "[导出失败] 无法定位当前工程根目录";
                s_exportStatus = err;
                if (emitStartLog) Host.LogFromEditor(err);
                else s_pendingExportLogs.Enqueue(err);
                System.Threading.Volatile.Write(ref s_exportRunning, 0);
                return System.Threading.Tasks.Task.FromResult((false, err));
            }

            string normalizedProject = Path.GetFullPath(projectRoot);
            string projectName = Path.GetFileName(Path.TrimEndingDirectorySeparator(normalizedProject));
            string outputDir;
            if (!string.IsNullOrWhiteSpace(outputDirOverride))
                outputDir = Path.GetFullPath(outputDirOverride);
            else if (settings != null)
                outputDir = settings.ResolveOutputDir(normalizedProject);
            else
                outputDir = Path.Combine(normalizedProject, "Export", projectName);

            if (settings != null)
            {
                string validation = settings.Validate(normalizedProject);
                if (!string.IsNullOrEmpty(validation))
                {
                    string err = "[导出失败] 发布设置校验失败：" + validation.Replace("\n", "；");
                    s_exportStatus = err;
                    if (emitStartLog) Host.LogFromEditor(err);
                    else s_pendingExportLogs.Enqueue(err);
                    System.Threading.Volatile.Write(ref s_exportRunning, 0);
                    return System.Threading.Tasks.Task.FromResult((false, err));
                }
            }

            string assemblyDir = Path.GetDirectoryName(typeof(ImGuiEditorShell).Assembly.Location) ?? string.Empty;
            string processDir = !string.IsNullOrEmpty(Environment.ProcessPath)
                ? Path.GetDirectoryName(Environment.ProcessPath) ?? string.Empty
                : string.Empty;
            string exeDir = !string.IsNullOrEmpty(processDir) ? processDir : assemblyDir;

            string sdkRoot = GameScriptCompiler.ResolveEngineSdkRoot();
            string scriptPath = FindExportScript(sdkRoot, exeDir, assemblyDir, normalizedProject, out string workingDir);
            if (string.IsNullOrWhiteSpace(scriptPath))
            {
                string err = "[导出失败] 未找到 tools/export_standalone.py";
                s_exportStatus = err;
                if (emitStartLog) Host.LogFromEditor(err);
                else s_pendingExportLogs.Enqueue(err);
                System.Threading.Volatile.Write(ref s_exportRunning, 0);
                return System.Threading.Tasks.Task.FromResult((false, err));
            }

            string buildDir = !string.IsNullOrWhiteSpace(buildDirOverride)
                ? Path.GetFullPath(buildDirOverride)
                : (!string.IsNullOrEmpty(exeDir) ? Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(exeDir)) : null);
            bool hasBuildDir = !string.IsNullOrWhiteSpace(buildDir) && File.Exists(Path.Combine(buildDir, "bin", "CascadedPlayer.exe"));
            string startMsg = $"[导出独立游戏] 正在导出至 {outputDir} ...";
            s_exportStatus = startMsg;
            System.Threading.Volatile.Write(ref s_exportProgressStep, 0);
            System.Threading.Volatile.Write(ref s_exportProgressTotal, 0);
            s_exportProgressStage = "准备中";
            s_exportReportSummary = string.Empty;
            s_exportLastOutputDir = outputDir;
            if (emitStartLog) Host.LogFromEditor(startMsg);

            return System.Threading.Tasks.Task.Run(() =>
            {
                bool ok = false;
                string finalStatus;
                try
                {
                    var psi = new System.Diagnostics.ProcessStartInfo
                    {
                        FileName = "python",
                        UseShellExecute = false,
                        RedirectStandardOutput = true,
                        RedirectStandardError = true,
                        CreateNoWindow = true,
                        WorkingDirectory = workingDir,
                    };
                    psi.ArgumentList.Add("-u");
                    psi.ArgumentList.Add("-B");
                    psi.ArgumentList.Add(scriptPath);
                    if (settings != null)
                    {
                        var cliArgs = settings.BuildExportArguments(
                            normalizedProject,
                            outputDirOverride: outputDirOverride,
                            backendOverride: backend,
                            buildDir: hasBuildDir ? buildDir : null,
                            engineSdk: sdkRoot);
                        foreach (string arg in cliArgs) psi.ArgumentList.Add(arg);
                    }
                    else
                    {
                        psi.ArgumentList.Add("--project");
                        psi.ArgumentList.Add(normalizedProject);
                        psi.ArgumentList.Add("--output");
                        psi.ArgumentList.Add(outputDir);
                        psi.ArgumentList.Add("--backend");
                        psi.ArgumentList.Add(string.IsNullOrWhiteSpace(backend) ? "all" : backend);
                        if (!string.IsNullOrWhiteSpace(sdkRoot))
                        {
                            psi.ArgumentList.Add("--engine-sdk");
                            psi.ArgumentList.Add(sdkRoot);
                        }
                        if (hasBuildDir)
                        {
                            psi.ArgumentList.Add("--build-dir");
                            psi.ArgumentList.Add(buildDir);
                        }
                    }
                    using var proc = System.Diagnostics.Process.Start(psi)
                        ?? throw new InvalidOperationException("无法启动 python 导出脚本");
                    // Drain stderr concurrently so >4KB stderr never deadlocks on Win32 anonymous pipes.
                    var stderrTask = proc.StandardError.ReadToEndAsync();
                    string finalLine = string.Empty;
                    string line;
                    while ((line = proc.StandardOutput.ReadLine()) != null)
                    {
                        string text = line.TrimEnd('\r');
                        if (EditorPublishSettings.TryParseExportProgress(text, out int step, out int total, out string stage))
                        {
                            System.Threading.Volatile.Write(ref s_exportProgressTotal, total);
                            System.Threading.Volatile.Write(ref s_exportProgressStep, step);
                            s_exportProgressStage = stage;
                            s_pendingExportLogs.Enqueue($"[导出进度 {step}/{total}] {stage}");
                        }
                        else if (text.StartsWith("EXPORT_REPORT:", StringComparison.Ordinal))
                        {
                            s_exportReportSummary = text.Substring("EXPORT_REPORT:".Length).Trim();
                            s_pendingExportLogs.Enqueue("[导出报告] " + s_exportReportSummary);
                        }
                        else if (text.StartsWith("EXPORT OK:", StringComparison.Ordinal))
                        {
                            finalLine = text;
                        }
                        else if (!string.IsNullOrWhiteSpace(text))
                        {
                            s_pendingExportLogs.Enqueue(text);
                        }
                    }
                    string stderr = stderrTask.GetAwaiter().GetResult();
                    proc.WaitForExit();
                    if (proc.ExitCode == 0)
                    {
                        ok = true;
                        finalStatus = string.IsNullOrEmpty(finalLine) ? $"[导出成功] {outputDir}" : "[导出成功] " + finalLine;
                        int totalProgress = System.Threading.Volatile.Read(ref s_exportProgressTotal);
                        if (totalProgress > 0)
                            System.Threading.Volatile.Write(ref s_exportProgressStep, totalProgress);
                        s_exportProgressStage = "完成";
                    }
                    else
                    {
                        string err = string.IsNullOrWhiteSpace(stderr) ? finalLine : stderr;
                        finalStatus = $"[导出失败 rc={proc.ExitCode}] {(err ?? string.Empty).Trim()}";
                    }
                }
                catch (Exception ex)
                {
                    finalStatus = $"[导出失败] {ex.Message}";
                }
                finally
                {
                    System.Threading.Volatile.Write(ref s_exportRunning, 0);
                }

                s_exportStatus = finalStatus;
                // Enqueue for main-thread flush in Draw() so Task.Run never touches native Host.LogLine across shutdown.
                s_pendingExportLogs.Enqueue(finalStatus);
                return (ok, finalStatus);
            });
        }

        private static string FindExportScript(
            string sdkRoot,
            string exeDir,
            string assemblyDir,
            string projectRoot,
            out string workingDir)
        {
            static string CheckDir(string dir, out string root)
            {
                root = dir;
                if (string.IsNullOrWhiteSpace(dir)) return null;
                foreach (string folder in new[] { "tools", "Tools" })
                {
                    string cand = Path.Combine(dir, folder, "export_standalone.py");
                    if (File.Exists(cand)) return cand;
                }
                return null;
            }

            if (CheckDir(sdkRoot, out workingDir) is { } fromSdk)
                return fromSdk;

            foreach (string seed in new[] { exeDir, assemblyDir, projectRoot })
            {
                if (string.IsNullOrWhiteSpace(seed)) continue;
                string cur = Path.GetFullPath(seed);
                for (int i = 0; i < 8 && !string.IsNullOrEmpty(cur); ++i)
                {
                    if (CheckDir(cur, out workingDir) is { } found)
                        return found;
                    cur = Path.GetDirectoryName(cur);
                }
            }
            workingDir = projectRoot;
            return null;
        }

        private static void DrawMainMenuBar(string contentRoot)
        {
            s_menuFileRect = null;
            s_menuWindowRect = null;
            s_menuViewRect = null;
            s_menuViewAnimGraphRect = null;
            s_menuSaveRect = null;
            s_menuCloseRect = null;
            s_menuProjectManagerRect = null;
            s_menuWindowConsoleRect = null;
            s_menuWindowResetRect = null;
            s_menuWindowMonitorRect = null;
            bool fileMenuOpenThisFrame = false;
            if (!s_imgui.BeginMainMenuBar()) return;
            bool fileMenu = s_imgui.BeginMenu("文件", true);
            s_menuFileRect = s_imgui.LastItemRect();
            if (fileMenu)
            {
                fileMenuOpenThisFrame = true;
                if (!s_fileMenuWasOpen || !string.Equals(s_cachedScenesRoot, contentRoot ?? string.Empty, StringComparison.OrdinalIgnoreCase))
                {
                    s_cachedScenesRoot = contentRoot ?? string.Empty;
                    s_cachedProjectScenes = EditorSceneDocument.ListProjectScenes(contentRoot);
                }
                lock (Document)
                {
                    bool locked = Document.Play.Busy || Document.PendingConfirm;
                    bool hasDoc = Document.Instance != null;
                    if (s_imgui.MenuItem("新建场景", false, !locked && !string.IsNullOrWhiteSpace(contentRoot)))
                    {
                        Document.RequestNew(contentRoot);
                        AssetsPanel.Deselect();
                    }
                    if (s_imgui.BeginMenu("打开场景", !locked && !string.IsNullOrWhiteSpace(contentRoot)))
                    {
                        if (s_cachedProjectScenes.Count == 0)
                        {
                            s_imgui.MenuItem("(无 .scene 文件)", false, false);
                        }
                        else
                        {
                            foreach (string sceneRel in s_cachedProjectScenes)
                            {
                                bool isCurrent = string.Equals(Document.Key, sceneRel, StringComparison.OrdinalIgnoreCase);
                                if (s_imgui.MenuItem(sceneRel, isCurrent, true))
                                {
                                    Document.RequestOpen(contentRoot, sceneRel);
                                    AssetsPanel.Deselect();
                                }
                            }
                        }
                        s_imgui.EndMenu();
                    }
                    s_imgui.Separator();
                    bool clickSave = s_imgui.MenuItem("保存", false, !locked && hasDoc);
                    s_menuSaveRect = s_imgui.LastItemRect();
                    if (clickSave) Document.RequestSave(contentRoot);
                    if (s_imgui.MenuItem("另存为...", false, !locked && hasDoc))
                        Document.OpenSaveAsDialog(contentRoot);
                    s_imgui.Separator();
                    bool clickClose = s_imgui.MenuItem("关闭场景", false, !locked && hasDoc);
                    s_menuCloseRect = s_imgui.LastItemRect();
                    if (clickClose) Document.RequestClose();
                    s_imgui.Separator();
                    bool exporting = System.Threading.Volatile.Read(ref s_exportRunning) != 0;
                    string exportLabel = exporting ? "导出独立游戏 (进行中...)" : "导出独立游戏";
                    if (s_imgui.MenuItem(exportLabel, false, !locked && !exporting && !string.IsNullOrWhiteSpace(contentRoot)))
                        StartStandaloneExportAsync();
                    string menuProjectRoot = ResolveEditorProjectRoot(contentRoot);
                    if (s_imgui.MenuItem("发布设置与打包...", s_publishDialogOpen, !locked && !string.IsNullOrWhiteSpace(menuProjectRoot)))
                        OpenPublishSettingsDialog(contentRoot);
                    s_imgui.Separator();
                    bool clickPm = s_imgui.MenuItem("工程管理器...", false, !locked && !exporting);
                    s_menuProjectManagerRect = s_imgui.LastItemRect();
                    if (clickPm)
                    {
                        if (Document.Dirty)
                            s_confirmProjectManager = true;
                        else
                            SwitchToProjectManager();
                    }
                }
                s_imgui.EndMenu();
            }
            s_fileMenuWasOpen = fileMenuOpenThisFrame;

            if (s_imgui.BeginMenu("编辑", true))
            {
                lock (Document)
                {
                    bool locked = Document.Play.Busy || Document.PendingConfirm || Document.SaveAsOpen || Document.SaveSubSceneOpen || s_confirmProjectManager;
                    bool hasDoc = Document.Instance != null;
                    bool assetActive = AssetsPanel.Selection != "-";
                    if (assetActive)
                    {
                        if (s_imgui.MenuItem("撤销 (Ctrl+Z)", false, !locked && AssetsPanel.UndoCount > 0))
                            AssetsPanel.TryUndo();
                        if (s_imgui.MenuItem("重做 (Ctrl+Y)", false, !locked && AssetsPanel.RedoCount > 0))
                            AssetsPanel.TryRedo();
                    }
                    else
                    {
                        string undoTitle = string.IsNullOrEmpty(Document.NextUndoLabel)
                            ? "撤销 (Ctrl+Z)"
                            : $"撤销 {Document.NextUndoLabel} (Ctrl+Z)";
                        string redoTitle = string.IsNullOrEmpty(Document.NextRedoLabel)
                            ? "重做 (Ctrl+Y)"
                            : $"重做 {Document.NextRedoLabel} (Ctrl+Y)";
                        if (s_imgui.MenuItem(undoTitle, false, !locked && hasDoc && Document.UndoCount > 0))
                            Document.Undo();
                        if (s_imgui.MenuItem(redoTitle, false, !locked && hasDoc && Document.RedoCount > 0))
                            Document.Redo();
                    }
                    s_imgui.Separator();
                    Document.PruneSelection();
                    bool hasSelection = hasDoc && (Document.SelectedIds.Count > 0 ||
                        (Document.Selection != "-" && Document.Instance.FindEntity(Document.Selection) != null));
                    if (s_imgui.MenuItem("新建空实体", false, !locked && hasDoc))
                    {
                        Document.CreateEmptyEntity();
                        AssetsPanel.Deselect();
                    }
                    if (s_imgui.MenuItem("复制选中实体 (Ctrl+D)", false, !locked && hasSelection && !assetActive))
                    {
                        Document.DuplicateSelectedEntities();
                        AssetsPanel.Deselect();
                    }
                    if (s_imgui.MenuItem("删除选中实体 (Del)", false, !locked && hasSelection && !assetActive))
                    {
                        Document.DeleteSelectedEntities();
                        AssetsPanel.Deselect();
                    }
                }
                s_imgui.EndMenu();
            }

            bool viewMenu = s_imgui.BeginMenu("视图", true);
            s_menuViewRect = s_imgui.LastItemRect();
            if (viewMenu)
            {
                bool animGraphMode = CefPanelHost.CurrentMode == CefPanelHost.PanelMode.AnimGraph;
                bool clickAnimGraph = s_imgui.MenuItem("内置只读动画拓扑图", animGraphMode, true);
                s_menuViewAnimGraphRect = s_imgui.LastItemRect();
                if (clickAnimGraph && !animGraphMode)
                {
                    SwitchCefPanelMode(CefPanelHost.PanelMode.AnimGraph);
                }
                if (s_imgui.MenuItem("切回资产浏览器页面", !animGraphMode, true) && animGraphMode)
                {
                    SwitchCefPanelMode(CefPanelHost.PanelMode.AssetBrowser);
                }
                s_imgui.Separator();
                if (s_imgui.MenuItem("3D 调试线框", s_debugDrawEnabled, true))
                    s_debugDrawEnabled = !s_debugDrawEnabled;
                if (s_imgui.MenuItem("  网格 (Grid)", s_debugDrawShowGrid, s_debugDrawEnabled))
                    s_debugDrawShowGrid = !s_debugDrawShowGrid;
                if (s_imgui.MenuItem("  灯光 (Lights)", s_debugDrawShowLights, s_debugDrawEnabled))
                    s_debugDrawShowLights = !s_debugDrawShowLights;
                if (s_imgui.MenuItem("  碰撞体 (Colliders)", s_debugDrawShowColliders, s_debugDrawEnabled))
                    s_debugDrawShowColliders = !s_debugDrawShowColliders;
                if (s_imgui.MenuItem("  相机视锥 (Cameras)", s_debugDrawShowCameras, s_debugDrawEnabled))
                    s_debugDrawShowCameras = !s_debugDrawShowCameras;
                if (s_imgui.MenuItem("  骨骼与 IK (Skeletons)", s_debugDrawShowSkeletons, s_debugDrawEnabled))
                    s_debugDrawShowSkeletons = !s_debugDrawShowSkeletons;
                s_imgui.EndMenu();
            }

            bool winMenu = s_imgui.BeginMenu("窗口", true);
            s_menuWindowRect = s_imgui.LastItemRect();
            if (winMenu)
            {
                if (s_imgui.MenuItem("SceneView", s_showSceneView, true))
                {
                    s_showSceneView = !s_showSceneView;
                    if (s_showSceneView) s_imgui.FocusWindow(SceneViewWindow);
                }
                if (s_imgui.MenuItem("Game", s_showGameView, true))
                {
                    s_showGameView = !s_showGameView;
                    if (s_showGameView) s_imgui.FocusWindow(GameViewWindow);
                }
                if (s_imgui.MenuItem("Hierarchy", s_showHierarchy, true))
                {
                    s_showHierarchy = !s_showHierarchy;
                    if (s_showHierarchy) s_imgui.FocusWindow(HierarchyWindow);
                }
                if (s_imgui.MenuItem("Inspector", s_showInspector, true))
                {
                    s_showInspector = !s_showInspector;
                    if (s_showInspector) s_imgui.FocusWindow(InspectorWindow);
                }
                if (s_imgui.MenuItem("资产浏览器", s_showAssetBrowser, true))
                {
                    s_showAssetBrowser = !s_showAssetBrowser;
                    if (s_showAssetBrowser) s_imgui.FocusWindow("资产浏览器");
                }
                bool clickConsole = s_imgui.MenuItem("Console", s_showConsole, true);
                s_menuWindowConsoleRect = s_imgui.LastItemRect();
                if (clickConsole)
                {
                    s_showConsole = !s_showConsole;
                    if (s_showConsole) s_imgui.FocusWindow(ConsoleWindow);
                }
                s_imgui.Separator();
                bool clickReset = s_imgui.MenuItem("重置默认布局", false, true);
                s_menuWindowResetRect = s_imgui.LastItemRect();
                if (clickReset)
                {
                    s_showSceneView = s_showGameView = s_showHierarchy = s_showInspector = s_showAssetBrowser = s_showConsole = true;
                    s_imgui.RequestResetDockLayout();
                }
                s_imgui.Separator();
                if (s_imgui.MenuItem("命令面板... (Ctrl+Shift+P)", s_commandPaletteOpen, true))
                {
                    s_commandPaletteOpen = !s_commandPaletteOpen;
                    if (s_commandPaletteOpen)
                    {
                        s_commandPaletteNeedsRefresh = true;
                        s_imgui.FocusWindow("命令面板##CommandPalette");
                    }
                }
                bool clickMonitor = s_imgui.MenuItem("性能监视器", s_statsMonitor.IsOpen, true);
                s_menuWindowMonitorRect = s_imgui.LastItemRect();
                if (clickMonitor)
                {
                    s_statsMonitor.SetOpen(!s_statsMonitor.IsOpen);
                }
                bool clickAnimMonitor = s_imgui.MenuItem("动画监视器", s_showAnimMonitor, true);
                if (clickAnimMonitor)
                {
                    s_showAnimMonitor = !s_showAnimMonitor;
                    if (s_showAnimMonitor) s_imgui.FocusWindow(AnimMonitorWindow);
                }
                s_imgui.EndMenu();
            }
            s_imgui.EndMainMenuBar();
        }

        private static void SwitchToProjectManager()
        {
            if (ProjectManagerStore.LaunchProjectManager(ProjectManagerShell.CurrentBackend, out int childPid, out string err))
            {
                Host.LogFromEditor($"[ImGui 壳] 已拉起工程管理器进程（PID {childPid}），正在退出当前编辑器会话");
                Environment.SetEnvironmentVariable("CASCADED_EDITOR_EXIT_REQUEST", "1");
            }
            else
            {
                Host.LogFromEditor("[ImGui 壳] 打开工程管理器失败：" + err);
            }
        }

        private static void DrawProjectManagerConfirmIfNeeded(string contentRoot)
        {
            if (!s_confirmProjectManager || s_imgui == null) return;
            if (s_imgui.Begin("切换工程管理器确认##ConfirmSwitchPM", 0))
            {
                s_imgui.TextWrapped("当前场景有未保存改动，是否保存后再切换到工程管理器？");
                string saveErr;
                lock (Document) saveErr = Document.Error;
                if (!string.IsNullOrEmpty(saveErr))
                {
                    s_imgui.TextWrapped("保存失败：" + saveErr);
                }
                if (s_imgui.Button("保存并切换##PMConfirmSave"))
                {
                    bool savedClean;
                    bool openedSaveAs;
                    lock (Document)
                    {
                        Document.RequestSave(contentRoot);
                        openedSaveAs = Document.SaveAsOpen;
                        savedClean = !Document.Dirty && string.IsNullOrEmpty(Document.Error) && !openedSaveAs;
                    }
                    if (savedClean)
                    {
                        s_confirmProjectManager = false;
                        SwitchToProjectManager();
                    }
                    else if (openedSaveAs)
                    {
                        // Untitled scene opened SaveAs dialog; keep editor open so user can finish saving first.
                        s_confirmProjectManager = false;
                    }
                }
                s_imgui.SameLine();
                if (s_imgui.Button("放弃改动并切换##PMConfirmDiscard"))
                {
                    s_confirmProjectManager = false;
                    SwitchToProjectManager();
                }
                s_imgui.SameLine();
                if (s_imgui.Button("取消##PMConfirmCancel"))
                {
                    s_confirmProjectManager = false;
                }
            }
            s_imgui.End();
        }

        private static void DrawPublishSettingsDialogIfNeeded(string contentRoot)
        {
            if (!s_publishDialogOpen || s_imgui == null) return;
            if (s_publishDraft == null) s_publishDraft = new EditorPublishSettings();
            if (!s_imgui.Begin("发布设置与打包##PublishDialog", PublishDialogFlags))
            {
                s_imgui.End();
                s_publishDialogOpen = false;
                return;
            }
            string projectRoot = string.IsNullOrWhiteSpace(s_publishDialogProjectRoot)
                ? ResolveEditorProjectRoot(contentRoot)
                : s_publishDialogProjectRoot;
            bool running = IsStandaloneExportRunning;
            bool playBusy;
            lock (Document) playBusy = Document.Play.Busy;
            bool actionBlocked = running || playBusy;

            s_imgui.SeparatorText("启动场景");
            s_imgui.Text(string.IsNullOrEmpty(s_publishDraft.DefaultScene)
                ? "当前启动场景: (无)"
                : "当前启动场景: " + s_publishDraft.DefaultScene);
            if (s_imgui.Selectable("(无启动场景)##PublishSceneNone", string.IsNullOrEmpty(s_publishDraft.DefaultScene)))
                s_publishDraft.DefaultScene = string.Empty;
            var scenes = EditorSceneDocument.ListProjectScenes(contentRoot);
            foreach (string sceneRel in scenes)
            {
                bool selected = string.Equals(s_publishDraft.DefaultScene, sceneRel, StringComparison.OrdinalIgnoreCase);
                if (s_imgui.Selectable(sceneRel + "##PublishScene_" + sceneRel, selected))
                    s_publishDraft.DefaultScene = sceneRel;
            }
            if (scenes.Count == 0) s_imgui.Text("(工程 CAAssets/ 内暂无 .scene 文件)");

            if (s_imgui.InputText("窗口标题##PublishTitle", s_publishDraft.Title))
                s_publishDraft.Title = s_imgui.AcceptedText();
            if (s_imgui.InputText("窗口宽度##PublishWidth", s_publishDraft.WindowWidth.ToString(CultureInfo.InvariantCulture)))
            {
                if (int.TryParse(s_imgui.AcceptedText(), NumberStyles.Integer, CultureInfo.InvariantCulture, out int width))
                    s_publishDraft.WindowWidth = width;
            }
            if (s_imgui.InputText("窗口高度##PublishHeight", s_publishDraft.WindowHeight.ToString(CultureInfo.InvariantCulture)))
            {
                if (int.TryParse(s_imgui.AcceptedText(), NumberStyles.Integer, CultureInfo.InvariantCulture, out int height))
                    s_publishDraft.WindowHeight = height;
            }
            if (s_imgui.Button("1280x720##PublishPreset720"))
            {
                s_publishDraft.WindowWidth = 1280;
                s_publishDraft.WindowHeight = 720;
            }
            s_imgui.SameLine();
            if (s_imgui.Button("1920x1080##PublishPreset1080"))
            {
                s_publishDraft.WindowWidth = 1920;
                s_publishDraft.WindowHeight = 1080;
            }
            s_publishDraft.Fullscreen = s_imgui.Checkbox("全屏启动##PublishFullscreen", s_publishDraft.Fullscreen);

            s_imgui.SeparatorText("目标后端");
            foreach (string be in EditorPublishSettings.AllowedBackends)
            {
                if (!string.Equals(be, EditorPublishSettings.AllowedBackends[0], StringComparison.Ordinal)) s_imgui.SameLine();
                bool selected = string.Equals(s_publishDraft.Backends, be, StringComparison.OrdinalIgnoreCase);
                if (s_imgui.Button((selected ? "[" + be + "]" : be) + "##PublishBackend_" + be))
                {
                    s_publishDraft.Backends = be;
                    if (be != "all") s_publishDraft.DefaultBackend = be;
                    else if (s_publishDraft.DefaultBackend != "vulkan" && s_publishDraft.DefaultBackend != "d3d12")
                        s_publishDraft.DefaultBackend = "vulkan";
                }
            }
            s_imgui.Text("默认后端:");
            string[] defaultCandidates = s_publishDraft.Backends == "all"
                ? new[] { "vulkan", "d3d12" }
                : new[] { s_publishDraft.Backends };
            foreach (string be in defaultCandidates)
            {
                if (!string.Equals(be, defaultCandidates[0], StringComparison.Ordinal)) s_imgui.SameLine();
                bool selected = string.Equals(s_publishDraft.DefaultBackend, be, StringComparison.OrdinalIgnoreCase);
                if (s_imgui.Button((selected ? "[" + be + "]" : be) + "##PublishDefaultBackend_" + be))
                    s_publishDraft.DefaultBackend = be;
            }

            s_publishDraft.PruneAssets = s_imgui.Checkbox("裁剪未引用资产##PublishPrune", s_publishDraft.PruneAssets);
            s_imgui.SeparatorText("始终包含（alwaysInclude）");
            for (int i = 0; i < s_publishDraft.AlwaysInclude.Count; ++i)
            {
                s_imgui.Text(s_publishDraft.AlwaysInclude[i]);
                s_imgui.SameLine();
                if (s_imgui.Button("移除##PublishAlwaysRemove" + i))
                {
                    s_publishDraft.AlwaysInclude.RemoveAt(i);
                    --i;
                }
            }
            if (s_imgui.InputText("新增条目##PublishAlwaysNew", s_publishNewAlwaysInclude))
                s_publishNewAlwaysInclude = s_imgui.AcceptedText();
            if (s_imgui.Button("添加##PublishAlwaysAdd") && !string.IsNullOrWhiteSpace(s_publishNewAlwaysInclude))
            {
                s_publishDraft.AlwaysInclude.Add(s_publishNewAlwaysInclude.Trim());
                s_publishNewAlwaysInclude = string.Empty;
            }

            s_imgui.SeparatorText("发布配置（profile）");
            foreach (string prof in EditorPublishSettings.AllowedProfiles)
            {
                if (!string.Equals(prof, EditorPublishSettings.AllowedProfiles[0], StringComparison.Ordinal)) s_imgui.SameLine();
                bool selected = string.Equals(s_publishDraft.Profile, prof, StringComparison.OrdinalIgnoreCase);
                if (s_imgui.Button((selected ? "[" + prof + "]" : prof) + "##PublishProfile_" + prof))
                    s_publishDraft.Profile = prof;
            }

            s_imgui.SeparatorText("排除程序集（excludeAssemblies）");
            for (int i = 0; i < s_publishDraft.ExcludeAssemblies.Count; ++i)
            {
                s_imgui.Text(s_publishDraft.ExcludeAssemblies[i]);
                s_imgui.SameLine();
                if (s_imgui.Button("移除##PublishExclAsmRemove" + i))
                {
                    s_publishDraft.ExcludeAssemblies.RemoveAt(i);
                    --i;
                }
            }
            if (s_imgui.InputText("新增排除规则##PublishExclAsmNew", s_publishNewExcludeAssembly))
                s_publishNewExcludeAssembly = s_imgui.AcceptedText();
            if (s_imgui.Button("添加规则##PublishExclAsmAdd") && !string.IsNullOrWhiteSpace(s_publishNewExcludeAssembly))
            {
                s_publishDraft.ExcludeAssemblies.Add(s_publishNewExcludeAssembly.Trim());
                s_publishNewExcludeAssembly = string.Empty;
            }

            s_imgui.SeparatorText("附加模块（includeModules）");
            for (int i = 0; i < s_publishDraft.IncludeModules.Count; ++i)
            {
                s_imgui.Text(s_publishDraft.IncludeModules[i]);
                s_imgui.SameLine();
                if (s_imgui.Button("移除##PublishInclModRemove" + i))
                {
                    s_publishDraft.IncludeModules.RemoveAt(i);
                    --i;
                }
            }
            if (s_imgui.InputText("新增模块名##PublishInclModNew", s_publishNewIncludeModule))
                s_publishNewIncludeModule = s_imgui.AcceptedText();
            if (s_imgui.Button("添加模块##PublishInclModAdd") && !string.IsNullOrWhiteSpace(s_publishNewIncludeModule))
            {
                s_publishDraft.IncludeModules.Add(s_publishNewIncludeModule.Trim());
                s_publishNewIncludeModule = string.Empty;
            }
            if (s_imgui.InputText("输出目录##PublishOutputDir", s_publishDraft.OutputDir))
                s_publishDraft.OutputDir = s_imgui.AcceptedText();

            string validation = string.IsNullOrWhiteSpace(projectRoot)
                ? "无法定位当前工程根目录"
                : s_publishDraft.Validate(projectRoot);
            if (!string.IsNullOrEmpty(s_publishDialogError))
                s_imgui.TextWrapped("错误: " + s_publishDialogError);
            else if (!string.IsNullOrEmpty(validation))
                s_imgui.TextWrapped("校验: " + validation.Replace("\n", "；"));
            else
                s_imgui.Text("设置校验通过");

            if (running || !string.IsNullOrEmpty(s_exportStatus))
            {
                int total = System.Threading.Volatile.Read(ref s_exportProgressTotal);
                int step = System.Threading.Volatile.Read(ref s_exportProgressStep);
                int filled = (int)Math.Round(Math.Clamp(ExportProgressFraction, 0.0, 1.0) * 10.0);
                string bar = new string('#', filled) + new string('-', 10 - filled);
                string stageText = string.IsNullOrEmpty(ExportProgressStage) ? "准备中" : ExportProgressStage;
                s_imgui.Text($"进度 [{bar}] {step}/{total} {stageText}");
            }
            if (!string.IsNullOrEmpty(s_exportStatus)) s_imgui.TextWrapped("状态: " + s_exportStatus);
            if (!string.IsNullOrEmpty(LastExportReportSummary)) s_imgui.TextWrapped("裁剪摘要: " + LastExportReportSummary);
            if (!string.IsNullOrEmpty(LastExportOutputDir)) s_imgui.TextWrapped("发布目录: " + LastExportOutputDir);

            s_imgui.BeginDisabled(actionBlocked);
            if (s_imgui.Button("保存设置##PublishSave"))
            {
                try
                {
                    s_publishDraft.Save(projectRoot);
                    s_publishDialogError = string.Empty;
                    Host.LogFromEditor("[发布设置] 已保存到 EditorProject.json");
                }
                catch (Exception ex)
                {
                    s_publishDialogError = ex.Message;
                    Host.LogFromEditor("[发布设置] 保存失败：" + ex.Message);
                }
            }
            s_imgui.SameLine();
            if (s_imgui.Button("开始打包##PublishStart"))
            {
                if (IsStandaloneExportRunning)
                {
                    s_publishDialogError = "已有导出任务正在进行中";
                }
                else if (playBusy)
                {
                    s_publishDialogError = "试玩运行期间禁止导出独立游戏";
                }
                else
                {
                    try
                    {
                        s_publishDraft.Save(projectRoot);
                        s_publishDialogError = string.Empty;
                        _ = RunStandaloneExportAsync(projectRoot, outputDirOverride: null, backend: null,
                            buildDirOverride: null, emitStartLog: true, settings: s_publishDraft);
                    }
                    catch (Exception ex)
                    {
                        s_publishDialogError = ex.Message;
                        Host.LogFromEditor("[发布设置] 打包启动失败：" + ex.Message);
                    }
                }
            }
            s_imgui.EndDisabled();
            s_imgui.SameLine();
            string publishDir = string.Empty;
            try
            {
                if (!string.IsNullOrWhiteSpace(projectRoot)) publishDir = s_publishDraft.ResolveOutputDir(projectRoot);
            }
            catch (Exception)
            {
                publishDir = string.Empty;
            }
            bool canOpen = !string.IsNullOrWhiteSpace(publishDir) && Directory.Exists(publishDir);
            s_imgui.BeginDisabled(!canOpen);
            if (s_imgui.Button("打开发布目录##PublishOpenDir")) OpenPublishDirectory(publishDir);
            s_imgui.EndDisabled();
            s_imgui.SameLine();
            if (s_imgui.Button("关闭##PublishClose")) s_publishDialogOpen = false;
            s_imgui.End();
        }

        private static Scripting.Generated.Bindings.CsScript.IProfilerControl EnsureProfilerControl()
        {
            if (s_profilerControlProbed) return s_profilerControl;
            s_profilerControlProbed = true;
            EngineApiMirror* api = Host.EngineApi();
            if (api == null) return null;
            try
            {
                uint id = EngineApiBindings.CsScript__ProfilerControlInterfaceId;
                uint size = api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, 0, null, null);
                if (size == 0) return null;
                byte* table = stackalloc byte[(int)size];
                void* inst = null;
                uint written = api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, size, table, &inst);
                if (written != size || inst == null) return null;
                Scripting.Generated.Bindings.CsScript.IProfilerControlBindings.Bind(table);
                s_profilerControl = new Scripting.Generated.Bindings.CsScript.IProfilerControl(
                    new Scripting.Generated.Bindings.CsScript.IProfilerControlLease { Self = inst });
            }
            catch (Exception ex)
            {
                Host.LogFromEditor("[性能采集] 绑定控制面失败：" + ex.Message);
                s_profilerControl = null;
            }
            return s_profilerControl;
        }

        private static void TickProfilerSelfTest()
        {
            string testOut = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROFILER_SELF_TEST");
            if (string.IsNullOrWhiteSpace(testOut)) return;
            var ctrl = EnsureProfilerControl();
            if (ctrl == null) return;
            if (!s_profilerSelfTestStarted && s_frame >= 2)
            {
                s_profilerSelfTestStarted = true;
                bool ok = ctrl.StartCapture(testOut.Trim(), 0);
                Host.LogFromEditor($"[性能采集自检] StartCapture={ok} path={testOut.Trim()}");
            }
            else if (s_profilerSelfTestStarted && !s_profilerSelfTestStopped && s_frame >= 6)
            {
                s_profilerSelfTestStopped = true;
                bool ok = ctrl.StopCapture(3000);
                Host.LogFromEditor($"[性能采集自检] StopCapture={ok}");
            }
        }

        private static void SelectEntityFromMonitor(string entityId)
        {
            if (string.IsNullOrWhiteSpace(entityId)) return;
            lock (Document)
            {
                Document.SetSingleSelection(entityId);
            }
            AssetsPanel.Deselect();
            s_showInspector = true;
            s_imgui?.FocusWindow(InspectorWindow);
        }

        private static void DrawProfilerWindowIfNeeded()
        {
            s_statsMonitor.Draw(s_imgui, EnsureProfilerControl(), Document, SelectEntityFromMonitor);
        }

        private static void SwitchCefPanelMode(CefPanelHost.PanelMode mode)
        {
            if (mode == CefPanelHost.PanelMode.AnimGraph)
            {
                // RENDER-02 D3：切换前先恢复面板可见（即使之前被关闭）并聚焦，再切模式。
                EnsureAssetPanelVisible();
                CefPanelHost.SetMode(CefPanelHost.PanelMode.AnimGraph);
                s_imgui?.FocusWindow(AssetBrowserWindow);
            }
            else
            {
                CefPanelHost.SetMode(CefPanelHost.PanelMode.AssetBrowser);
            }
        }

        internal static void EnsureAssetPanelVisible()
        {
            TrySetPanelVisible("assets", true, out _);
        }

        /// <summary>
        /// ANIM-03 US4：只读「动画监视器」面板（按需拉取快照，严格只读，零节点编辑/零落盘）：
        /// 展示活跃状态与进度、最近转换日志、Montage 槽权重、层权重、Inertializer 衰减与拓扑体检告警，
        /// 并通过编辑器内置 CEF 面板打开 EditorWeb 只读 SVG 分层拓扑页（anim-graph.html，零外部浏览器）。
        /// </summary>
        private static void DrawAnimMonitorIfNeeded()
        {
            s_animMonitorOpenTopologyRect = null;
            s_animMonitorBackAssetsRect = null;
            if (!s_showAnimMonitor || s_imgui == null) return;
            if (!s_imgui.Begin(AnimMonitorWindow, 0))
            {
                s_imgui.End();
                return;
            }
            Scripting.Managed.Commands.AnimInspectCommand.Register();
            s_imgui.TextWrapped("只读动画监视器（按需拉取 AnimDebugRegistry 快照；零节点编辑、零坐标落盘、零撤销栈）");
            s_imgui.Separator();
            string port = EditorService.ListeningPort > 0
                ? EditorService.ListeningPort.ToString(CultureInfo.InvariantCulture)
                : (Environment.GetEnvironmentVariable("CASCADED_EDITOR_PORT") ?? "18390");
            string topologyUrl = "http://localhost:" + port + "/anim-graph.html";
            s_imgui.TextWrapped("只读拓扑视图入口（编辑器内置面板，零外部浏览器）: " + topologyUrl);
            if (s_imgui.Button("在内置面板查看拓扑图##AnimOpenTopology"))
                SwitchCefPanelMode(CefPanelHost.PanelMode.AnimGraph);
            s_animMonitorOpenTopologyRect = s_imgui.LastItemRect();
            s_imgui.SameLine();
            if (s_imgui.Button("切回资产浏览器##AnimBackToAssets"))
                SwitchCefPanelMode(CefPanelHost.PanelMode.AssetBrowser);
            s_animMonitorBackAssetsRect = s_imgui.LastItemRect();
            s_imgui.SameLine();
            s_imgui.Button("刷新快照##AnimRefresh");
            s_imgui.Separator();

            string[] ids = AnimDebugRegistry.GetEntityIds();
            if (ids.Length == 0)
            {
                s_imgui.TextWrapped("当前没有已注册的动画运行时（创建 AnimPipelineRuntime 后自动出现，首次查询按需构建快照）。");
                s_imgui.End();
                return;
            }
            for (int i = 0; i < ids.Length; ++i)
            {
                if (!AnimDebugRegistry.TryGetSnapshot(ids[i], out AnimDebugSnapshot snap) || snap == null)
                {
                    s_imgui.Text("实体 " + ids[i] + " 快照构建失败");
                    continue;
                }
                s_imgui.SeparatorText("实体: " + snap.EntityId);
                string stateLabel = string.IsNullOrEmpty(snap.MachineName)
                    ? snap.CurrentStateName
                    : (snap.MachineName + " / " + snap.CurrentStateName);
                s_imgui.Text("活跃状态: " + stateLabel + " | 进度: " + snap.CurrentProgress.ToString("P0", CultureInfo.InvariantCulture));
                s_imgui.ProgressBar(Math.Clamp(snap.CurrentProgress, 0f, 1f), snap.CurrentProgress.ToString("P0", CultureInfo.InvariantCulture));

                if (snap.MontageSlots != null && snap.MontageSlots.Count > 0)
                {
                    var slot = snap.MontageSlots[0];
                    if (slot != null && slot.Active)
                    {
                        s_imgui.TextWrapped("Montage: " + (slot.Montage ?? string.Empty) + " [" + (slot.Section ?? string.Empty) +
                            "] 权重 " + slot.Weight.ToString("F2", CultureInfo.InvariantCulture) +
                            " | 进度 " + slot.Progress.ToString("P0", CultureInfo.InvariantCulture));
                        s_imgui.ProgressBar(Math.Clamp(slot.Weight, 0f, 1f), "权重 " + slot.Weight.ToString("F2", CultureInfo.InvariantCulture));
                    }
                    else
                    {
                        s_imgui.TextWrapped("Montage 槽空闲（权重 0，底座状态机接管）");
                    }
                }

                if (snap.Inertializer != null)
                {
                    s_imgui.TextWrapped(snap.Inertializer.Active
                        ? "Inertializer: 衰减中 剩余 " + snap.Inertializer.Remaining.ToString("F3", CultureInfo.InvariantCulture) +
                          "s / " + snap.Inertializer.Duration.ToString("F3", CultureInfo.InvariantCulture) + "s"
                        : "Inertializer: 空闲");
                }

                if (snap.Layers != null && snap.Layers.Count > 0)
                {
                    var layers = new StringBuilder();
                    for (int k = 0; k < snap.Layers.Count; ++k)
                    {
                        var layer = snap.Layers[k];
                        if (layer == null) continue;
                        if (layers.Length > 0) layers.Append(" | ");
                        layers.Append(layer.Name).Append('=').Append(layer.Weight.ToString("F2", CultureInfo.InvariantCulture));
                    }
                    s_imgui.TextWrapped("层权重: " + layers);
                }

                if (snap.RecentTransitions != null && snap.RecentTransitions.Count > 0)
                {
                    s_imgui.Text("最近转换日志:");
                    int limit = Math.Min(snap.RecentTransitions.Count, 6);
                    for (int k = 0; k < limit; ++k)
                    {
                        var rec = snap.RecentTransitions[k];
                        if (rec == null) continue;
                        s_imgui.TextWrapped("  #" + (k + 1).ToString(CultureInfo.InvariantCulture) + " " + rec.From + " -> " + rec.To +
                            " @ " + rec.Time.ToString("F2", CultureInfo.InvariantCulture) + "s [" + rec.Condition + "]");
                    }
                }

                if (snap.Warnings != null && snap.Warnings.Count > 0)
                {
                    s_imgui.Text("拓扑体检告警 (" + snap.Warnings.Count.ToString(CultureInfo.InvariantCulture) + "):");
                    for (int k = 0; k < snap.Warnings.Count; ++k)
                        s_imgui.TextWrapped("  ! " + snap.Warnings[k]);
                }
                else
                {
                    s_imgui.Text("拓扑体检: 通过（无不可达 / 死胡同状态）");
                }
            }
            s_imgui.End();
        }

        private static bool TrySetPanelVisible(string rawName, bool visible, out string canonical)
        {
            canonical = (rawName ?? string.Empty).Trim().ToLowerInvariant();
            switch (canonical)
            {
                case "sceneview":
                case "scene":
                    canonical = "sceneview";
                    s_showSceneView = visible;
                    if (visible) s_imgui?.FocusWindow(SceneViewWindow);
                    return true;
                case "game":
                case "gameview":
                    canonical = "game";
                    s_showGameView = visible;
                    if (visible) s_imgui?.FocusWindow(GameViewWindow);
                    return true;
                case "hierarchy":
                    s_showHierarchy = visible;
                    if (visible) s_imgui?.FocusWindow(HierarchyWindow);
                    return true;
                case "inspector":
                    s_showInspector = visible;
                    if (visible) s_imgui?.FocusWindow(InspectorWindow);
                    return true;
                case "assets":
                case "assetbrowser":
                    canonical = "assets";
                    s_showAssetBrowser = visible;
                    if (visible) s_imgui?.FocusWindow("资产浏览器");
                    return true;
                case "console":
                    s_showConsole = visible;
                    if (visible) s_imgui?.FocusWindow(ConsoleWindow);
                    return true;
                case "command_palette":
                case "commands":
                    canonical = "command_palette";
                    s_commandPaletteOpen = visible;
                    if (visible)
                    {
                        s_commandPaletteNeedsRefresh = true;
                        s_imgui?.FocusWindow("命令面板##CommandPalette");
                    }
                    return true;
                case "profiler":
                case "monitor":
                    canonical = "monitor";
                    s_statsMonitor.SetOpen(visible);
                    return true;
                case "anim_monitor":
                case "animmonitor":
                case "anim":
                    canonical = "anim_monitor";
                    s_showAnimMonitor = visible;
                    if (visible) s_imgui?.FocusWindow(AnimMonitorWindow);
                    return true;
                default:
                    return false;
            }
        }

        private static void RegisterEditorCommands()
        {
            const string owner = "editor.shell";
            EngineCommands.UnregisterOwner(owner);
            s_statsMonitor.RegisterCommands(SelectEntityFromMonitor);
            Scripting.Managed.Commands.AnimInspectCommand.Register();

            EngineCommands.Register(
                "ui.panel.list",
                "List editor panels and their current open state.",
                _ => EngineCommandResult.SuccessObject(new
                {
                    panels = new object[]
                    {
                        new { name = "sceneview", open = s_showSceneView },
                        new { name = "game", open = s_showGameView },
                        new { name = "hierarchy", open = s_showHierarchy },
                        new { name = "inspector", open = s_showInspector },
                        new { name = "assets", open = s_showAssetBrowser },
                        new { name = "console", open = s_showConsole },
                        new { name = "command_palette", open = s_commandPaletteOpen },
                        new { name = "monitor", open = s_statsMonitor.IsOpen },
                        new { name = "anim_monitor", open = s_showAnimMonitor },
                    },
                }),
                EngineCommandFlags.ReadOnly | EngineCommandFlags.EditorOnly,
                null,
                owner);

            var panelNameParam = new[]
            {
                new EngineCommandParam
                {
                    Name = "name",
                    Type = "string",
                    Required = true,
                    Description = "Panel name (sceneview|game|hierarchy|inspector|assets|console|command_palette|profiler|anim_monitor).",
                },
            };

            EngineCommands.Register(
                "ui.panel.open",
                "Open and focus an editor panel by name.",
                args =>
                {
                    string name = args.TryGetProperty("name", out var el) && el.ValueKind == System.Text.Json.JsonValueKind.String
                        ? el.GetString() : string.Empty;
                    if (!TrySetPanelVisible(name, true, out string canonical))
                        return EngineCommandResult.Error("E_PANEL_NOT_FOUND", "Unknown panel: " + name);
                    return EngineCommandResult.SuccessObject(new { name = canonical, open = true });
                },
                EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
                panelNameParam,
                owner);

            EngineCommands.Register(
                "ui.panel.close",
                "Close an editor panel by name.",
                args =>
                {
                    string name = args.TryGetProperty("name", out var el) && el.ValueKind == System.Text.Json.JsonValueKind.String
                        ? el.GetString() : string.Empty;
                    if (!TrySetPanelVisible(name, false, out string canonical))
                        return EngineCommandResult.Error("E_PANEL_NOT_FOUND", "Unknown panel: " + name);
                    return EngineCommandResult.SuccessObject(new { name = canonical, open = false });
                },
                EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
                panelNameParam,
                owner);

            EngineCommands.Register(
                "scene.info",
                "Return current editor scene path, entity count, selection, dirty state, and play status.",
                _ =>
                {
                    lock (Document)
                    {
                        return EngineCommandResult.SuccessObject(new
                        {
                            key = Document.Key ?? string.Empty,
                            hasScene = Document.Instance != null,
                            dirty = Document.Dirty,
                            entityCount = Document.Instance?.Entities.Count ?? 0,
                            selectedEntityId = Document.Selection ?? "-",
                            playing = Document.Play.Busy,
                            paused = Document.Play.Paused,
                        });
                    }
                },
                EngineCommandFlags.ReadOnly | EngineCommandFlags.EditorOnly,
                null,
                owner);

            EngineCommands.Register(
                "scene.play",
                "Start Play mode for the current editor scene.",
                _ =>
                {
                    lock (Document)
                    {
                        if (Document.Instance == null)
                            return EngineCommandResult.Error("E_SCENE_NONE", "No open scene to play");
                        if (Document.Play.Busy)
                            return EngineCommandResult.SuccessObject(new { playing = true, alreadyPlaying = true });
                        s_publishDialogOpen = false;
                        Document.StartPlay();
                        return EngineCommandResult.SuccessObject(new { playing = Document.Play.Busy });
                    }
                },
                EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
                null,
                owner);

            EngineCommands.Register(
                "scene.stop",
                "Stop active Play mode and return to editing.",
                _ =>
                {
                    lock (Document)
                    {
                        if (!Document.Play.Busy)
                            return EngineCommandResult.SuccessObject(new { playing = false, alreadyStopped = true });
                        Document.Play.RequestStop();
                        return EngineCommandResult.SuccessObject(new { playing = false, stopRequested = true });
                    }
                },
                EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
                null,
                owner);

            EngineCommands.Register(
                "editor.panel.mode",
                "Query or switch the embedded CEF panel mode (assets / anim-graph).",
                args =>
                {
                    bool hasMode = false;
                    string mode = string.Empty;
                    if (args.ValueKind == System.Text.Json.JsonValueKind.Object &&
                        args.TryGetProperty("mode", out var modeEl) &&
                        modeEl.ValueKind != System.Text.Json.JsonValueKind.Null)
                    {
                        if (modeEl.ValueKind != System.Text.Json.JsonValueKind.String)
                            return EngineCommandResult.Error("E_INVALID_ARG", "editor.panel.mode 的 mode 必须是字符串（assets | anim-graph）");
                        string rawMode = (modeEl.GetString() ?? string.Empty).Trim().ToLowerInvariant();
                        if (rawMode != CefPanelHost.AssetsModeKey && rawMode != CefPanelHost.AnimGraphModeKey)
                            return EngineCommandResult.Error("E_INVALID_ARG", "editor.panel.mode 的 mode 只认 assets / anim-graph，实际 " + (rawMode.Length == 0 ? "（空串）" : rawMode));
                        mode = rawMode;
                        hasMode = true;
                    }
                    if (hasMode)
                    {
                        SwitchCefPanelMode(mode == CefPanelHost.AnimGraphModeKey
                            ? CefPanelHost.PanelMode.AnimGraph
                            : CefPanelHost.PanelMode.AssetBrowser);
                    }
                    return EngineCommandResult.SuccessObject(new
                    {
                        mode = CefPanelHost.CurrentModeKey,
                        cefMode = CefPanelHost.CurrentModeKey,
                        switched = hasMode,
                    });
                },
                EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
                new[]
                {
                    new EngineCommandParam
                    {
                        Name = "mode",
                        Type = "string",
                        Required = false,
                        Description = "Target panel mode (assets | anim-graph); omit to query current mode.",
                    },
                },
                owner);

            EngineCommands.Register(
                "editor.debug_draw",
                "Query or update 3D SceneView debug wireframe toggles (ED-12).",
                args =>
                {
                    bool updated = false;
                    if (args.ValueKind == System.Text.Json.JsonValueKind.Object)
                    {
                        static bool TryReadOptBool(
                            System.Text.Json.JsonElement obj, string prop, ref bool target, ref bool changed, out string err)
                        {
                            err = null;
                            if (!obj.TryGetProperty(prop, out var el) || el.ValueKind == System.Text.Json.JsonValueKind.Null)
                                return true;
                            if (el.ValueKind != System.Text.Json.JsonValueKind.True && el.ValueKind != System.Text.Json.JsonValueKind.False)
                            {
                                err = $"editor.debug_draw 参数 {prop} 必须是布尔值";
                                return false;
                            }
                            bool val = el.GetBoolean();
                            if (target != val)
                            {
                                target = val;
                                changed = true;
                            }
                            return true;
                        }

                        if (!TryReadOptBool(args, "enabled", ref s_debugDrawEnabled, ref updated, out string e1))
                            return EngineCommandResult.Error("E_INVALID_ARG", e1);
                        if (!TryReadOptBool(args, "showGrid", ref s_debugDrawShowGrid, ref updated, out string e2))
                            return EngineCommandResult.Error("E_INVALID_ARG", e2);
                        if (!TryReadOptBool(args, "showLights", ref s_debugDrawShowLights, ref updated, out string e3))
                            return EngineCommandResult.Error("E_INVALID_ARG", e3);
                        if (!TryReadOptBool(args, "showColliders", ref s_debugDrawShowColliders, ref updated, out string e4))
                            return EngineCommandResult.Error("E_INVALID_ARG", e4);
                        if (!TryReadOptBool(args, "showCameras", ref s_debugDrawShowCameras, ref updated, out string e5))
                            return EngineCommandResult.Error("E_INVALID_ARG", e5);
                        if (!TryReadOptBool(args, "showSkeletons", ref s_debugDrawShowSkeletons, ref updated, out string e6))
                            return EngineCommandResult.Error("E_INVALID_ARG", e6);
                    }
                    return EngineCommandResult.SuccessObject(new
                    {
                        enabled = s_debugDrawEnabled,
                        showGrid = s_debugDrawShowGrid,
                        showLights = s_debugDrawShowLights,
                        showColliders = s_debugDrawShowColliders,
                        showCameras = s_debugDrawShowCameras,
                        showSkeletons = s_debugDrawShowSkeletons,
                        lastVertexCount = preview?.LastDebugDrawVertexCount ?? 0,
                        updated,
                    });
                },
                EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
                new[]
                {
                    new EngineCommandParam { Name = "enabled", Type = "boolean", Required = false, Description = "Master toggle for 3D debug wireframe drawing." },
                    new EngineCommandParam { Name = "showGrid", Type = "boolean", Required = false, Description = "Show XZ reference grid and origin axes." },
                    new EngineCommandParam { Name = "showLights", Type = "boolean", Required = false, Description = "Show Directional/Point/Spot light gizmos." },
                    new EngineCommandParam { Name = "showColliders", Type = "boolean", Required = false, Description = "Show collider wireframes." },
                    new EngineCommandParam { Name = "showCameras", Type = "boolean", Required = false, Description = "Show scene camera frustums." },
                    new EngineCommandParam { Name = "showSkeletons", Type = "boolean", Required = false, Description = "Show skeletons and slope IK foot targets." },
                },
                owner);
        }

        private static void RefreshCommandPaletteList()
        {
            s_commandPaletteNeedsRefresh = false;
            s_commandPaletteItems.Clear();
            string raw = EngineCommands.ListCommandsJson(string.Empty);
            if (string.IsNullOrWhiteSpace(raw)) return;
            try
            {
                using var doc = System.Text.Json.JsonDocument.Parse(raw);
                if (!doc.RootElement.TryGetProperty("commands", out var arr) || arr.ValueKind != System.Text.Json.JsonValueKind.Array)
                    return;
                foreach (var el in arr.EnumerateArray())
                {
                    string name = el.TryGetProperty("name", out var nEl) && nEl.ValueKind == System.Text.Json.JsonValueKind.String
                        ? nEl.GetString() ?? string.Empty : string.Empty;
                    string src = el.TryGetProperty("source", out var sEl) && sEl.ValueKind == System.Text.Json.JsonValueKind.String
                        ? sEl.GetString() ?? string.Empty : string.Empty;
                    string desc = el.TryGetProperty("description", out var dEl) && dEl.ValueKind == System.Text.Json.JsonValueKind.String
                        ? dEl.GetString() ?? string.Empty : string.Empty;
                    if (!string.IsNullOrEmpty(name))
                        s_commandPaletteItems.Add((name, src, desc));
                }
            }
            catch (Exception) { }
        }

        private static void DrawCommandPaletteIfNeeded()
        {
            if (!s_commandPaletteOpen || s_imgui == null) return;
            if (s_commandPaletteNeedsRefresh) RefreshCommandPaletteList();
            if (!s_imgui.Begin("命令面板##CommandPalette", PublishDialogFlags))
            {
                s_imgui.End();
                s_commandPaletteOpen = false;
                return;
            }

            if (s_imgui.InputText("搜索命令##CmdPaletteFilter", s_commandPaletteFilter))
                s_commandPaletteFilter = s_imgui.AcceptedText();
            s_imgui.SameLine();
            if (s_imgui.Button("刷新##CmdPaletteRefresh")) RefreshCommandPaletteList();

            if (s_imgui.InputText("参数JSON##CmdPaletteArgs", s_commandPaletteArgs))
                s_commandPaletteArgs = s_imgui.AcceptedText();

            string filter = (s_commandPaletteFilter ?? string.Empty).Trim();
            int shown = 0;
            foreach (var item in s_commandPaletteItems)
            {
                if (!string.IsNullOrEmpty(filter) &&
                    item.Name.IndexOf(filter, StringComparison.OrdinalIgnoreCase) < 0 &&
                    item.Description.IndexOf(filter, StringComparison.OrdinalIgnoreCase) < 0)
                    continue;
                if (shown >= 16) break;
                ++shown;
                bool selected = string.Equals(s_commandPaletteSelected, item.Name, StringComparison.Ordinal);
                if (s_imgui.Selectable($"{item.Name} [{item.Source}]##CmdItem_{item.Name}", selected))
                {
                    s_commandPaletteSelected = item.Name;
                }
                if (!string.IsNullOrEmpty(item.Description))
                {
                    s_imgui.Indent(16.0f);
                    s_imgui.TextWrapped(item.Description);
                    s_imgui.Unindent(16.0f);
                }
            }

            s_imgui.Separator();
            s_imgui.BeginDisabled(string.IsNullOrWhiteSpace(s_commandPaletteSelected));
            if (s_imgui.Button("执行命令##CmdPaletteExec"))
            {
                var res = EngineCommands.Execute(s_commandPaletteSelected, s_commandPaletteArgs);
                s_commandPaletteOutput = res.Ok
                    ? ("OK: " + res.ResultJson)
                    : ($"ERR [{res.ErrorCode}]: {res.ErrorMessage}");
            }
            s_imgui.EndDisabled();
            s_imgui.SameLine();
            if (s_imgui.Button("关闭##CmdPaletteClose")) s_commandPaletteOpen = false;

            if (!string.IsNullOrEmpty(s_commandPaletteOutput))
            {
                s_imgui.Separator();
                s_imgui.TextWrapped(s_commandPaletteOutput);
            }
            s_imgui.End();
        }

        private static void DrawToolbar()
        {
            s_toolbarPlayRect = null;
            s_toolbarPauseRect = null;
            s_toolbarStepRect = null;
            s_toolbarSnapToggleRect = null;
            s_toolbarSnapStepRect = null;
            if (s_imgui.BeginTopBar("##EditorTransportToolbar", 34.0f))
            {
                float avail = s_imgui.ContentRegionWidth();
                float startX = Math.Max(8.0f, (avail - 320.0f) * 0.5f);
                s_imgui.SetCursorPosX(startX);
                lock (Document)
                {
                    bool hasDoc = Document.Instance != null;
                    bool playing = Document.Play.Busy;
                    bool paused = Document.Play.Paused;
                    bool canTogglePlay = playing || (hasDoc && !Document.PendingConfirm && !Document.SaveAsOpen);
                    s_imgui.BeginDisabled(!canTogglePlay);
                    bool clickPlay = s_imgui.Button(playing ? "停止##ToolbarPlay" : "运行##ToolbarPlay");
                    s_toolbarPlayRect = s_imgui.LastItemRect();
                    s_imgui.EndDisabled();
                    if (clickPlay)
                    {
                        if (playing) Document.Play.RequestStop();
                        else
                        {
                            s_publishDialogOpen = false;
                            Document.StartPlay();
                            bool isOffscreenTest = Environment.GetEnvironmentVariable("CASCADED_TEST_OFFSCREEN") == "1";
                            if (Document.Play.Busy && Document.Play.DockedMode && !isOffscreenTest)
                            {
                                s_showGameView = true;
                                s_focusGameFrames = 2;
                            }
                        }
                    }

                    s_imgui.SameLine();
                    s_imgui.BeginDisabled(!hasDoc && !playing);
                    bool clickPause = s_imgui.Button(paused ? "继续##ToolbarPause" : "暂停##ToolbarPause");
                    s_toolbarPauseRect = s_imgui.LastItemRect();
                    s_imgui.EndDisabled();
                    if (clickPause) Document.Play.TogglePause();

                    s_imgui.SameLine();
                    s_imgui.BeginDisabled(!playing);
                    bool clickStep = s_imgui.Button("单步##ToolbarStep");
                    s_toolbarStepRect = s_imgui.LastItemRect();
                    s_imgui.EndDisabled();
                    if (clickStep) Document.Play.RequestStep();

                    s_imgui.SameLine();
                    bool clickSnap = s_imgui.Button((s_snapEnabled ? "吸附:开" : "吸附:关") + "##ToolbarSnap");
                    s_toolbarSnapToggleRect = s_imgui.LastItemRect();
                    if (clickSnap) s_snapEnabled = !s_snapEnabled;

                    s_imgui.SameLine();
                    string stepText = s_snapTranslatePresets[s_snapPresetIndex].ToString("0.##", CultureInfo.InvariantCulture);
                    bool clickStepPreset = s_imgui.Button($"步进:{stepText}##ToolbarSnapStep");
                    s_toolbarSnapStepRect = s_imgui.LastItemRect();
                    if (clickStepPreset) s_snapPresetIndex = (s_snapPresetIndex + 1) % s_snapTranslatePresets.Length;

                    s_imgui.SameLine();
                    bool clickDebugDraw = s_imgui.Button((s_debugDrawEnabled ? "线框:开" : "线框:关") + "##ToolbarDebugDraw");
                    s_toolbarDebugDrawRect = s_imgui.LastItemRect();
                    if (clickDebugDraw) s_debugDrawEnabled = !s_debugDrawEnabled;

                    s_imgui.SameLine();
                    float editedSpeed = s_imgui.SliderFloat("速度##ToolbarCamSpeed", s_sceneCameraSpeed, 0.25f, 20.0f);
                    if (float.IsFinite(editedSpeed))
                        s_sceneCameraSpeed = ViewportNavigation.NormalizeCameraSpeed(editedSpeed);
                }
            }
            s_imgui.EndTopBar();
        }

        private static void Draw()
        {
            s_draw = 0;
            DrainPendingExportLogsOnMainThread();
            if (s_imgui == null)
            {
                return;
            }
            TryOpenInitialScene();
            string contentRoot = ResolveContentRoot();
            EnsurePreferencesLoaded(contentRoot);
            string defaultScene = Environment.GetEnvironmentVariable("CASCADED_EDITOR_INITIAL_SCENE");
            // Frame-top single EmbeddedPress advance: project identity + document generation keep gestures alive across panels
            // (including while the Inspector is hidden). Released drops are consumed later at the end of the frame.
            string dropProjectIdentity = ResolveProjectIdentity(contentRoot);
            string dropTargetIdentity = $"{GameAssembly.Instance}:{Document.Generation}";
            References.Session.Advance(s_imgui.EmbeddedPress(), dropProjectIdentity, dropTargetIdentity);
            DrawMainMenuBar(contentRoot);
            DrawToolbar();
            DrawProjectManagerConfirmIfNeeded(contentRoot);
            DrawPublishSettingsDialogIfNeeded(contentRoot);
            DrawCommandPaletteIfNeeded();
            DrawProfilerWindowIfNeeded();
            DrawAnimMonitorIfNeeded();
            TickProfilerSelfTest();
            if (s_focusGameFrames > 0)
            {
                s_imgui.FocusWindow(GameViewWindow);
                --s_focusGameFrames;
            }

            string dropHoverEntity = null;
            bool dropHoverRoot = false;
            bool sceneDropHovered = false;
            using (Profiler.Scope("Editor.SceneView"))
            {
                if (s_showSceneView)
                {
                    lock (Document) DrawSceneView(contentRoot, defaultScene);
                    sceneDropHovered = s_hasSceneRect && s_lastSceneRect.visible &&
                        (s_lastSceneRect.navFlags & 1u) != 0;
                }
                else s_windowSceneView = 0;
            }
            using (Profiler.Scope("Editor.GameView"))
            {
                if (s_showGameView) lock (Document) DrawGameView();
                else
                {
                    s_windowGame = 0;
                    s_hasGameRect = false;
                    s_lastGameRect = default;
                }
            }
            using (Profiler.Scope("Editor.AssetBrowser"))
            {
                if (s_showAssetBrowser) DrawAssetBrowser();
                else s_windowAsset = 0;
            }
            using var panels = Profiler.Scope("Editor.Panels");
            if (s_showHierarchy)
            {
                if (s_imgui.Begin(HierarchyWindow, 0))
                {
                    lock (Document)
                    {
                        Document.DrawHierarchy(s_imgui, AssetsPanel.Deselect, contentRoot, defaultScene);
                        dropHoverEntity = Document.HierarchyDropHoveredEntityId;
                        dropHoverRoot = Document.HierarchyRootDropHovered;
                    }
                }
                s_imgui.End();
                s_windowHierarchy = 1;
            }
            else s_windowHierarchy = 0;

            s_consoleClearRect = null;
            s_consoleCollapseRect = null;
            if (s_showConsole)
            {
                if (s_imgui.Begin(ConsoleWindow, 0))
                {
                    string scriptSt = EditorService.ScriptStatus;
                    if (!string.IsNullOrEmpty(scriptSt) && !string.Equals(scriptSt, s_lastLoggedScriptStatus, StringComparison.Ordinal))
                    {
                        s_lastLoggedScriptStatus = scriptSt;
                        EditorConsoleLog.Global.Record(EditorConsoleLog.ClassifyUnstructured(scriptSt), "Script", scriptSt);
                    }
                    s_imgui.Text(scriptSt);

                    string status = Environment.GetEnvironmentVariable("CASCADED_PROJECT_SHADER_STATUS");
                    projectShaderConsole = status;
                    if (!string.IsNullOrEmpty(status))
                    {
                        if (!string.Equals(status, s_lastLoggedShaderStatus, StringComparison.Ordinal))
                        {
                            s_lastLoggedShaderStatus = status;
                            EditorConsoleLog.Global.Record(EditorConsoleLog.ClassifyUnstructured(status), "Shader", status);
                        }
                        s_imgui.Text(status);
                    }
                    if (!string.IsNullOrEmpty(s_initialSceneError)) s_imgui.Text(s_initialSceneError);
                    if (!string.IsNullOrEmpty(s_sceneError)) s_imgui.Text(s_sceneError);
                    string exportMsg = s_exportStatus;
                    if (!string.IsNullOrEmpty(exportMsg)) s_imgui.Text(exportMsg);

                    s_imgui.Separator();
                    var counts = EditorConsoleLog.Global.GetCounts();
                    if (s_imgui.Button((s_consoleShowInfo ? "[信息:" : "信息:") + counts.Info + (s_consoleShowInfo ? "]" : "") + "##ConInfo"))
                        s_consoleShowInfo = !s_consoleShowInfo;
                    s_imgui.SameLine();
                    if (s_imgui.Button((s_consoleShowWarn ? "[警告:" : "警告:") + counts.Warning + (s_consoleShowWarn ? "]" : "") + "##ConWarn"))
                        s_consoleShowWarn = !s_consoleShowWarn;
                    s_imgui.SameLine();
                    if (s_imgui.Button((s_consoleShowError ? "[错误:" : "错误:") + counts.Error + (s_consoleShowError ? "]" : "") + "##ConErr"))
                        s_consoleShowError = !s_consoleShowError;
                    s_imgui.SameLine();
                    s_consoleCollapse = s_imgui.Checkbox("合并##ConCollapse", s_consoleCollapse);
                    s_consoleCollapseRect = s_imgui.LastItemRect();
                    s_imgui.SameLine();
                    bool clickedClear = s_imgui.Button("清空##ConClear");
                    s_consoleClearRect = s_imgui.LastItemRect();
                    if (clickedClear) EditorConsoleLog.Global.Clear();

                    if (s_imgui.InputText("过滤##ConFilter", s_consoleFilter))
                        s_consoleFilter = s_imgui.AcceptedText();

                    var items = EditorConsoleLog.Global.GetDisplaySnapshot(
                        s_consoleShowInfo, s_consoleShowWarn, s_consoleShowError, s_consoleCollapse, s_consoleFilter);
                    // Render latest 64 matching entries cleanly (newest first) to keep per-frame draw bounded even at 512 capacity.
                    int limit = Math.Min(items.Count, 64);
                    for (int idx = items.Count - 1; idx >= items.Count - limit; --idx)
                    {
                        var disp = items[idx];
                        string lvlTag = disp.Entry.Level == EditorLogLevel.Error ? "E"
                            : disp.Entry.Level == EditorLogLevel.Warning ? "W" : "I";
                        string rep = disp.RepeatCount > 1 ? $" (x{disp.RepeatCount})" : string.Empty;
                        s_imgui.TextWrapped($"[{disp.Entry.Timestamp}][{lvlTag}][{disp.Entry.Source}] {disp.Entry.Message}{rep}");
                    }
                }
                s_imgui.End();
                s_windowConsole = 1;
            }
            else s_windowConsole = 0;

            if (s_showInspector)
            {
                if (s_imgui.Begin(InspectorWindow, 0))
                {
                    s_inspectorFocused = s_imgui.IsWindowFocused();
                    lock (Document)
                    {
                        var root = AssetsPanel.Root ?? Document.Root;
                        string target = Document.Play.Busy ? null :
                            $"{GameAssembly.Instance}:{AssetsPanel.Epoch}:{Document.Generation}:{Document.Selection}";
                        References.Begin(s_imgui, root, target);
                        if (!AssetsPanel.Draw(s_imgui, Document.Play)) Document.DrawInspector(s_imgui);
                    }
                }
                else { s_inspectorFocused = false; lock (Document) { AssetsPanel.CancelInteraction(); References.Begin(null, null, null); } }
                s_imgui.End();
                s_windowInspector = 1;
            }
            else
            {
                s_inspectorFocused = false;
                lock (Document) { AssetsPanel.CancelInteraction(); References.Begin(null, null, null); }
                s_windowInspector = 0;
            }

            var unreleasedDrop = References.Session.ConsumePending();
            if (unreleasedDrop != null)
                RouteReleasedAssetDrop(unreleasedDrop, dropHoverEntity, dropHoverRoot, sceneDropHovered);

            lock (Document) Document.DrawGlobalDialogs(s_imgui, contentRoot);
            ProcessEditorShortcuts(contentRoot);
            SyncPreferencesFromUi();
            s_draw = 1;
        }

        private static void ProcessEditorShortcuts(string contentRoot)
        {
            if (s_imgui == null || s_imgui.WantTextInput()) return;
            const int KeyP = 80;
            if (s_imgui.KeyChordPressed(KeyP, true, true, false))
            {
                s_commandPaletteOpen = !s_commandPaletteOpen;
                if (s_commandPaletteOpen)
                {
                    s_commandPaletteNeedsRefresh = true;
                    s_imgui.FocusWindow("命令面板##CommandPalette");
                }
                return;
            }
            bool cefFocused = CefPanelHost.HasPanelRect && CefPanelHost.PanelRect.visible &&
                              (CefPanelHost.PanelRect.navFlags & SceneViewNavFocused) != 0;
            if (cefFocused) return;

            lock (Document)
            {
                if (Document.Play.Busy || Document.PendingConfirm || Document.SaveAsOpen ||
                    Document.SaveSubSceneOpen || s_confirmProjectManager)
                    return;

                const int KeyZ = 90;
                const int KeyY = 89;
                const int KeyS = 83;
                const int KeyD = 68;
                const int KeyDelete = 261;

                bool ctrlZ = s_imgui.KeyChordPressed(KeyZ, true, false, false);
                bool ctrlY = s_imgui.KeyChordPressed(KeyY, true, false, false) ||
                             s_imgui.KeyChordPressed(KeyZ, true, true, false);
                bool ctrlS = s_imgui.KeyChordPressed(KeyS, true, false, false);
                bool ctrlD = s_imgui.KeyChordPressed(KeyD, true, false, false);
                bool del = s_imgui.KeyChordPressed(KeyDelete, false, false, false);

                if (!ctrlZ && !ctrlY && !ctrlS && !ctrlD && !del) return;

                if (AssetsPanel.Selection != "-")
                {
                    if (ctrlZ) AssetsPanel.TryUndo();
                    else if (ctrlY) AssetsPanel.TryRedo();
                    else if (ctrlS) AssetsPanel.TrySave();
                    return;
                }

                if (Document.Instance == null) return;
                if (ctrlZ) Document.Undo();
                else if (ctrlY) Document.Redo();
                else if (ctrlS) Document.RequestSave(contentRoot);
                else if (ctrlD) Document.DuplicateSelectedEntities();
                else if (del) Document.DeleteSelectedEntities();
            }
        }

        /// <summary>
        /// SceneView（id=0）：先按上一帧内容区尺寸 1:1 重建/推进场景纹理并渲一帧，再交给 SceneView 显示。
        /// 首帧还没有内容区矩形时用 `DockingSceneTarget.InitialSize`，下一帧收敛到内容区（D4）。
        /// </summary>
        private static void DrawSceneView(string contentRoot, string defaultScene)
        {
            s_windowSceneView = 0;
            bool frameReady = false;
            bool collapsedOrHidden = s_hasSceneRect &&
                (!s_lastSceneRect.visible || s_lastSceneRect.width < 1.0f || s_lastSceneRect.height < 1.0f);
            if (s_scene != null && !collapsedOrHidden)
            {
                int targetWidth = s_hasSceneRect ? (int)Math.Round(s_lastSceneRect.width) : s_scene.Width;
                int targetHeight = s_hasSceneRect ? (int)Math.Round(s_lastSceneRect.height) : s_scene.Height;
                if (targetWidth > 0 && targetHeight > 0)
                {
                    if (!s_scene.EnsureSize(targetWidth, targetHeight, out string sizeError))
                    {
                        s_sceneError = "E_EDITOR_SHELL_SCENE：" + sizeError;
                    }
                    else if (!RenderDocument(out string renderError))
                    {
                        s_sceneError = renderError;
                        WindowOutput.Clear(s_scene.Backend, s_scene.Target);
                        frameReady = true;
                    }
                    else
                    {
                        s_sceneError = renderError;
                        frameReady = true;
                        ++s_sceneRenders;
                    }
                }
            }
            if (!frameReady && s_scene?.Ready == true)
            {
                // Keep measuring the panel while collapsed so a positive size can resume requests
                // without submitting redundant GPU clears every frame.
                if (!collapsedOrHidden)
                    WindowOutput.Clear(s_scene.Backend, s_scene.Target);
                frameReady = true;
            }
            if (frameReady)
            {
                if (Document.Instance == null && !Document.Play.Busy &&
                    !string.IsNullOrWhiteSpace(contentRoot) &&
                    (!s_hasSceneRect || (s_lastSceneRect.visible && s_lastSceneRect.width >= 160.0f)))
                {
                    if (s_imgui.Begin(SceneViewWindow, NoScrollbarFlags))
                    {
                        s_imgui.Text("未打开场景");
                        s_imgui.SameLine();
                        s_imgui.BeginDisabled(Document.Play.Busy || Document.PendingConfirm);
                        if (s_imgui.Button("新建场景##SceneViewEmptyNew"))
                            Document.RequestNew(contentRoot);
                        if (!string.IsNullOrWhiteSpace(defaultScene))
                        {
                            s_imgui.SameLine();
                            if (s_imgui.Button("打开默认场景##SceneViewEmptyOpen"))
                                Document.RequestOpen(contentRoot, defaultScene);
                        }
                        s_imgui.EndDisabled();
                    }
                    s_imgui.End();
                }
                using var scope = Profiler.Scope("Editor.SceneImage");
                SceneViewRect rect =
                    s_imgui.SceneView(SceneViewWindow, SceneViewSceneId, s_scene.Texture);
                s_lastSceneRect = rect;
                s_hasSceneRect = true;
                s_windowSceneView = 1;
                return;
            }
            // 场景纹理没建起来：仍然提交同名窗（六窗存在判据不因渲染失败而消失），只写占位文本。
            DrawMessage(SceneViewWindow, string.IsNullOrEmpty(s_sceneError) ? "等待场景视口就绪" : s_sceneError, ref s_windowSceneView);
        }

        private static (int width, int height) ComputeGameTargetSize(float availWidth, float availHeight)
        {
            int aw = Math.Max(1, (int)Math.Round(availWidth));
            int ah = Math.Max(1, (int)Math.Round(availHeight));
            double aspect = s_gamePreset switch
            {
                1 => 16.0 / 9.0,
                2 => 16.0 / 10.0,
                3 => 4.0 / 3.0,
                4 => -1.0,
                _ => 0.0,
            };
            if (aspect < 0.0) return (1280, 720);
            if (aspect <= 0.0) return (aw, ah);
            if (aw / (double)ah > aspect)
            {
                int h = ah;
                int w = Math.Max(1, (int)Math.Round(h * aspect));
                return (Math.Min(aw, w), h);
            }
            else
            {
                int w = aw;
                int h = Math.Max(1, (int)Math.Round(w / aspect));
                return (w, Math.Min(ah, h));
            }
        }

        private static SceneViewRect MapGameNavigationRect(SceneViewRect rect, int texW, int texH)
        {
            if (!rect.visible || texW <= 0 || texH <= 0 || rect.width <= 0.0f || rect.height <= 0.0f)
                return default;
            // Match IMGUIContext::DrawExternalTextureInCurrentWindow(..., fitInside=true) exact letterbox size.
            float drawW = rect.width;
            float drawH = rect.height;
            float texAspect = (float)texW / texH;
            float availAspect = drawW / drawH;
            if (MathF.Abs(texAspect - availAspect) > 0.01f)
            {
                if (availAspect > texAspect) drawW = MathF.Min(drawW, drawH * texAspect);
                else drawH = MathF.Min(drawH, drawW / texAspect);
            }
            if (drawW < 1.0f || drawH < 1.0f) return default;

            bool insideImage = float.IsFinite(rect.pointerX) && float.IsFinite(rect.pointerY) &&
                               rect.pointerX >= 0.0f && rect.pointerX <= drawW &&
                               rect.pointerY >= 0.0f && rect.pointerY <= drawH;
            float px = float.IsFinite(rect.pointerX) ? Math.Clamp(rect.pointerX * (texW / drawW), 0.0f, texW) : 0.0f;
            float py = float.IsFinite(rect.pointerY) ? Math.Clamp(rect.pointerY * (texH / drawH), 0.0f, texH) : 0.0f;
            uint flags = rect.navFlags;
            if (!insideImage) flags &= ~1u; // Clear Hovered bit when pointer is in letterbox margin.
            rect.pointerX = px;
            rect.pointerY = py;
            rect.navFlags = flags;
            return rect;
        }

        /// <summary>
        /// 内嵌停靠 Game 视口（ED-04，id=2）：
        /// 仅在页签可见时按需渲染（编辑态使用 ViewportPurpose.Game 预览，停靠试玩态直渲 GameSession）；
        /// 页签隐藏时零 GPU 提交。
        /// </summary>
        private static void DrawGameView()
        {
            s_windowGame = 0;
            s_gamePresetFreeRect = null;
            s_gamePreset16x9Rect = null;
            s_gamePreset1280x720Rect = null;
            s_gameModeToggleRect = null;

            bool open = s_imgui.Begin(GameViewWindow, NoScrollbarFlags);
            if (!open || (s_frame <= 1 && !Document.Play.ActiveDocked))
            {
                s_imgui.End();
                s_windowGame = 1;
                s_lastGameRect = default;
                s_hasGameRect = true;
                return;
            }

            // 紧凑顶部控制条：宽高比预设 + 当前分辨率 + 内嵌/独立窗切换（试玩期禁改模式）。
            for (int i = 0; i < s_gamePresetNames.Length; ++i)
            {
                if (i > 0) s_imgui.SameLine();
                string label = (s_gamePreset == i ? "[" + s_gamePresetNames[i] + "]" : s_gamePresetNames[i]) + "##GamePreset" + i;
                bool clicked = s_imgui.Button(label);
                ItemRect itemRect = s_imgui.LastItemRect();
                if (i == 0) s_gamePresetFreeRect = itemRect;
                else if (i == 1) s_gamePreset16x9Rect = itemRect;
                else if (i == 4) s_gamePreset1280x720Rect = itemRect;
                if (clicked) s_gamePreset = i;
            }
            s_imgui.SameLine();
            string rtLabel = s_gameTarget != null && s_gameTarget.Ready
                ? $"{s_gameTarget.Width}x{s_gameTarget.Height}"
                : "0x0";
            s_imgui.Text(rtLabel);
            s_imgui.SameLine();
            bool playing = Document.Play.Busy;
            s_imgui.BeginDisabled(playing);
            bool modeClicked = s_imgui.Button((Document.Play.DockedMode ? "模式:内嵌" : "模式:独立窗") + "##GamePlayMode");
            s_gameModeToggleRect = s_imgui.LastItemRect();
            s_imgui.EndDisabled();
            if (modeClicked && !playing)
                Document.Play.DockedMode = !Document.Play.DockedMode;

            bool zeroSized = s_hasGameRect && s_lastGameRect.visible &&
                (s_lastGameRect.width < 1.0f || s_lastGameRect.height < 1.0f);
            float availW = s_hasGameRect && s_lastGameRect.width >= 1.0f ? s_lastGameRect.width : DockingSceneTarget.InitialSize;
            float availH = s_hasGameRect && s_lastGameRect.height >= 1.0f ? s_lastGameRect.height : DockingSceneTarget.InitialSize;
            var (targetW, targetH) = ComputeGameTargetSize(availW, availH);

            bool hasDoc = Document.Instance != null;
            bool dockedPlay = Document.Play.ActiveDocked && Document.Play.Session != null;
            bool hasGamePipeline = GameAssembly.Rendering?.Has(ViewportPurpose.Game) == true;
            bool frameReady = false;

            if (s_gameTarget != null && !zeroSized)
            {
                if (dockedPlay)
                {
                    if (!s_gameTarget.EnsureSize(targetW, targetH, out string sizeErr))
                    {
                        s_gameError = "E_EDITOR_GAME_RT：" + sizeErr;
                    }
                    else
                    {
                        if (hasGamePipeline)
                        {
                            SceneViewRect gameNav = s_hasGameRect
                                ? MapGameNavigationRect(s_lastGameRect, s_gameTarget.Width, s_gameTarget.Height)
                                : default;
                            Document.Play.Session.Render(s_gameTarget.Backend, null, s_gameTarget.Target, EditorHostBootstrap.ToViewportInput(gameNav));
                            s_gameError = string.Empty;
                            ++s_gameRenders;
                        }
                        else
                        {
                            WindowOutput.Clear(s_gameTarget.Backend, s_gameTarget.Target);
                            s_imgui.Text("当前工程未注册 Game 视图渲染管线");
                        }
                        frameReady = true;
                    }
                }
                else if (!hasDoc)
                {
                    s_imgui.Text("当前未打开场景");
                    if (s_gameTarget.EnsureSize(Math.Min(targetW, DockingSceneTarget.InitialSize),
                            Math.Min(targetH, DockingSceneTarget.InitialSize), out _))
                    {
                        WindowOutput.Clear(s_gameTarget.Backend, s_gameTarget.Target);
                        frameReady = true;
                    }
                }
                else if (!hasGamePipeline)
                {
                    s_imgui.Text("当前工程未注册 Game 视图渲染管线");
                    if (s_gameTarget.EnsureSize(Math.Min(targetW, DockingSceneTarget.InitialSize),
                            Math.Min(targetH, DockingSceneTarget.InitialSize), out _))
                    {
                        WindowOutput.Clear(s_gameTarget.Backend, s_gameTarget.Target);
                        frameReady = true;
                    }
                }
                else
                {
                    if (!s_gameTarget.EnsureSize(targetW, targetH, out string sizeErr))
                    {
                        s_gameError = "E_EDITOR_GAME_RT：" + sizeErr;
                    }
                    else
                    {
                        s_gamePreview ??= new RenderViewport(ViewportPurpose.Game);
                        bool drawn = s_gamePreview.Draw(s_gameTarget.Target, (uint)s_gameTarget.Width, (uint)s_gameTarget.Height,
                            out string renderErr, () => Document.Instance?.Snapshot(), Document.Generation);
                        s_gamePreview.Finish(s_gameTarget.Backend, s_gameTarget.Target, drawn);
                        s_gameError = renderErr ?? string.Empty;
                        ++s_gameRenders;
                        frameReady = true;
                    }
                }
            }
            if (!frameReady && zeroSized && s_gameTarget?.Ready == true)
            {
                // Keep measuring the panel while zero-sized so restoring positive dimensions resumes rendering
                // without submitting redundant GPU work every frame.
                frameReady = true;
            }
            if (!string.IsNullOrEmpty(s_gameError)) s_imgui.Text(s_gameError);
            s_imgui.End();

            if (frameReady && s_gameTarget?.Ready == true)
            {
                using var scope = Profiler.Scope("Editor.GameImage");
                SceneViewRect rect = s_imgui.SceneView(GameViewWindow, GameViewSceneId, s_gameTarget.Texture);
                s_lastGameRect = rect;
                s_hasGameRect = true;
                s_windowGame = 1;
                return;
            }
            s_windowGame = 1;
        }

        /// <summary>资产浏览器（id=1）：CEF 实时纹理；面板未就绪时画显式错误态（CefPanelHost 负责）。</summary>
        private static void DrawAssetBrowser()
        {
            s_windowAsset = 0;
            if (CefPanelHost.Draw())
            {
                s_windowAsset = 1;
                return;
            }
            // CefPanelHost 已经画了同名窗口（显式错误态），这里只标记窗存在（六窗判据不因面板失败消失）。
            s_windowAsset = CefPanelHost.Active ? 1 : 0;
        }

        // 窗口标志：`ImGuiWindowFlags_NoScrollbar = 1 << 3`（出处：imgui.h 的同名枚举）。
        // 壳里的内容就是一张 1:1 的网页纹理 / 占位文本，不需要 ImGui 自己的滚动条——
        // 不关它会和网页纹理里烤进去的滚动条并存（用户交互验收原话「滚动条还有两个」）。
        private const int NoScrollbarFlags = 1 << 3;

        private static void DrawMessage(string title, string text, ref int flag)
        {
            bool open = s_imgui.Begin(title, NoScrollbarFlags);
            if (open)
            {
                s_imgui.Text(text);
            }
            s_imgui.End();
            flag = 1;
        }

        // ------------------------------------------------------------------------------------
        // 读数
        // ------------------------------------------------------------------------------------

        private static void WriteBlock()
        {
            var block = new StringBuilder(1400);
            Append(block, "shell_mode", Enabled ? "imgui" : "off");
            Append(block, "shell_onframe", s_frame);
            Append(block, "shell_draw", s_draw);
            // 六窗：五个具名窗 + dock 主机（dock 主机由 C++ 载体写 `shell_dock_root`，这里只写五窗标记）。
            Append(block, "shell_window_sceneview", s_windowSceneView);
            Append(block, "shell_window_game", s_windowGame);
            Append(block, "shell_window_asset", s_windowAsset);
            Append(block, "shell_window_hierarchy", s_windowHierarchy);
            Append(block, "shell_window_console", s_windowConsole);
            Append(block, "shell_window_inspector", s_windowInspector);
            Append(block, "shell_rect_sceneview", s_hasSceneRect ? RectText(s_lastSceneRect) : "-");
            Append(block, "shell_rect_game", s_hasGameRect && s_lastGameRect.visible ? RectText(s_lastGameRect) : "-");
            Append(block, "shell_rect_asset",
                CefPanelHost.HasPanelRect ? RectText(CefPanelHost.PanelRect) : "-");
            Append(block, "shell_scene_rt",
                s_scene == null ? "0x0" : s_scene.Width.ToString(CultureInfo.InvariantCulture) + "x" +
                                           s_scene.Height.ToString(CultureInfo.InvariantCulture));
            Append(block, "shell_game_rt",
                s_gameTarget == null || !s_gameTarget.Ready ? "0x0" : s_gameTarget.Width.ToString(CultureInfo.InvariantCulture) + "x" +
                                           s_gameTarget.Height.ToString(CultureInfo.InvariantCulture));
            Append(block, "shell_scene_renders", s_sceneRenders);
            Append(block, "shell_game_renders", s_gameRenders);
            Append(block, "shell_game_visible", s_hasGameRect && s_lastGameRect.visible ? 1 : 0);
            Append(block, "shell_game_focused", GameInputAllowed ? 1 : 0);
            Append(block, "script_compile_status", EditorService.ScriptStatus.Replace('\r', ' ').Replace('\n', ' '));
            if (EditorService.Compiler is { } compiler)
            {
                Append(block, "shader_active", compiler.ActiveVersion);
                Append(block, "shader_started", compiler.StartedVersion);
                Append(block, "shader_dotnet", compiler.DotnetBuilds);
                Append(block, "shader_instance", GameAssembly.Instance);
                Append(block, "shader_assembly", GameAssembly.ModuleId);
                Append(block, "shader_status", EditorService.ScriptStatus.Replace('\r', ' ').Replace('\n', ' '));
            }
            if (Environment.GetEnvironmentVariable("CASCADED_RELOAD_PROBE_RESOURCE") is string resource)
            {
                var handles = Host.GameAssets().GetGameResourceHandles(resource);
                Append(block, "script_factory_handle", handles.Factory.ToString(CultureInfo.InvariantCulture));
                Append(block, "script_resource_handle", handles.Resource.ToString(CultureInfo.InvariantCulture));
            }
            lock (Document)
            {
                Append(block, "asset_document", AssetsPanel.Selection);
                Append(block, "asset_dirty", AssetsPanel.Dirty ? 1 : 0);
                Append(block, "asset_revision", AssetsPanel.Revision.ToString(CultureInfo.InvariantCulture));
                Append(block, "asset_edit_error", AssetsPanel.Error);
                Append(block, "asset_undo", AssetsPanel.UndoCount);
                Append(block, "asset_redo", AssetsPanel.RedoCount);
                Append(block, "asset_adjust", AssetsPanel.Adjusting);
                Append(block, "reference_drag", References.Drag.Armed ? 1 : 0);
                Append(block, "reference_hover", References.Hovered ? 1 : 0);
                Append(block, "reference_changes", References.Changes.ToString(CultureInfo.InvariantCulture));
                Append(block, "reference_key", References.LastValue ?? "-");
                Append(block, "reference_error", References.Error ?? "-");
                Append(block, "reference_status", References.Status ?? "-");
                Append(block, "scene_document", Document.Key);
                Append(block, "scene_entities", Document.Instance?.Entities.Count ?? 0);
                Append(block, "scene_undo", Document.UndoCount);
                Append(block, "scene_redo", Document.RedoCount);
                Append(block, "scene_selection", Document.Selection);
                Append(block, "scene_dirty", Document.Dirty ? 1 : 0);
                Append(block, "scene_play", Document.Play.Busy ? 1 : 0);
                Append(block, "scene_play_mode", Document.Play.DockedMode ? "docked" : "popup");
                Append(block, "scene_paused", Document.Play.Paused ? 1 : 0);
                Append(block, "scene_play_step_index", Document.Play.Session?.Simulation.StepIndex ?? 0);
                Append(block, "scene_has_document", Document.Instance != null ? 1 : 0);
                Append(block, "scene_pending_confirm", Document.PendingConfirm ? 1 : 0);
                Append(block, "scene_save_as_open", Document.SaveAsOpen ? 1 : 0);
                Append(block, "toolbar_play_rect", s_toolbarPlayRect is { } tpr ? ItemRectText(tpr) : "-");
                Append(block, "toolbar_pause_rect", s_toolbarPauseRect is { } tpar ? ItemRectText(tpar) : "-");
                Append(block, "toolbar_step_rect", s_toolbarStepRect is { } tsr ? ItemRectText(tsr) : "-");
                Append(block, "menu_file_rect", s_menuFileRect is { } mfr ? ItemRectText(mfr) : "-");
                Append(block, "menu_window_rect", s_menuWindowRect is { } mwr ? ItemRectText(mwr) : "-");
                Append(block, "menu_view_rect", s_menuViewRect is { } mvr ? ItemRectText(mvr) : "-");
                Append(block, "menu_view_anim_graph_rect", s_menuViewAnimGraphRect is { } mvgr ? ItemRectText(mvgr) : "-");
                Append(block, "anim_monitor_open_topology_rect", s_animMonitorOpenTopologyRect is { } amot ? ItemRectText(amot) : "-");
                Append(block, "anim_monitor_back_assets_rect", s_animMonitorBackAssetsRect is { } amba ? ItemRectText(amba) : "-");
                Append(block, "menu_save_rect", s_menuSaveRect is { } msr ? ItemRectText(msr) : "-");
                Append(block, "menu_close_rect", s_menuCloseRect is { } mcr ? ItemRectText(mcr) : "-");
                Append(block, "confirm_save_rect", Document.ConfirmSaveRect is { } csr ? ItemRectText(csr) : "-");
                Append(block, "confirm_discard_rect", Document.ConfirmDiscardRect is { } cdr ? ItemRectText(cdr) : "-");
                Append(block, "confirm_cancel_rect", Document.ConfirmCancelRect is { } ccr ? ItemRectText(ccr) : "-");
                if (Document.Play.Busy) Append(block, "scene_play_graph", Document.Play.Session?.Viewport.LastGraphSelf ?? 0);
                Append(block, "scene_play_error", Document.Play.Error ?? "-");
                Append(block, "scene_edit_error", Document.Error);
            }
            // CEF 资产面板读数（cef-realtime-web-panel 4.2：快照链那组键换血成 CEF 等价物）：
            // 帧计数 / 回调数 / 回调内 p95 / 输入帧号差 / 面板是否显示。详细读数在 `cef_*` 块里。
            Append(block, "shell_asset_display", CefPanelHost.Displayed ? 1 : 0);
            Append(block, "asset_watch_active", EditorService.AssetReimporter?.Active == true ? 1 : 0);
            Append(block, "asset_reimport_count", EditorService.AssetReimporter?.ReimportCount ?? 0L);
            Append(block, "asset_reimport_skipped", EditorService.AssetReimporter?.SkippedCount ?? 0L);
            Append(block, "asset_reimport_errors", EditorService.AssetReimporter?.ErrorCount ?? 0L);
            Append(block, "asset_hot_reload_gen", Assets.AssetHotReloadHub.Generation);
            Append(block, "asset_last_error", Sanitize(EditorService.AssetReimporter?.LastError ?? "-"));
            Append(block, "shell_cef_frame_count", CefPanelHost.FrameCount);
            Append(block, "shell_cef_input_inject_frame", CefPanelHost.InputInjectFrame);
            Append(block, "shell_cef_input_reflect_frame", CefPanelHost.InputReflectFrame);
            Append(block, "shell_error", s_error.Length == 0 ? "-" : Sanitize(s_error));
            Append(block, "project_shader_console", Sanitize(projectShaderConsole ?? string.Empty));
            Append(block, "shell_scene_error", s_sceneError.Length == 0 ? "-" : Sanitize(s_sceneError));
            Append(block, "shell_panel_error",
                CefPanelHost.LastError.Length == 0 ? "-" : Sanitize(CefPanelHost.LastError));
            Append(block, "shell_shutdown", s_shutdown ? 1 : 0);
            Append(block, "shell_udf_path", ShellDataFolder());
            Append(block, "shell_udf_cleanup", s_shutdownCleanup);
            string path = ReadingsPath();
            if (string.IsNullOrEmpty(path))
            {
                return;
            }
            try
            {
                EditorReadings.Append(path, block.ToString());
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                Host.LogFromEditor($"Editor readings frame {s_frame}: {ex.Message}");
            }
        }

        /// <summary>壳的资产面板 UDF 路径（WebView2 快照链退役后不再使用；保留读数键的占位语义）。</summary>
        private static string ShellDataFolder()
        {
            return Path.Combine(CascadedTemp.Root, "cascaded-editor-imgui-shell");
        }

        private static string RectText(SceneViewRect rect)
        {
            return rect.x.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.y.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.width.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.height.ToString("F2", CultureInfo.InvariantCulture);
        }

        /// <summary>读数文件路径：Start 时缓存的快照（关停读数不依赖进程收尾时的环境变量）。</summary>
        private static string ReadingsPath()
        {
            return s_readingsPath;
        }

        private static void Write(string line)
        {
            string path = ReadingsPath();
            if (string.IsNullOrEmpty(path))
            {
                return;
            }
            try
            {
                EditorReadings.Append(path, line + "\n");
            }
            catch (Exception)
            {
                // 同上。
            }
        }

        private static void Append(StringBuilder block, string key, object value)
        {
            block.Append(key).Append('=')
                .Append(Convert.ToString(value, CultureInfo.InvariantCulture))
                .Append('\n');
        }

        private static string Sanitize(string text)
        {
            if (string.IsNullOrEmpty(text))
            {
                return "-";
            }
            char[] buffer = text.ToCharArray();
            for (int index = 0; index < buffer.Length; ++index)
            {
                if (char.IsWhiteSpace(buffer[index]))
                {
                    buffer[index] = '_';
                }
            }
            return new string(buffer);
        }

        // ---- 反向接口绑定（与 AssetBrowserProbe / DockingFrameProbe 同一口径：跨模块只走函数表）----

        private delegate void BindTableDelegate(byte* table);

        private static void BindInterface(EngineApiMirror* api, uint interfaceId, string name, BindTableDelegate bind,
            out void* instance)
        {
            instance = null;
            uint size = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, 0, null, null);
            if (size == 0)
            {
                throw new InvalidOperationException("取 " + name + " 函数表失败：编号 " + interfaceId +
                                                    " 没有登记（kBindingPolicies / 登记表缺行？）");
            }
            byte* table = stackalloc byte[(int)size];
            void* instanceLocal = null;
            uint written = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, size, table,
                &instanceLocal);
            instance = instanceLocal;
            if (written != size || (name == "IImGui" && instance == null))
            {
                throw new InvalidOperationException("取 " + name + " 函数表失败：写入 " + written + " / " + size +
                                                    " 字节，实例 " + ((long)instance));
            }
            bind(table);
        }
    }
}
