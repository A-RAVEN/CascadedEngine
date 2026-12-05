// editor-imgui-shell 2.1 / 3.1（design D3 / D4 / D5 / D7）：生产编辑器的 **ImGui 壳**。
//
// 它是什么：`CASCADED_EDITOR_UI=imgui` 时由 `EditorService` 启动的 C# IImGuiUI 实现。C++ 侧的编辑器
// 载体（GPUBackendTester 的编辑器模式）在 `CASCADED_IMGUI_DOCKING_FRAME=1` 的门控帧路径里每帧调
// `OnFrame`，壳在这里画五个窗（全部用 IMGUIContext.cpp 的 DockBuilder 名单现有英文名）：
//   * `SceneView`（scene id=0）—— 外部 GPUTexture，内容与 EditorSceneView 同款（三红顶点三角 +
//     着色器 Shaders/Test/TestSimpleTriangle + 清屏 (0,0.5,0,1)），经 `DockingSceneTarget` 渲、不 Present；
//     纹理尺寸按 SceneView 返回的内容区 1:1 重建（D4）；
//   * `资产浏览器`（scene id=1）—— cef-realtime-web-panel 3.2 起是 **CEF 实时帧**（`CefPanelHost`：
//     CEF 原生鼠标输入 + C# 迷你 CDP oracle）；3.3 起 CEF 视图尺寸跟随本窗内容区（每帧 Draw 后
//     `Resize` → `WasResized`），纹理即内容区宽高比，`SceneView` 按内容区 1:1 画出、不再拉伸；
//     旧的 WebView2 快照链（AssetBrowserProbe 嵌入模式）
//     不再参与生产壳，`WebViewPanelHost` 类本身与其快照能力保留给两个独立用例。
//   * `Hierarchy` / `Console` / `Inspector` —— 占位文本（真 Hierarchy / 检查器 / 命令协议都是后续批，
//     本批不做）。Inspector 是 editor-unity-layout 1.2 新增的右栏占位窗（窗口名沿用 C++ 名单既有契约，
//     内容=「未选中对象」）。
//
// 与既有壳的关系：不改 EditorSceneView 语义（它继续服务 WebView2 壳的 backbuffer 像素证据），也不改
// AssetBrowserProbe 的 SceneId=1；复用它的面板机制而不是复制一份。UI=imgui 时 EditorService 强制
// 仅后端（SHELL=off）：不建 WebView2 编辑器壳窗，HTTP/WS 供数照常。
//
// 读数（design D7）：本壳写 `shell_*`（OnFrame 计数 / 五窗绘制标记 / 内容区 / 捕获计数 / 输入帧号 /
// 关停与 UDF 收尾）；C++ 载体补写 `shell_frame` / `shell_pump` / `shell_platform_viewports` /
// `shell_hung` / `shell_winrect_*` / `shell_dock_root`（这些是 ImGui 平台视口与 Win32 消息泵的概念，
// 托管侧取不到）。两边写同一个 `CASCADED_EDITOR_READINGS_FILE`，用例按键逐个核对，缺键判红。
//
// 门控：
//   * `CASCADED_EDITOR_UI=imgui`（不区分大小写）—— 唯一开关；未设 = 本类零行为（webview 默认零回归）。
//   * `CASCADED_CEF_GATE` / `CASCADED_CEF_PANEL_URL` / `CASCADED_CEF_PANEL_MOUSE*` —— 透传给
//     `CefPanelHost`（红态构造与 headless 输入注入，见该类注释）。
//
// cef-realtime-web-panel 3.2：资产面板的纹理源/输入/oracle 全部换成 CEF 链（`CefPanelHost`）。
// 旧的 `CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 随 WebView2 快照链退役删除（代码 + README 配置表），
// 不再读取、不再写 `shell_capture_*` 读数。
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
        private static bool s_initialized;
        private static bool s_active;
        private static bool s_shutdown;
        private static string s_error = string.Empty;
        private static string s_sceneError = string.Empty;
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

        /// <summary>实现类：C++ 门控帧路径每帧调用一次（主线程）。</summary>
        private sealed class ShellUI : ImGuiUIBase
        {
            public override void OnFrame()
            {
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
                try
                {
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
            // 资产面板：CEF 关浏览器 + CDP 断开（读数 cef_closed/cef_browser_closed 由面板自己写）。
            CefPanelHost.Shutdown();
            s_shutdownCleanup = CefPanelHost.Active ? "cef-shutdown-partial" : "cef-closed";
            if (s_scene != null)
            {
                s_scene.Dispose();
                s_scene = null;
            }
            WriteBlock();
            Host.LogFromEditor("[ImGui 壳] 已关闭（资产面板收尾：" + s_shutdownCleanup + "）");
        }

        // ------------------------------------------------------------------------------------
        // OnFrame：画四个窗（D3）
        // ------------------------------------------------------------------------------------

        private static void Draw()
        {
            s_draw = 0;
            if (s_imgui == null)
            {
                return;
            }
            DrawSceneView();
            DrawAssetBrowser();
            DrawPlaceholder(HierarchyWindow, "Hierarchy：占位窗（真 Hierarchy 后续批）", ref s_windowHierarchy);
            DrawPlaceholder(ConsoleWindow, "Console：占位窗（日志/命令协议后续批）", ref s_windowConsole);
            // editor-unity-layout 1.2：右栏 Inspector 占位窗（内容固定一行「未选中对象」；真实检查器内容
            // 留给后续 change 接 asset-browser-v2 的选中态）。
            DrawPlaceholder(InspectorWindow, "未选中对象", ref s_windowInspector);
            s_draw = 1;
        }

        /// <summary>
        /// SceneView（id=0）：先按上一帧内容区尺寸 1:1 重建/推进场景纹理并渲一帧，再交给 SceneView 显示。
        /// 首帧还没有内容区矩形时用 `DockingSceneTarget.InitialSize`，下一帧收敛到内容区（D4）。
        /// </summary>
        private static void DrawSceneView()
        {
            s_windowSceneView = 0;
            if (s_scene != null)
            {
                int targetWidth = s_hasSceneRect ? (int)Math.Round(s_lastSceneRect.width) : s_scene.Width;
                int targetHeight = s_hasSceneRect ? (int)Math.Round(s_lastSceneRect.height) : s_scene.Height;
                if (targetWidth > 0 && targetHeight > 0)
                {
                    if (!s_scene.EnsureSize(targetWidth, targetHeight, out string sizeError))
                    {
                        s_sceneError = "E_EDITOR_SHELL_SCENE：" + sizeError;
                    }
                    else if (!s_scene.RenderEditorScene(out string renderError))
                    {
                        s_sceneError = "E_EDITOR_SHELL_SCENE：" + renderError;
                    }
                    else
                    {
                        ++s_sceneRenders;
                    }
                }
            }
            if (s_scene != null && s_scene.Ready)
            {
                SceneViewRect rect =
                    s_imgui.SceneView(SceneViewWindow, SceneViewSceneId, s_scene.Texture);
                s_lastSceneRect = rect;
                s_hasSceneRect = true;
                s_windowSceneView = 1;
                return;
            }
            // 场景纹理没建起来：仍然提交同名窗（六窗存在判据不因渲染失败而消失），只写占位文本。
            DrawPlaceholder(SceneViewWindow, "SceneView：场景纹理未就绪", ref s_windowSceneView);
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

        private static void DrawPlaceholder(string title, string text, ref int flag)
        {
            bool open = s_imgui.Begin(title, NoScrollbarFlags);
            if (open)
            {
                s_imgui.Text(text);
                // 留几行空文本，让占位窗有最小高度（与既有探针的占位写法一致）。
                for (int blank = 0; blank < 6; ++blank)
                {
                    s_imgui.Text(" ");
                }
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
            // CEF 资产面板读数（cef-realtime-web-panel 4.2：快照链那组键换血成 CEF 等价物）：
            // 帧计数 / 回调数 / 回调内 p95 / 输入帧号差 / 面板是否显示。详细读数在 `cef_*` 块里。
            Append(block, "shell_asset_display", CefPanelHost.Displayed ? 1 : 0);
            Append(block, "shell_cef_frame_count", CefPanelHost.FrameCount);
            Append(block, "shell_cef_input_inject_frame", CefPanelHost.InputInjectFrame);
            Append(block, "shell_cef_input_reflect_frame", CefPanelHost.InputReflectFrame);
            Append(block, "shell_error", s_error.Length == 0 ? "-" : Sanitize(s_error));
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
                File.AppendAllText(path, block.ToString(), new UTF8Encoding(false));
            }
            catch (Exception)
            {
                // 读数写不进去不影响引擎行为；C++ 侧读不到会自己报"没有读数"。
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
                File.AppendAllText(path, line + "\n", new UTF8Encoding(false));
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
