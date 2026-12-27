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

        /// <summary>SceneView 的 scene id：0 留给主场景（资产浏览器固定 1，不撞号）。</summary>
        internal const int SceneViewSceneId = 0;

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
        private static readonly EditorSceneDocument Document = new();
        internal static GameSession AdvancePlay(Scripting.Generated.Bindings.Cawindow.IWindowSystem windows,
            Scripting.Generated.Bindings.Cawindow.IWindow host, bool offscreen)
        {
            lock (Document) return Document.Play.Advance(windows, host, offscreen);
        }

        internal static void FinishPlay(string error = null)
        {
            lock (Document) Document.Play.Finish(error);
        }
        private static RenderViewport preview;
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
                string ticket = References.Drag.Request(client, root, command.DetailPath, command.Gesture, command.Ticket);
                return new { ticket };
            }
        }

        internal static string CreateAsset(string root, EditorCommand command)
        {
            lock (Document)
            {
                if (!Active) throw new InvalidOperationException("资产编辑器未启用");
                if (Document.Play.Busy) throw new InvalidOperationException("试玩期间资产只读，不能新建");
                return Assets.AssetDatabase.Current.CreateDeclared(root, command.Directory, command.LeafName,
                    command.Generation, command.TypeId);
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
        }

        private static string projectShaderConsole;

        private static bool RenderDocument(out string error)
        {
            using var scope = Profiler.Scope("Editor.RenderDocument");
            Scene.Scene Snapshot() => Document.Instance?.Snapshot();
            preview ??= new RenderViewport(ViewportPurpose.Preview);
            string selected = Document.Selection == "-" ? null : Document.Selection;
            Action<string> onSelect = Document.Play.Busy
                ? null
                : id => Document.SelectFromPreview(id, AssetsPanel.Deselect);
            Action<string, TransformEditPhase, float3, float3, float3> onTransformEdit = Document.Play.Busy
                ? null
                : (id, phase, pos, rot, scale) => Document.ApplyPreviewTransformEdit(id, phase, pos, rot, scale);
            return preview.Draw(s_scene.Target, (uint)s_scene.Width, (uint)s_scene.Height, out error,
                Snapshot, Document.Generation, Document.Play.Busy ? default : s_lastSceneRect, selected, onSelect, onTransformEdit);
        }
        private static bool s_initialized;
        private static bool s_active;
        private static bool s_shutdown;
        private static bool s_initialSceneAttempted;
        private static string s_error = string.Empty;
        private static string s_sceneError = string.Empty;
        private static string s_initialSceneError = string.Empty;
        private static string s_shutdownCleanup = "-";
        private static int s_frame;
        private static int s_draw;
        private static int s_sceneRenders;
        private static int s_windowSceneView;
        private static int s_windowAsset;
        private static int s_windowHierarchy;
        private static int s_windowConsole;
        private static int s_windowInspector;
        private static SceneViewRect s_lastSceneRect;
        private static bool s_hasSceneRect;
        private static string s_lastReadingsStateKey = string.Empty;

        private static string CurrentStateKey()
        {
            string rt = s_scene == null ? "0x0" : s_scene.Width + "x" + s_scene.Height;
            string rect = s_hasSceneRect ? RectText(s_lastSceneRect) : "-";
            lock (Document)
            {
                return rt + "|" + rect + "|" + Document.Selection + "|" + (Document.Play.Busy ? "1" : "0");
            }
        }

        internal static System.Collections.Generic.Dictionary<string, object> AgentShellSnapshot()
        {
            string rt = s_scene == null
                ? "0x0"
                : s_scene.Width.ToString(CultureInfo.InvariantCulture) + "x" +
                  s_scene.Height.ToString(CultureInfo.InvariantCulture);
            string svRect = s_hasSceneRect ? RectText(s_lastSceneRect) : "-";
            string selection;
            int play;
            string runRect;
            string stopRect;
            string playTransformsDigest = "-";
            lock (Document)
            {
                selection = Document.Selection ?? "-";
                play = Document.Play.Busy ? 1 : 0;
                runRect = Document.RunButtonRect is { } r ? ItemRectText(r) : "-";
                stopRect = Document.StopButtonRect is { } s ? ItemRectText(s) : "-";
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
                ["scene_selection"] = selection,
                ["scene_play"] = play,
                ["scene_play_transforms_digest"] = playTransformsDigest,
                ["dpi_scale"] = Host.MainWindowDpiScale(),
                ["inspector_run_rect"] = runRect,
                ["inspector_stop_rect"] = stopRect,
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
                // 资产浏览器面板：CEF 实时帧（cef-realtime-web-panel 3.2）。失败时面板画显式错误态。
                CefPanelHost.Start(s_imgui, ReadingsPath());
                s_active = true;
                s_initialSceneAttempted = false;
                s_initialSceneError = string.Empty;
                Environment.SetEnvironmentVariable("CASCADED_EDITOR_UI_HANDLE",
                    s_uiHandle.ToString(CultureInfo.InvariantCulture));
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
            Environment.SetEnvironmentVariable("CASCADED_EDITOR_UI_HANDLE", null);
            FinishPlay();
            lock (Document) { References.Begin(null, null, null); AssetsPanel.Shutdown(); }
            // 资产面板：CEF 关浏览器 + CDP 断开（读数 cef_closed/cef_browser_closed 由面板自己写）。
            CefPanelHost.Shutdown();
            s_shutdownCleanup = CefPanelHost.Active ? "cef-shutdown-partial" : "cef-closed";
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
            string projectRoot = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT")
                ?? Environment.GetEnvironmentVariable("CASCADED_MOUNTED_PROJECT_ROOT");
            if (string.IsNullOrWhiteSpace(projectRoot)) return;
            string contentRoot = Path.Combine(projectRoot, "CAResources");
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

        private static void Draw()
        {
            s_draw = 0;
            if (s_imgui == null)
            {
                return;
            }
            TryOpenInitialScene();
            using (Profiler.Scope("Editor.SceneView"))
                lock (Document) DrawSceneView();
            using (Profiler.Scope("Editor.AssetBrowser"))
                DrawAssetBrowser();
            using var panels = Profiler.Scope("Editor.Panels");
            if (s_imgui.Begin(HierarchyWindow, 0))
            {
                lock (Document) Document.DrawHierarchy(s_imgui, AssetsPanel.Deselect);
            }
            s_imgui.End();
            s_windowHierarchy = 1;
            if (s_imgui.Begin(ConsoleWindow, 0))
            {
                s_imgui.Text(EditorService.ScriptStatus);
                string status = Environment.GetEnvironmentVariable("CASCADED_PROJECT_SHADER_STATUS");
                projectShaderConsole = status;
                if (!string.IsNullOrEmpty(status)) s_imgui.Text(status);
                if (!string.IsNullOrEmpty(s_initialSceneError)) s_imgui.Text(s_initialSceneError);
                if (!string.IsNullOrEmpty(s_sceneError)) s_imgui.Text(s_sceneError);
            }
            s_imgui.End();
            s_windowConsole = 1;
            if (s_imgui.Begin(InspectorWindow, 0))
            {
                lock (Document)
                {
                    var root = AssetsPanel.Root ?? Document.Root;
                    string target = Document.Play.Busy ? null :
                        $"{GameAssembly.Instance}:{AssetsPanel.Epoch}:{Document.Generation}:{Document.Selection}";
                    References.Begin(s_imgui, root, target);
                    if (!AssetsPanel.Draw(s_imgui, Document.Play)) Document.DrawInspector(s_imgui);
                }
            }
            else lock (Document) { AssetsPanel.CancelInteraction(); References.Begin(null, null, null); }
            s_imgui.End();
            s_windowInspector = 1;
            s_draw = 1;
        }

        /// <summary>
        /// SceneView（id=0）：先按上一帧内容区尺寸 1:1 重建/推进场景纹理并渲一帧，再交给 SceneView 显示。
        /// 首帧还没有内容区矩形时用 `DockingSceneTarget.InitialSize`，下一帧收敛到内容区（D4）。
        /// </summary>
        private static void DrawSceneView()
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
            Append(block, "shell_window_asset", s_windowAsset);
            Append(block, "shell_window_hierarchy", s_windowHierarchy);
            Append(block, "shell_window_console", s_windowConsole);
            Append(block, "shell_window_inspector", s_windowInspector);
            Append(block, "shell_rect_sceneview", s_hasSceneRect ? RectText(s_lastSceneRect) : "-");
            Append(block, "shell_rect_asset",
                CefPanelHost.HasPanelRect ? RectText(CefPanelHost.PanelRect) : "-");
            Append(block, "shell_scene_rt",
                s_scene == null ? "0x0" : s_scene.Width.ToString(CultureInfo.InvariantCulture) + "x" +
                                           s_scene.Height.ToString(CultureInfo.InvariantCulture));
            Append(block, "shell_scene_renders", s_sceneRenders);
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
                Append(block, "scene_selection", Document.Selection);
                Append(block, "scene_dirty", Document.Dirty ? 1 : 0);
                Append(block, "scene_play", Document.Play.Busy ? 1 : 0);
                if (Document.Play.Busy) Append(block, "scene_play_graph", Document.Play.Session?.Viewport.LastGraphSelf ?? 0);
                Append(block, "scene_play_error", Document.Play.Error ?? "-");
                Append(block, "scene_edit_error", Document.Error);
            }
            // CEF 资产面板读数（cef-realtime-web-panel 4.2：快照链那组键换血成 CEF 等价物）：
            // 帧计数 / 回调数 / 回调内 p95 / 输入帧号差 / 面板是否显示。详细读数在 `cef_*` 块里。
            Append(block, "shell_asset_display", CefPanelHost.Displayed ? 1 : 0);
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
