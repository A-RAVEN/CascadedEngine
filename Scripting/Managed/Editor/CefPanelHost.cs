// CEF 实时资产面板的托管宿主（cef-realtime-web-panel 3.2 / design D4）。
//
// 它替换的是 ImGuiEditorShell 里原来那套 WebView2 快照链（AssetBrowserProbe.BeginEmbedded /
// DrawEmbedded / 捕获间隔），职责分三块（design D4 的分工）：
//   * 纹理：ICefPanel 每帧 Pump 推进 CEF、把后端 pooled 纹理交给 `IImGui.SceneView("资产浏览器", 1, tex)`；
//     视图尺寸**跟随面板内容区**（每帧 Draw 拿到内容区矩形后 Resize → CEF WasResized；纹理即为内容区
//     宽高比，显示端因此 1:1，不再把固定 1280×720 纹理拉伸进小面板 —— cef-realtime-web-panel 3.3）；
//   * 输入：ImGui 鼠标位置（主视口相对）→ 面板内容区命中 → 换算到 **当前 CEF 视图尺寸**（不写死 1280×720）
//     → CEF 原生 SendMouse*（不再走 CDP Input.dispatchMouseEvent）；
//   * oracle：C# 迷你 CDP 客户端（CefCdpClient）读 DOM 真值（条目数/顶层目录/details.open），
//     断言沿用 editor-imgui-shell 已验证的那组（AssetBrowserProbe.AssetTreeScript 原样复用）；
//     另读 `window.innerWidth/innerHeight`（`cef_page_size`）作为「视图与页面视口等宽高」判据的 oracle。
//
// 门控：
//   * `CASCADED_CEF_PANEL_URL` —— 面板 URL（测试要换 D1a 动态页 / assets.html；不设时用编辑器服务）；
//   * `CASCADED_CEF_PANEL_MOUSE*` —— headless 合成鼠标注入（与 AssetBrowserProbe 同一约定）；
//   * `CASCADED_CEF_GATE=snapshot-fallback` —— 强制退回 WebView2 快照纹理（红态构造：实时性断言必须判红）；
//   * `CASCADED_CEF_GATE=no-view-follow` —— 视图不跟随内容区（红态构造：尺寸判据必须判红）。
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.CefWebview;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Bindings.ImguiDisplay;

namespace Scripting.Managed.Editor
{
    internal static unsafe class CefPanelHost
    {
        // ---- Win32 轮询（真实鼠标；见「输入」段字段注释）----
        [StructLayout(LayoutKind.Sequential)]
        private struct NativePoint
        {
            public int X;
            public int Y;
        }

        [DllImport("user32.dll")]
        private static extern bool GetCursorPos(out NativePoint point);

        [DllImport("user32.dll")]
        private static extern bool ClientToScreen(IntPtr hwnd, ref NativePoint point);

        [DllImport("user32.dll")]
        private static extern short GetAsyncKeyState(int virtualKey);

        /// <summary>窗口名（**必须与 IMGUIContext.cpp 的 DockBuilder 名单逐字一致**）。</summary>
        internal const string WindowTitle = "资产浏览器";

        /// <summary>scene id（0 留给 SceneView；C++ 用例按 1 读内容区矩形）。</summary>
        internal const int SceneId = 1;

        /// <summary>
        /// oracle 里读页面视口的脚本（window.innerWidth/innerHeight）。D1a 页没有资产树，不能用
        /// AssetTreeScript 第 9 段 —— 它在页面没有 #asset-tree 时直接返回 "none"。
        /// </summary>
        private const string PageSizeScript = "window.innerWidth+'x'+window.innerHeight";

        internal const string UrlVariable = "CASCADED_CEF_PANEL_URL";
        internal const string MouseVariable = "CASCADED_CEF_PANEL_MOUSE";
        internal const string MouseButtonVariable = "CASCADED_CEF_PANEL_MOUSE_BUTTON";
        internal const string MouseWheelVariable = "CASCADED_CEF_PANEL_MOUSE_WHEEL";
        internal const string GateVariable = "CASCADED_CEF_GATE";
        internal const string CdpPortVariable = "CASCADED_CEF_CDP_PORT";

        /// <summary>CDP 端口默认值（与 CefCommon.h 的 kDefaultCdpPort 同步；编辑器端口段 18390–18399 之内）。</summary>
        internal const int DefaultCdpPort = 18395;

        private const int NoScrollbarFlags = 1 << 3;
        // GLFW 的滚动偏移一格 = WHEEL_DELTA = 120（Win32 平台常量）；CEF 的 SendMouseWheelEvent 以像素计。
        private const int WheelPixelsPerNotch = 120;
        // oracle 轮询节奏：每 6 帧（约 100ms）一次；点击后立即请求一次（输入帧号差判据靠它）。
        private const int OraclePollInterval = 6;
        // 点击后等待 DOM 反映的帧数上限（判定窗，超过即写超时读数，不静默当作没发生）。
        private const int InputReflectTimeoutFrames = 60;

        private static IImGui s_imgui;
        private static ICefPanel s_panel;
        private static void* s_panelInstance;
        private static CefPanelCallbackImpl s_callback;
        private static ulong s_callbackHandle;
        private static string s_readingsPath = string.Empty;
        private static string s_url = string.Empty;
        private static string s_error = string.Empty;
        private static string s_oracleError = string.Empty;
        private static bool s_started;
        private static bool s_fallback;
        private static bool s_shutdown;
        private static int s_tick;
        private static int s_display;
        private static SceneViewRect s_lastRect;
        private static bool s_hasLastRect;
        // dock-drop-retarget 1.3 / design D4：页签可见性 —— `CefPanelHost.Draw` 把
        // `IImGui.SceneView` 返回值里的 `visible`（= C++ 侧 `ImGui::Begin` 的返回值）记在这里：
        // 1 = 面板页签是节点里选中的那一个（内容真的在画），0 = 已并入节点但页签未选中 / 折叠。
        // 初值按可见处理：首帧之前 `s_lastRect` 为空，PumpInput 本来就在更早的分支返回。
        private static int s_tabVisible = 1;
        // ---- 视图尺寸跟随（cef-realtime-web-panel 3.3）----
        // s_viewWidth/Height = 当前 CEF 视图尺寸（物理像素，等于给 ICefPanel::Resize 的值）；
        // 输入映射与读数都用它，不写死 1280×720。首帧前用主窗尺寸做初始值，Draw 拿到内容区后收敛。
        private static int s_viewWidth = 1;
        private static int s_viewHeight = 1;
        private static int s_viewResizes;
        private static string s_viewResizeLast = "-";
        // 红态门控 CASCADED_CEF_GATE=no-view-follow：跳过 ApplyViewSize（尺寸判据必须判红）。
        private static bool s_viewFollowOff;
        // oracle 读回的页面视口（window.innerWidth/innerHeight，CSS px；device scale = 1 ⇒ 物理像素）。
        private static int s_pageWidth;
        private static int s_pageHeight;
        private static string s_pageSize = "-";
        private static int s_frameCount;
        private static int s_waitingFirstFrame;
        private static int s_loadEndStatus = -1;
        private static int s_consoleCount;
        // 反向回调（C# 实现、引擎调）的到达计数：证明绑定层的 ICefPanelCallback 真被调到了。
        private static int s_onFrameReadyCalls;
        private static int s_onLoadEndCalls;
        private static string s_lastConsole = "-";

        // ---- oracle 读数（与 AssetBrowserProbe 的 asset_tree_* 同义，前缀 cef_）----
        private static CefCdpClient s_cdp;
        private static string s_cdpError = string.Empty;
        // 连接失败后的重试闸（Environment.TickCount64 口径）：避免每 6 帧一次 15 秒硬等。
        private static long s_cdpRetryBlockedUntilTicks;
        private static int s_oraclePolls;
        private static string s_treeFiles = "-";
        private static string s_treeVisible = "-";
        private static string s_treeTop = "-";
        private static string s_treeOpen = "-";
        private static string s_treeSummary = "-";
        private static string s_treePresent = "0";
        private static string s_treeDirRects = "-";
        private static string s_treeRefreshRect = "-";
        private static string s_treeRect = "-";
        private static string s_connectionStatus = "-";
        // ---- asset-browser-v2 追加段（11-16）：选中 / 详情 / 每库模块子行数 / 过滤串 / 首个可见文件行 ----
        private static string s_treeSelected = "-";
        private static string s_treeDetailsPath = "-";
        private static string s_treeDetailsText = "-";
        private static string s_treeModuleCounts = "-";
        private static string s_treeFilter = "-";
        private static string s_treeFirstFile = "-";
        // ---- 测试用脚本求值通道（asset-browser-v2 3.1：过滤输入 / 过期丢弃的双击构造都要页面里执行 JS）----
        internal const string EvaluationVariable = "CASCADED_CEF_PANEL_EVAL";
        private static string s_evalScript = string.Empty;
        private static string s_evalLastScript = string.Empty;
        private static int s_evalSeq;
        private static string s_evalResult = "-";

        // ---- 输入 ----
        private static bool s_previousButtonDown;
        private static int s_forwardInject;
        private static int s_forwardSkip;
        private static int s_forwardWheel;
        private static int s_inputInjectFrame = -1;
        private static int s_inputReflectFrame = -1;
        private static string s_inputBaselineOpen = string.Empty;
        private static bool s_waitingForReflect;
        private static int s_waitingSinceTick;
        private static int s_inputTimeout;

        // ---- 真实滚轮（与 AssetBrowserProbe 同一机制：事件窗口局部坐标 → 主视口相对）----
        private static IWindowSystem s_windowSystem;
        private static float s_wheelMainX;
        private static float s_wheelMainY;
        private static float s_pendingWheel;
        private static bool s_scrollInstalled;
        private static int s_wheelEvents;
        private static string s_wheelLast = "-";

        // ---- 真实鼠标光标/按键（主视口相对坐标；Win32 轮询，不用窗口系统的单槽回调）----
        // 为什么不用 IWindowSystem.SetCursorPosCallback / SetMouseButtonCallback：这两个槽位是**单订阅**的，
        // IMGUIContext 在 Initialize 里已经用它们给 ImGui 喂输入（ImGui_ImplGlfw_CursorPosCallback /
        // MouseButtonCallback，IMGUIContext.cpp:1103-1104）。面板再注册一次会把 ImGui 的真实鼠标输入顶掉
        // （拖窗/悬停全失效）—— 2026-12-02 交互壳点击失败即由此暴露，已改回轮询。
        // 坐标口径：GetCursorPos（屏幕物理像素）− 主窗客户区原点（ClientToScreen(0,0)）= 主视口相对坐标；
        // 引擎侧 io.DisplaySize = GetWindowSize、io.DisplayFramebufferScale = 1（IMGUIContext.cpp:561-564），
        // 所以 ImGui 全局坐标就是这套物理像素坐标；停靠态与平台视口（浮窗）同一原点（浮窗的 ImGui 坐标
        // 也以主窗客户区原点为原点），浮窗态不需要另加换算。
        private static int s_cursorEvents;
        private static int s_buttonEvents;
        private static int s_cursorHits;
        private static string s_cursorLast = "-";
        private static string s_mouseScreen = "-";
        private static string s_mouseOrigin = "-";
        private static string s_mainHwnd = "-";
        private static string s_hwndOrigin = "-";
        private static string s_mainWindowPos = "-";
        // 输入路径诊断（交互验收排查）：PumpInput 进入次数 / 提前返回原因 / 坐标来源 / 坐标读取错误。
        private static int s_pumpTicks;
        private static string s_pumpEarly = "-";
        private static string s_mouseSource = "none";
        private static string s_mouseError = "-";

        internal static bool Active => s_started && !s_shutdown;
        internal static string LastError => s_error;
        internal static bool Displayed => s_display != 0;
        internal static int FrameCount => s_frameCount;
        internal static int InputInjectFrame => s_inputInjectFrame;
        internal static int InputReflectFrame => s_inputReflectFrame;
        internal static bool FramesAdvancing => s_frameCount > 0;
        internal static string OracleOpenDirs => s_treeOpen;
        internal static SceneViewRect PanelRect => s_lastRect;
        internal static bool HasPanelRect => s_hasLastRect;

        /// <summary>反向事件回调：CEF 每成功拷一帧 / 加载结束 / console 消息时被调（主线程、Pump 内）。</summary>
        private sealed class CefPanelCallbackImpl : CefPanelCallbackBase
        {
            public override void OnFrameReady(int frameIndex)
            {
                s_frameCount = frameIndex;
                // 反向回调可达性计数：3.1 的判据要证明"C# 侧真的收到 OnFrameReady"，不能只看
                // C++ 侧的 FrameCount（那是拷贝计数，不经过绑定层）。
                ++s_onFrameReadyCalls;
            }

            public override void OnLoadEnd(int httpStatus)
            {
                s_loadEndStatus = httpStatus;
                ++s_onLoadEndCalls;
            }

            public override void OnConsoleMessage()
            {
                ++s_consoleCount;
                string text = s_panel == null ? string.Empty : s_panel.LastConsoleMessage();
                s_lastConsole = string.IsNullOrEmpty(text) ? "-" : Sanitize(text);
            }
        }

        /// <summary>
        /// 启动面板（由 `ImGuiEditorShell.Start` 调一次）。失败写命名错误码并保持 `Active=false`，
        /// 但**不会**让壳崩溃：Draw 会画显式错误态。
        /// </summary>
        internal static void Start(IImGui imgui, string readingsPath)
        {
            s_imgui = imgui;
            s_readingsPath = readingsPath ?? string.Empty;
            s_viewFollowOff = string.Equals(Environment.GetEnvironmentVariable(GateVariable), "no-view-follow",
                StringComparison.OrdinalIgnoreCase);
            if (Environment.GetEnvironmentVariable(GateVariable) == "snapshot-fallback")
            {
                // 红态构造：强制退回 WebView2 快照纹理。CEF 面板不创建，实时性断言必须因此判红。
                s_fallback = true;
                AssetBrowserProbe.BeginEmbedded(s_readingsPath);
                // Tick 在 fallback 下直接返回（没有 CEF 面板可泵），所以读数必须在这里落一次：
                // 否则判据方既看不到帧也看不到错误码，只能报"无信号"而不是"红态成立"。
                try
                {
                    WriteBlock();
                }
                catch (Exception ex)
                {
                    s_error = "E_CEF_PANEL_READINGS：" + ex.GetType().Name + ":" + ex.Message;
                }
                Host.LogFromEditor("[CEF 面板] 门控 snapshot-fallback：强制退回 WebView2 快照纹理（红态构造）");
                return;
            }
            try
            {
                EngineApiMirror* api = Host.EngineApi();
                if (api == null)
                {
                    s_error = "E_CEF_PANEL_API：引擎函数表未就绪";
                    return;
                }
                BindInterface(api, EngineApiBindings.CefWebview__CefPanelInterfaceId, "ICefPanel", true,
                    table => ICefPanelBindings.Bind(table), out void* panelInstance);
                if (panelInstance == null)
                {
                    s_error = "E_CEF_PANEL_INSTANCE：ICefPanel 编号 17 没有默认实例（CefWebView 模块没登记？）";
                    return;
                }
                s_panel = new ICefPanel(new ICefPanelLease { Self = panelInstance });
                s_panelInstance = panelInstance;
                BindInterface(api, EngineApiBindings.CefWebview__CefPanelCallbackInterfaceId, "ICefPanelCallback", false,
                    table => ICefPanelCallbackBindings.Bind(table), out _);
                s_callback = new CefPanelCallbackImpl();
                s_callbackHandle = ICefPanelCallbackBindings.Create(s_callback);
                s_panel.SetCallback(s_callbackHandle);
                Write("cef_callback_handle=" + s_callbackHandle.ToString(CultureInfo.InvariantCulture));

                s_url = ResolveUrl();
                // 首帧前的初始视图尺寸 = 主窗客户区尺寸（不是产品规格）：第一次 Draw 拿到面板内容区后
                // 立刻 Resize 收敛到内容区（视图尺寸跟随内容区，3.3）。
                (s_viewWidth, s_viewHeight) = InitialViewSize();
                if (!s_panel.Create(s_viewWidth, s_viewHeight, s_url))
                {
                    s_error = "E_CEF_PANEL_CREATE：" + s_panel.LastError();
                    Write("cef_error=" + Sanitize(s_error));
                    Host.LogFromEditor("[CEF 面板] " + s_error);
                    return;
                }
                InstallScrollCallback();
                s_started = true;
                s_shutdown = false;
                Write("cef_started=1");
                Write("cef_url=" + s_url);
                // dock-drop-retarget 1.3 / design D4：输入转发判定纯函数的三组字面期望自检
                //（不可见命中→不转 / 可见命中→转 / 未命中→不转）。用例断言 cef_input_gate_selftest=0,1,0；
                // 判定写错时这个键会变，判据当场红。
                bool gateHiddenHit = ShouldForwardPanelInput(false, true);
                bool gateVisibleHit = ShouldForwardPanelInput(true, true);
                bool gateVisibleMiss = ShouldForwardPanelInput(true, false);
                Write("cef_input_gate_selftest=" + (gateHiddenHit ? 1 : 0) + "," + (gateVisibleHit ? 1 : 0) + "," +
                      (gateVisibleMiss ? 1 : 0));
                Host.LogFromEditor("[CEF 面板] 已创建：url=" + s_url + "、初始视图 " + s_viewWidth + "x" +
                                   s_viewHeight + "（随后跟随面板内容区）、CDP 端口 " + CdpPort());
            }
            catch (Exception ex)
            {
                s_error = "E_CEF_PANEL_START：" + ex.GetType().Name + ":" + ex.Message;
                Host.LogFromEditor("[CEF 面板] " + s_error);
            }
        }

        /// <summary>每帧推进（壳的 Tick 调一次；在 Host.Tick 之前已调过 OnFrame？本方法自己泵 CEF）。</summary>
        internal static void Tick()
        {
            if (!s_started || s_shutdown)
            {
                return;
            }
            ++s_tick;
            try
            {
                string desired = ResolveUrl();
                if (!string.Equals(desired, s_url, StringComparison.Ordinal))
                {
                    s_url = desired;
                    s_panel.Navigate(s_url);
                    s_loadEndStatus = -1;
                    s_treeFiles = "-";
                    s_treeOpen = "-";
                    Write("cef_navigated=1");
                    Write("cef_url=" + s_url);
                    Host.LogFromEditor("[CEF 面板] 页面切换：" + s_url);
                }
                s_panel.Pump();
                PumpInput();
                PumpEvaluation();
                bool oracleDue = (s_tick % OraclePollInterval) == 0 || s_waitingForReflect;
                if (oracleDue)
                {
                    PollOracle();
                }
                if (s_waitingForReflect && s_tick - s_waitingSinceTick > InputReflectTimeoutFrames)
                {
                    s_waitingForReflect = false;
                    s_inputTimeout = 1;
                }
            }
            catch (Exception ex)
            {
                s_error = "E_CEF_PANEL_TICK：" + ex.GetType().Name + ":" + ex.Message;
            }
            try
            {
                WriteBlock();
            }
            catch (Exception ex)
            {
                s_error = "E_CEF_PANEL_READINGS：" + ex.GetType().Name + ":" + ex.Message;
            }
        }

        /// <summary>壳的 OnFrame 调：把 CEF 纹理画进 `SceneView("资产浏览器", 1, tex)`；错误态画显式文本。</summary>
        internal static bool Draw()
        {
            if (s_imgui == null || s_shutdown)
            {
                return false;
            }
            if (s_fallback)
            {
                return AssetBrowserProbe.DrawEmbedded();
            }
            s_display = 0;
            if (!s_started)
            {
                DrawErrorState("CEF 面板未启动：" + ErrorText());
                return false;
            }
            // 绑定层把"返回空 shared_ptr"当成错误（1002），所以**首帧之前不许调 LatestTexture**：
            // 先看帧计数，有帧才有纹理。
            if (s_panel.FrameCount() <= 0)
            {
                s_waitingFirstFrame = 1;
                DrawErrorState(s_error.Length != 0 ? s_error : "CEF 面板等待第一帧（浏览器已创建，帧回调未到）");
                return false;
            }
            s_waitingFirstFrame = 0;
            GPUTexture texture = null;
            try
            {
                texture = s_panel.LatestTexture();
            }
            catch (Exception ex)
            {
                // 有帧计数却取不到纹理 = 真错误（记命名错误码，不静默）。
                s_error = "E_CEF_PANEL_TEXTURE：" + ex.GetType().Name + ":" + ex.Message;
            }
            if (texture == null)
            {
                DrawErrorState(s_error.Length != 0 ? s_error : "CEF 面板纹理尚未就绪");
                return false;
            }
            SceneViewRect rect = s_imgui.SceneView(WindowTitle, SceneId, texture);
            s_lastRect = rect;
            s_hasLastRect = true;
            // 1.3 / D4：`visible` 来自 C++ 侧 `ImGui::Begin` 的返回值（页签是不是选中的那一个）。
            s_tabVisible = rect.visible ? 1 : 0;
            // 3.3：显示的是**上一帧**的纹理（尺寸可能还是旧内容区的）；本帧内容区矩形一拿到就驱动
            // 下一帧的 CEF 视图尺寸，纹理随之变成内容区宽高比 → ImGui::Image(avail) 在稳态是 1:1。
            ApplyViewSize(rect);
            s_display = 1;
            return true;
        }

        /// <summary>
        /// 视图尺寸跟随内容区：内容区（主视口相对、物理像素）变了就 `ICefPanel::Resize`，
        /// 由 C++ 侧 `CefBrowserHost::WasResized()` 让 CEF 按新尺寸重排/重绘，下一帧纹理即为新尺寸。
        /// 尺寸相同 = 零行为（每帧调用不产生抖动）。
        /// </summary>
        private static void ApplyViewSize(SceneViewRect rect)
        {
            if (!s_started || s_panel == null || s_viewFollowOff)
            {
                return;
            }
            if (rect.width < 1.0f || rect.height < 1.0f)
            {
                return;
            }
            int width = (int)Math.Round(rect.width);
            int height = (int)Math.Round(rect.height);
            if (width <= 0 || height <= 0 || (width == s_viewWidth && height == s_viewHeight))
            {
                return;
            }
            s_panel.Resize(width, height);
            s_viewWidth = width;
            s_viewHeight = height;
            ++s_viewResizes;
            s_viewResizeLast = width.ToString(CultureInfo.InvariantCulture) + "x" +
                               height.ToString(CultureInfo.InvariantCulture);
            Write("cef_view_resized=" + s_viewResizeLast);
        }

        private static void DrawErrorState(string text)
        {
            // 显式错误态（spec MUST：不黑图静默）：同名窗口 + 点名原因 + 留白让窗口可见。
            // 错误态也要记页签可见性：窗口在但页签没选中时同样不该把输入转发给 CEF。
            bool errorWindowVisible = s_imgui.Begin(WindowTitle, NoScrollbarFlags);
            s_tabVisible = errorWindowVisible ? 1 : 0;
            s_imgui.Text("CEF 实时面板不可用");
            s_imgui.Text(text);
            for (int blank = 0; blank < 4; ++blank)
            {
                s_imgui.Text(" ");
            }
            s_imgui.End();
        }

        internal static void Shutdown()
        {
            if (s_shutdown)
            {
                return;
            }
            s_shutdown = true;
            if (s_fallback)
            {
                AssetBrowserProbe.Shutdown();
                return;
            }
            UninstallScrollCallback();
            // 先判原生面板还在不在，**再**断 CDP：CefCdpClient.Dispose 会泵 CEF 直到请求收敛
            // （泵回调 = s_panel.Pump()），模块已先释放时那一下就是 AV（实测 2026-12-02：
            // Dispose → PumpUntil → ICefPanel.Pump）。置空 s_panel 后泵回调自然空转。
            bool panelAlive = s_panel != null && IsPanelInstanceAlive();
            if (!panelAlive && s_panel != null)
            {
                // CefWebView 模块已先于托管侧释放：原生面板对象不在了，MUST NOT 再调它（会 AV）。
                // 实测：只跳过 Destroy 不够 —— WriteBlock 读 CallbackCount、CDP Dispose 泵 Pump 都会 AV。
                // 置空引用让所有 s_panel == null 兜底生效。
                Write("cef_browser_closed=module-unloaded");
                s_panel = null;
            }
            try
            {
                s_cdp?.Dispose();
            }
            catch (Exception)
            {
                // 关停路径不覆盖既有错误。
            }
            s_cdp = null;
            if (panelAlive && s_panel != null)
            {
                try
                {
                    s_panel.Destroy();
                    Write("cef_browser_closed=" + (s_panel.BrowserClosed() ? "1" : "0"));
                }
                catch (Exception ex)
                {
                    s_error = "E_CEF_PANEL_DESTROY：" + ex.GetType().Name + ":" + ex.Message;
                }
            }
            Write("cef_closed=1");
            WriteBlock();
            Host.LogFromEditor("[CEF 面板] 已关闭（" + ErrorText() + "）");
        }

        // ------------------------------------------------------------------------------------
        // oracle（C# 迷你 CDP 客户端）
        // ------------------------------------------------------------------------------------

        private static bool EnsureCdp()
        {
            if (s_cdp != null && s_cdp.Connected)
            {
                return true;
            }
            // 连不上时不许每 6 帧重来一次 15 秒硬等（会把整帧循环拖成秒级；实测 2.6 s/帧）：
            // 失败后 1 秒内不再重试，面板照常出帧、oracle 只报错。
            if (s_cdpRetryBlockedUntilTicks > 0 && Environment.TickCount64 < s_cdpRetryBlockedUntilTicks)
            {
                return false;
            }
            s_cdp?.Dispose();
            // 泵回调：客户端同步等 CDP 响应期间必须继续泵 CEF，否则 CEF 的 UI 线程（本线程）无法
            // 服务 DevTools 请求，形成自重入死锁（design D4 的 oracle 实现细节）。
            s_cdp = new CefCdpClient(() => s_panel?.Pump());
            if (!s_cdp.Connect(CdpPort(), 15000))
            {
                s_cdpError = s_cdp.LastError;
                s_cdp.Dispose();
                s_cdp = null;
                s_cdpRetryBlockedUntilTicks = Environment.TickCount64 + 1000;
                return false;
            }
            s_cdpError = string.Empty;
            s_cdpRetryBlockedUntilTicks = 0;
            Write("cef_cdp_connected=1");
            Write("cef_cdp_port=" + CdpPort().ToString(CultureInfo.InvariantCulture));
            return true;
        }

        // ------------------------------------------------------------------------------------
        // agent 三命令的页面侧（editor-agent-control 1.1 / PROTOCOL.md 2.8）
        // ------------------------------------------------------------------------------------

        /// <summary>
        /// agent **page-eval**：在面板页面里求值（走既有 `CefCdpClient.Runtime.evaluate` 链，设计 D3）。
        /// 失败返回 false，原因点名写 `error`（不静默当空串）。
        /// </summary>
        internal static bool AgentEvaluate(string expression, int timeoutMs, out string result, out string error)
        {
            result = string.Empty;
            error = string.Empty;
            if (!EnsureCdp())
            {
                error = "CEF 面板页面未就绪（CDP 未连接）：" + s_cdpError;
                return false;
            }
            result = s_cdp.Evaluate(expression, timeoutMs);
            if (result.Length == 0 && s_cdp.LastError.Length != 0)
            {
                error = s_cdp.LastError;
                return false;
            }
            return true;
        }

        /// <summary>
        /// ui-query 的 `page` 组（PROTOCOL.md 2.8）：从页面 DOM 取资产面板摘要（选中条目 / 计数文本 /
        /// 树行数 / 过滤串）。字段名保留页面自己的命名（DOM 契约见 PROTOCOL.md §5），不与 cpp/shell 组同名。
        /// 页面不可用时返回 false，调用方把 `page` 组留成空对象（三组各自独立，缺一组不冒充有值）。
        /// </summary>
        internal static bool AgentPageSnapshot(out Dictionary<string, object> page)
        {
            page = new Dictionary<string, object>(StringComparer.Ordinal);
            if (!EnsureCdp())
            {
                return false;
            }
            string text = s_cdp.Evaluate(AgentPageScript, 3000);
            if (string.IsNullOrEmpty(text))
            {
                return false;
            }
            try
            {
                using (JsonDocument document = JsonDocument.Parse(text))
                {
                    if (document.RootElement.ValueKind != JsonValueKind.Object)
                    {
                        return false;
                    }
                    foreach (JsonProperty property in document.RootElement.EnumerateObject())
                    {
                        switch (property.Value.ValueKind)
                        {
                            case JsonValueKind.Number:
                                page[property.Name] = property.Value.GetDouble();
                                break;
                            case JsonValueKind.True:
                            case JsonValueKind.False:
                                page[property.Name] = property.Value.GetBoolean() ? 1 : 0;
                                break;
                            case JsonValueKind.Null:
                                page[property.Name] = string.Empty;
                                break;
                            default:
                                page[property.Name] = property.Value.ToString();
                                break;
                        }
                    }
                }
            }
            catch (JsonException)
            {
                return false;
            }
            return page.Count != 0;
        }

        /// <summary>
        /// ui-query 的 `shell` 组：壳（C# 侧）自己的状态，字段名沿用本文件写进读数文件的键名
        ///（`cef_*`），与 cpp 组的 `shell_*` 键**不强行同名**（设计 D4）。
        /// 快照在**受理命令的那个 tick**取一次，应答晚一个 tick 也不混入新状态；因此这里只放
        /// **tick 内稳定**的键 —— 单调递增的计数器（`cef_frame_count`）不进组，它按定义跨帧必变，
        /// 放进来会让「同 tick 同名键一致」这条判据永远不可能成立。
        /// </summary>
        internal static Dictionary<string, object> AgentShellSnapshot()
        {
            return new Dictionary<string, object>(StringComparer.Ordinal)
            {
                ["cef_started"] = s_started ? 1 : 0,
                ["cef_tab_visible"] = s_tabVisible,
                ["cef_tree_files"] = s_treeFiles,
                ["cef_tree_selected"] = s_treeSelected,
                ["cef_tree_filter"] = s_treeFilter,
                ["cef_connection"] = s_connectionStatus,
            };
        }

        /// <summary>agent 页面摘要脚本（page 组的唯一来源；只读 DOM，不改页面状态）。</summary>
        private const string AgentPageScript =
            "(function(){var c=document.getElementById('asset-count');" +
            "var rows=document.querySelectorAll('.tree-file');" +
            "var sel=document.querySelector('.tree-file[data-selected=\"1\"]');" +
            "var f=document.getElementById('asset-filter');" +
            "return JSON.stringify({asset_count:c?c.textContent.trim():'',tree_rows:rows.length," +
            "selected:sel?sel.getAttribute('data-path'):'',filter:f?f.value:''});})()";

        private static void PollOracle()
        {
            if (!EnsureCdp())
            {
                s_oracleError = "E_CEF_ORACLE_CDP：" + s_cdpError;
                return;
            }
            string text = s_cdp.Evaluate(AssetBrowserProbe.AssetTreeScript, 3000);
            ++s_oraclePolls;
            if (string.IsNullOrEmpty(text))
            {
                s_oracleError = "E_CEF_ORACLE_EVAL：" + s_cdp.LastError;
                return;
            }
            if (!ApplyOracle(text))
            {
                s_oracleError = "E_CEF_ORACLE_PARSE：读数段数不对（" + text.Length + " 字节）";
                return;
            }
            s_oracleError = string.Empty;
            // 输入帧号判据的"反映检测"：点击后第一次看到 details.open 串变化 ⇒ 记反映帧号。
            if (s_waitingForReflect && s_inputBaselineOpen.Length != 0 &&
                !string.Equals(s_treeOpen, s_inputBaselineOpen, StringComparison.Ordinal))
            {
                s_inputReflectFrame = s_panel.FrameCount();
                s_waitingForReflect = false;
            }
            // 视图跟随判据的 oracle（3.3）：window.innerWidth/innerHeight。与资产树分开求值，因为
            // AssetTreeScript 在没有 #asset-tree 的页（D1a）里直接返回 "none"、拿不到视口尺寸。
            string pageSize = s_cdp.Evaluate(PageSizeScript, 3000);
            if (!ApplyPageSize(pageSize))
            {
                s_pageSize = "-";
                s_pageWidth = 0;
                s_pageHeight = 0;
                s_oracleError = "E_CEF_ORACLE_SIZE：" + (string.IsNullOrEmpty(pageSize)
                    ? s_cdp.LastError
                    : "页面视口读数无法解析（" + pageSize + "）");
            }
        }

        /// <summary>解析 `window.innerWidth + 'x' + window.innerHeight`。</summary>
        private static bool ApplyPageSize(string text)
        {
            if (string.IsNullOrEmpty(text))
            {
                return false;
            }
            string[] parts = text.Trim().Split('x');
            if (parts.Length != 2 ||
                !int.TryParse(parts[0], NumberStyles.Integer, CultureInfo.InvariantCulture, out int width) ||
                !int.TryParse(parts[1], NumberStyles.Integer, CultureInfo.InvariantCulture, out int height) ||
                width <= 0 || height <= 0)
            {
                return false;
            }
            s_pageWidth = width;
            s_pageHeight = height;
            s_pageSize = width.ToString(CultureInfo.InvariantCulture) + "x" +
                         height.ToString(CultureInfo.InvariantCulture);
            return true;
        }

        /// <summary>视图跟随判据（读数值）：页面视口、当前视图、内容区矩形三者逐值相等（容差 ≤1 物理像素）。</summary>
        private static bool ViewMatchesContent()
        {
            if (!s_hasLastRect || s_pageWidth <= 0 || s_pageHeight <= 0)
            {
                return false;
            }
            int rectWidth = (int)Math.Round(s_lastRect.width);
            int rectHeight = (int)Math.Round(s_lastRect.height);
            return Math.Abs(s_pageWidth - rectWidth) <= 1 && Math.Abs(s_pageHeight - rectHeight) <= 1 &&
                   Math.Abs(s_viewWidth - rectWidth) <= 1 && Math.Abs(s_viewHeight - rectHeight) <= 1;
        }

        /// <summary>oracle 解析（与 AssetBrowserProbe.ApplyHandshake 同段义；10/11/17 段都收）。</summary>
        private static bool ApplyOracle(string text)
        {
            if (text == "none" || text == "null")
            {
                s_treeFiles = "0";
                s_treeVisible = "0";
                s_treeTop = "-";
                s_treeOpen = "-";
                s_treeSummary = "-";
                s_treePresent = "0";
                s_treeDirRects = "-";
                s_treeRefreshRect = "-";
                s_treeRect = "-";
                s_connectionStatus = "-";
                s_treeSelected = "-";
                s_treeDetailsPath = "-";
                s_treeDetailsText = "-";
                s_treeModuleCounts = "-";
                s_treeFilter = "-";
                s_treeFirstFile = "-";
                return true;
            }
            string[] parts = text.Split(';');
            if (parts.Length != 10 && parts.Length != 11 && parts.Length != 17)
            {
                return false;
            }
            s_treeFiles = parts[0];
            s_treeVisible = parts[1];
            s_treeTop = parts[2].Length == 0 ? "-" : parts[2];
            s_treeOpen = parts[3].Length == 0 ? "-" : parts[3];
            s_treeSummary = parts[4].Length == 0 ? "-" : parts[4];
            s_treePresent = parts[5];
            s_treeDirRects = parts[6].Length == 0 ? "-" : parts[6];
            s_treeRefreshRect = parts[7];
            s_connectionStatus = parts[8].Length == 0 ? "-" : parts[8];
            s_treeRect = parts.Length >= 11 && parts[10].Length != 0 ? parts[10] : "-";
            s_treeSelected = parts.Length >= 17 && parts[11].Length != 0 ? parts[11] : "-";
            s_treeDetailsPath = parts.Length >= 17 && parts[12].Length != 0 ? parts[12] : "-";
            s_treeDetailsText = parts.Length >= 17 && parts[13].Length != 0 ? parts[13] : "-";
            s_treeModuleCounts = parts.Length >= 17 && parts[14].Length != 0 ? parts[14] : "-";
            s_treeFilter = parts.Length >= 17 ? parts[15] : "-";
            s_treeFirstFile = parts.Length >= 17 && parts[16].Length != 0 ? parts[16] : "-";
            return true;
        }

        // ------------------------------------------------------------------------------------
        // 输入：ImGui 鼠标 → CEF 原生 SendMouse*（主视口相对坐标 → 视图坐标）
        // ------------------------------------------------------------------------------------

        /// <summary>
        /// 输入转发判定（纯函数，dock-drop-retarget 1.3 / design D4）：页签可见 **且** 鼠标命中面板矩形才转发。
        /// 只有这两个条件都成立才允许把 Move/Click/Wheel 交给 CEF；页签未选中时命中也不转发（防输入泄漏）。
        /// 三组字面期望在 `Start` 的自检里写进 `cef_input_gate_selftest`（0,1,0），由 shell 用例断言。
        /// </summary>
        internal static bool ShouldForwardPanelInput(bool tabVisible, bool hitsPanelRect)
        {
            return tabVisible && hitsPanelRect;
        }

        private static void PumpInput()
        {
            ++s_pumpTicks;
            if (!s_started || s_lastRect.width <= 0.0f || s_lastRect.height <= 0.0f)
            {
                s_pumpEarly = !s_started ? "not-started" : "no-rect";
                s_pendingWheel = 0.0f;
                return;
            }
            s_pumpEarly = "-";
            if (!TryReadMouse(out float mouseX, out float mouseY))
            {
                s_pumpEarly = "no-mouse";
                s_pendingWheel = 0.0f;
                return;
            }
            bool down = ReadMouseButtonDown();
            int wheel = ReadMouseWheel();
            bool wheelFromReal = false;
            if (wheel == 0 && s_pendingWheel != 0.0f)
            {
                int roundedPixels = (int)Math.Round(-s_pendingWheel * WheelPixelsPerNotch);
                if (roundedPixels != 0)
                {
                    wheel = roundedPixels;
                    s_pendingWheel = 0.0f;
                    wheelFromReal = true;
                }
            }
            SceneViewRect rect = s_lastRect;
            float hitX = wheelFromReal ? s_wheelMainX : mouseX;
            float hitY = wheelFromReal ? s_wheelMainY : mouseY;
            bool hovered = hitX >= rect.x && hitY >= rect.y &&
                           hitX < rect.x + rect.width && hitY < rect.y + rect.height;
            // 轮询诊断读数（4.2/3.2 交互验收用）：每次读到的位置、命中次数、按键跳变次数。
            ++s_cursorEvents;
            s_cursorLast = ((int)hitX).ToString(CultureInfo.InvariantCulture) + "," +
                ((int)hitY).ToString(CultureInfo.InvariantCulture);
            if (hovered)
            {
                ++s_cursorHits;
            }
            if (down != s_previousButtonDown)
            {
                ++s_buttonEvents;
            }
            // dock-drop-retarget 1.3 / design D4：转发判定提成一个纯函数（三组字面期望由启动自检
            // 写进 `cef_input_gate_selftest`，用例逐字断言）。页签未选中（已并入别的节点、不是选中的
            // 那一页）时 MUST NOT 转发 —— 否则点击会落到不可见的 CEF 页上（输入泄漏）。
            if (!ShouldForwardPanelInput(s_tabVisible != 0, hovered))
            {
                s_pumpEarly = s_tabVisible == 0 ? "tab-hidden" : "no-hit";
                s_pendingWheel = 0.0f;
                ++s_forwardSkip;
                s_previousButtonDown = down;
                return;
            }
            // 换算用**当前视图尺寸**（跟随内容区，3.3）：内容区与视图稳态等宽高 ⇒ 比例 ≈1；
            // 不写死 1280×720（那是把 spike 测试页的画布尺寸误当产品规格，见 tasks 修订记录 19）。
            float viewX = (hitX - rect.x) * s_viewWidth / rect.width;
            float viewY = (hitY - rect.y) * s_viewHeight / rect.height;
            ++s_forwardInject;
            s_panel.SendMouseMove(viewX, viewY);
            if (down && !s_previousButtonDown)
            {
                s_panel.SendMouseClick(viewX, viewY, 0, true);
            }
            if (!down && s_previousButtonDown)
            {
                s_panel.SendMouseClick(viewX, viewY, 0, false);
                // 注入打戳：记当前 CEF 回调节奏下的帧号；反映检测在 oracle 里做（design D6 的定义）。
                s_inputInjectFrame = s_panel.FrameCount();
                s_inputBaselineOpen = s_treeOpen;
                s_waitingForReflect = s_inputBaselineOpen.Length > 0 && s_inputBaselineOpen != "-";
                s_waitingSinceTick = s_tick;
                s_inputTimeout = 0;
            }
            if (wheel != 0)
            {
                s_panel.SendMouseWheel(viewX, viewY, wheel);
                ++s_forwardWheel;
            }
            s_previousButtonDown = down;
        }

        /// <summary>
        /// 测试用脚本求值通道（asset-browser-v2 3.1，仅测试）：环境变量 `CASCADED_CEF_PANEL_EVAL` 的取值
        /// 变化时，在当前页面执行一次 JS（经 CDP `Runtime.evaluate`），结果写 `cef_eval_result`、序号写
        /// `cef_eval_seq`（测试等待序号增长后读结果）。生产不设该变量时零行为；页面与引擎行为不变。
        /// 用途：过滤输入（设置 `#asset-filter` 并派发 input 事件）、过期丢弃构造（一次求值里同步点两条目
        /// + 安装 MutationObserver）。
        /// </summary>
        private static void PumpEvaluation()
        {
            string script = Environment.GetEnvironmentVariable(EvaluationVariable) ?? string.Empty;
            if (script.Length == 0)
            {
                // 清空 = 复位（下一次同样的脚本也要能再执行一次；测试的重复注入依赖这一点）。
                s_evalLastScript = string.Empty;
                return;
            }
            if (string.Equals(script, s_evalLastScript, StringComparison.Ordinal))
            {
                return;
            }
            if (!EnsureCdp())
            {
                s_evalResult = "E_CEF_EVAL_CDP：" + s_cdpError;
                s_evalLastScript = script;
                ++s_evalSeq;
                return;
            }
            string result = s_cdp.Evaluate(script, 5000);
            if (string.IsNullOrEmpty(result) && s_cdp.LastError.Length != 0)
            {
                s_evalResult = "E_CEF_EVAL：" + s_cdp.LastError;
            }
            else if (string.IsNullOrEmpty(result))
            {
                s_evalResult = "(空)";
            }
            else
            {
                // 读数行按行读：结果里的换行压成空格（保留 JSON 可解析性，不改其它字符）。
                s_evalResult = result.Replace('\r', ' ').Replace('\n', ' ');
            }
            s_evalLastScript = script;
            ++s_evalSeq;
        }

        private static bool TryReadMouse(out float x, out float y)        {
            x = 0.0f;
            y = 0.0f;
            string injected = Environment.GetEnvironmentVariable(MouseVariable);
            if (!string.IsNullOrEmpty(injected))
            {
                string[] parts = injected.Split(',');
                if (parts.Length == 2 &&
                    float.TryParse(parts[0], NumberStyles.Float, CultureInfo.InvariantCulture, out float parsedX) &&
                    float.TryParse(parts[1], NumberStyles.Float, CultureInfo.InvariantCulture, out float parsedY))
                {
                    x = parsedX;
                    y = parsedY;
                    s_mouseSource = "env";
                    return true;
                }
                s_mouseError = "env-parse";
                return false;
            }
            // 主视口相对坐标（物理像素）：屏幕光标 − 主窗**内容区原点**。停靠态与浮窗态同一原点，
            // 与 ImGui 全局坐标（io.DisplayFramebufferScale=1、DisplaySize=GetWindowSize）同口径。
            //
            // 内容区原点用 `IWindow::GetWindowPos()`（glfwGetWindowPos：内容区左上角，屏幕坐标，DPR 物理像素）
            // **每帧现算** —— 窗口被移动后立刻跟手。早先版本用 ClientToScreen(HWND) 取原点，实测窗口一移动
            // 原点就冻在启动位置（cef_mouse_origin 恒 265,294），不再可信；GetWindowPos 走的是同一个窗口对象，
            // 不依赖句柄解引用，窗口移动后读数立刻变化（诊断读数 cef_main_winpos / cef_main_hwnd 可对照）。
            s_mouseSource = "none";
            s_mouseError = "-";
            IWindow mainWindow = Host.ScriptMainWindow();
            if (mainWindow == null)
            {
                s_mouseError = "no-main-window";
                return false;
            }
            try
            {
                NativePoint screen;
                if (!GetCursorPos(out screen))
                {
                    s_mouseError = "GetCursorPos-false";
                    return TryFallbackMouse(mainWindow, out x, out y);
                }
                (int originX, int originY) = mainWindow.GetWindowPos();
                // 诊断：HWND（解引用后）与「ClientToScreen 口径的原点」，只记录不参与命中判定。
                try
                {
                    IntPtr storage = mainWindow.GetNativeWindowHandle();
                    if (storage != IntPtr.Zero)
                    {
                        IntPtr handle = Marshal.ReadIntPtr(storage);
                        s_mainHwnd = "0x" + handle.ToInt64().ToString("X", CultureInfo.InvariantCulture);
                        NativePoint hwndOrigin = default;
                        if (ClientToScreen(handle, ref hwndOrigin))
                        {
                            s_hwndOrigin = hwndOrigin.X.ToString(CultureInfo.InvariantCulture) + "," +
                                hwndOrigin.Y.ToString(CultureInfo.InvariantCulture);
                        }
                    }
                }
                catch (Exception)
                {
                    // 诊断失败不影响主路径。
                }
                s_mouseScreen = screen.X.ToString(CultureInfo.InvariantCulture) + "," +
                    screen.Y.ToString(CultureInfo.InvariantCulture);
                s_mouseOrigin = originX.ToString(CultureInfo.InvariantCulture) + "," +
                    originY.ToString(CultureInfo.InvariantCulture);
                s_mainWindowPos = originX.ToString(CultureInfo.InvariantCulture) + "," +
                    originY.ToString(CultureInfo.InvariantCulture);
                s_mouseSource = "win32";
                x = screen.X - originX;
                y = screen.Y - originY;
                return true;
            }
            catch (Exception ex)
            {
                s_mouseError = "exception:" + ex.GetType().Name + ":" + ex.Message;
                return TryFallbackMouse(mainWindow, out x, out y);
            }
        }

        /// <summary>
        /// Win32 轮询失败时的退路：主窗 GLFW 光标坐标（停靠态正确；浮窗态是主窗坐标、命中会偏）。
        /// 只用来保证「停靠态可点」不会因为 P/Invoke 某天真失效而全瘫，读数里用 `cef_mouse_source=glfw`
        /// 与 `cef_mouse_error` 明示走了退路，不静默降级。
        /// </summary>
        private static bool TryFallbackMouse(IWindow mainWindow, out float x, out float y)
        {
            x = 0.0f;
            y = 0.0f;
            try
            {
                x = mainWindow.GetMouseX();
                y = mainWindow.GetMouseY();
                s_mouseSource = "glfw";
                return true;
            }
            catch (Exception ex)
            {
                s_mouseError = (s_mouseError == "-" ? string.Empty : s_mouseError + "|") + "fallback:" +
                    ex.GetType().Name;
                return false;
            }
        }

        private static bool ReadMouseButtonDown()
        {
            string injected = Environment.GetEnvironmentVariable(MouseButtonVariable);
            if (!string.IsNullOrEmpty(injected))
            {
                return injected == "1";
            }
            // 物理左键态（全局；UIPI 同完整性级别可读）。比窗口回调更可靠：窗口回调槽位被
            // IMGUIContext 占用（见字段注释），而 IsMouseDown 只在主窗有焦点/悬停时才反映。
            try
            {
                return (GetAsyncKeyState(0x01) & 0x8000) != 0;
            }
            catch (Exception)
            {
                return false;
            }
        }

        private static int ReadMouseWheel()
        {
            string injected = Environment.GetEnvironmentVariable(MouseWheelVariable);
            if (string.IsNullOrEmpty(injected))
            {
                return 0;
            }
            return int.TryParse(injected, NumberStyles.Integer, CultureInfo.InvariantCulture, out int wheel) ? wheel : 0;
        }

        private static void InstallScrollCallback()
        {
            s_windowSystem = Host.ScriptMainWindowSystem();
            if (s_windowSystem == null)
            {
                s_error = "E_CEF_PANEL_SCROLL：窗口系统表面取不到，真实滚轮不可用";
                return;
            }
            try
            {
                s_windowSystem.SetScrollCallback(OnRealScroll);
                s_scrollInstalled = true;
            }
            catch (Exception ex)
            {
                s_error = "E_CEF_PANEL_SCROLL：注册滚轮回调失败：" + ex.GetType().Name + ":" + ex.Message;
            }
        }

        private static void OnRealScroll(IWindow window, float xoffset, float yoffset)
        {
            if (yoffset == 0.0f || window == null)
            {
                return;
            }
            try
            {
                // 事件窗口可能是主窗（停靠态）或拖出的平台视口窗（浮窗态）：把局部鼠标换算成
                // **主视口相对坐标**（与 SceneView 返回的内容区矩形同一坐标系）。
                var eventPos = window.GetWindowPos();
                int mainX = 0;
                int mainY = 0;
                IWindow mainWindow = Host.ScriptMainWindow();
                if (mainWindow != null)
                {
                    var mainPos = mainWindow.GetWindowPos();
                    mainX = mainPos.X;
                    mainY = mainPos.Y;
                }
                s_pendingWheel += yoffset;
                s_wheelMainX = window.GetMouseX() + (eventPos.X - mainX);
                s_wheelMainY = window.GetMouseY() + (eventPos.Y - mainY);
                ++s_wheelEvents;
                s_wheelLast = ((int)s_wheelMainX) + "," + ((int)s_wheelMainY);
            }
            catch (Exception)
            {
                // 回调里只允许丢弃，不允许抛。
            }
        }

        private static void UninstallScrollCallback()
        {
            if (!s_scrollInstalled || s_windowSystem == null)
            {
                s_pendingWheel = 0.0f;
                return;
            }
            try
            {
                s_windowSystem.SetScrollCallback(null);
            }
            catch (Exception)
            {
                // 关停路径的异常不覆盖已记录的失败原因。
            }
            s_scrollInstalled = false;
            s_pendingWheel = 0.0f;
        }

        // ------------------------------------------------------------------------------------
        // 读数
        // ------------------------------------------------------------------------------------

        private static void WriteBlock()
        {
            var block = new StringBuilder(1600);
            Append(block, "cef_mode", "cef");
            Append(block, "cef_fallback", s_fallback ? 1 : 0);
            Append(block, "cef_started", s_started ? 1 : 0);
            Append(block, "cef_frame_count", s_frameCount);
            Append(block, "cef_waiting_first_frame", s_waitingFirstFrame);
            Append(block, "cef_callback_count", s_panel == null ? 0 : s_panel.CallbackCount());
            // 3.1：反向回调（C# 实现）的到达计数 —— 与上面 C++ 侧计数是两条不同的链。
            Append(block, "cef_onframe_ready", s_onFrameReadyCalls);
            Append(block, "cef_onloadend", s_onLoadEndCalls);
            Append(block, "cef_cpu_paint_count", s_panel == null ? 0 : s_panel.CpuPaintCount());
            Append(block, "cef_p95_us", s_panel == null ? 0 : s_panel.CallbackP95Microseconds());
            Append(block, "cef_frame_rate", s_panel == null ? 0 : s_panel.WindowlessFrameRate());
            Append(block, "cef_texture",
                s_panel == null ? "0x0" : s_panel.TextureWidth().ToString(CultureInfo.InvariantCulture) + "x" +
                                            s_panel.TextureHeight().ToString(CultureInfo.InvariantCulture));
            Append(block, "cef_view_rect", s_hasLastRect ? RectText(s_lastRect) : "-");
            // 3.3 视图尺寸跟随：当前视图（Resize 目标）、内容区驱动的重建次数、oracle 读到的页面视口，
            // 以及「页面视口 == 内容区 == 视图」这一判据的逐帧诊断值（判据由 C++ 用例按读数复核）。
            Append(block, "cef_view_size", s_viewWidth.ToString(CultureInfo.InvariantCulture) + "x" +
                                           s_viewHeight.ToString(CultureInfo.InvariantCulture));
            Append(block, "cef_view_resizes", s_viewResizes);
            Append(block, "cef_view_resize_last", s_viewResizeLast);
            Append(block, "cef_view_follow_off", s_viewFollowOff ? 1 : 0);
            Append(block, "cef_page_size", s_pageSize);
            Append(block, "cef_view_match", ViewMatchesContent() ? 1 : 0);
            Append(block, "cef_window_asset", s_display);
            // dock-drop-retarget 1.3 / design D4：页签可见性（1 = 选中的页签在画；0 = 并入节点但未选中）。
            // 并入后点 Console 区域必须看到它变 0，且 cef_forward_inject 不增（输入隔离）。
            Append(block, "cef_tab_visible", s_tabVisible);
            Append(block, "cef_load_end", s_loadEndStatus);
            Append(block, "cef_console", s_consoleCount);
            Append(block, "cef_last_console", s_lastConsole);
            Append(block, "cef_adapter_vendor",
                s_panel == null ? 0u : s_panel.AdapterVendorId());
            Append(block, "cef_adapter_device",
                s_panel == null ? 0u : s_panel.AdapterDeviceId());
            Append(block, "cef_texture_adapter_vendor",
                s_panel == null ? 0u : s_panel.TextureAdapterVendorId());
            Append(block, "cef_texture_adapter_device",
                s_panel == null ? 0u : s_panel.TextureAdapterDeviceId());
            Append(block, "cef_external_memory", s_panel == null ? 0 : (s_panel.HasExternalMemorySupport() ? 1 : 0));
            Append(block, "cef_version", s_panel == null ? "-" : s_panel.CefVersion());
            Append(block, "cef_error", s_error.Length == 0 ? "-" : Sanitize(s_error));
            Append(block, "cef_oracle_error", s_oracleError.Length == 0 ? "-" : Sanitize(s_oracleError));
            Append(block, "cef_oracle_polls", s_oraclePolls);
            Append(block, "cef_tree_files", s_treeFiles);
            Append(block, "cef_tree_visible", s_treeVisible);
            Append(block, "cef_tree_top", s_treeTop);
            Append(block, "cef_tree_open", s_treeOpen);
            Append(block, "cef_tree_summary", s_treeSummary);
            Append(block, "cef_tree_present", s_treePresent);
            Append(block, "cef_tree_dir_rects", s_treeDirRects);
            Append(block, "cef_tree_refresh_rect", s_treeRefreshRect);
            Append(block, "cef_tree_rect", s_treeRect);
            // asset-browser-v2（1.1/2.1/2.2）：选中 / 详情 / 每库模块子行数 / 过滤串 / 首个可见文件行。
            Append(block, "cef_tree_selected", s_treeSelected);
            Append(block, "cef_tree_details_path", s_treeDetailsPath);
            Append(block, "cef_tree_details_text", s_treeDetailsText);
            Append(block, "cef_tree_module_counts", s_treeModuleCounts);
            Append(block, "cef_tree_filter", s_treeFilter);
            Append(block, "cef_tree_first_file", s_treeFirstFile);
            Append(block, "cef_eval_seq", s_evalSeq);
            Append(block, "cef_eval_result", s_evalResult.Length == 0 ? "-" : Sanitize(s_evalResult));
            Append(block, "cef_connection", s_connectionStatus);
            Append(block, "cef_forward_inject", s_forwardInject);
            Append(block, "cef_forward_skip", s_forwardSkip);
            Append(block, "cef_forward_wheel", s_forwardWheel);
            Append(block, "cef_input_inject_frame", s_inputInjectFrame);
            Append(block, "cef_input_reflect_frame", s_inputReflectFrame);
            Append(block, "cef_input_frame_delta",
                s_inputInjectFrame >= 0 && s_inputReflectFrame >= 0 ? s_inputReflectFrame - s_inputInjectFrame : -1);
            Append(block, "cef_input_timeout", s_inputTimeout);
            Append(block, "cef_wheel_events", s_wheelEvents);
            Append(block, "cef_wheel_last", s_wheelLast);
            // 真实鼠标诊断（3.2 交互验收）：每次轮询的位置、命中数、按键跳变数，以及
            // 「屏幕光标」与「主窗客户区原点」两个原始读数 —— 坐标偏差一眼可定位是屏幕侧还是窗口侧。
            Append(block, "cef_cursor_events", s_cursorEvents);
            Append(block, "cef_cursor_last", s_cursorLast);
            Append(block, "cef_cursor_hits", s_cursorHits);
            Append(block, "cef_mouse_screen", s_mouseScreen);
            Append(block, "cef_mouse_origin", s_mouseOrigin);
            Append(block, "cef_main_hwnd", s_mainHwnd);
            Append(block, "cef_main_winpos", s_mainWindowPos);
            Append(block, "cef_hwnd_origin", s_hwndOrigin);
            Append(block, "cef_mouse_source", s_mouseSource);
            Append(block, "cef_mouse_error", s_mouseError);
            Append(block, "cef_pump_ticks", s_pumpTicks);
            Append(block, "cef_pump_early", s_pumpEarly);
            Append(block, "cef_button_events", s_buttonEvents);
            Append(block, "cef_button_last", s_previousButtonDown ? 1 : 0);
            string path = s_readingsPath;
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

        private static void Append(StringBuilder block, string key, object value)
        {
            block.Append(key).Append('=')
                .Append(Convert.ToString(value, CultureInfo.InvariantCulture))
                .Append('\n');
        }

        private static void Write(string line)
        {
            string path = s_readingsPath;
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

        private static string RectText(SceneViewRect rect)
        {
            return rect.x.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.y.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.width.ToString("F2", CultureInfo.InvariantCulture) + "," +
                   rect.height.ToString("F2", CultureInfo.InvariantCulture);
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

        private static string ErrorText()
        {
            if (s_error.Length != 0)
            {
                return s_error;
            }
            if (s_oracleError.Length != 0)
            {
                return s_oracleError;
            }
            return "-";
        }

        /// <summary>
        /// 首帧前的初始视图尺寸：主窗客户区尺寸（真实测量值，不是分辨率规格）；主窗表面还没绑好时
        /// 退回 1×1 —— 第一次 Draw 会立刻按内容区 Resize，不影响稳态。
        /// </summary>
        private static (int Width, int Height) InitialViewSize()
        {
            try
            {
                IWindow mainWindow = Host.ScriptMainWindow();
                if (mainWindow != null)
                {
                    (int width, int height) = mainWindow.GetWindowSize();
                    if (width > 0 && height > 0)
                    {
                        return (width, height);
                    }
                }
            }
            catch (Exception)
            {
                // 取不到主窗尺寸不阻塞启动（面板仍会在第一次 Draw 后跟随内容区）。
            }
            return (1, 1);
        }

        private static string ResolveUrl()
        {
            string explicitUrl = Environment.GetEnvironmentVariable(UrlVariable);
            if (!string.IsNullOrEmpty(explicitUrl))
            {
                return explicitUrl;
            }
            return "http://localhost:" + EditorPort().ToString(CultureInfo.InvariantCulture) + "/assets.html";
        }

        private static int EditorPort()
        {
            string text = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PORT");
            return int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out int port) &&
                   port >= 1 && port <= 65535
                ? port
                : 18390;
        }

        private static int CdpPort()
        {
            string text = Environment.GetEnvironmentVariable(CdpPortVariable);
            return int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out int port) &&
                   port >= 1 && port <= 65535
                ? port
                : DefaultCdpPort;
        }

        // ---- 跨模块绑定（与 ImGuiEditorShell 同一口径：跨模块只走函数表）----

        /// <summary>
        /// ICefPanel 的默认实例是否还是启动时那一个。模块先于托管侧释放（引擎拆模块时）会让
        /// 原生面板对象消失；此后 MUST NOT 再调它的方法（会 AV）。
        /// </summary>
        private static bool IsPanelInstanceAlive()
        {
            EngineApiMirror* api = Host.EngineApi();
            if (api == null)
            {
                return false;
            }
            uint size = api->GetInterfaceApi(EngineApiBindings.CefWebview__CefPanelInterfaceId, null,
                EngineApiBindings.TableVersion, 0, null, null);
            if (size == 0)
            {
                return false;
            }
            byte* table = stackalloc byte[(int)size];
            void* instance = null;
            uint written = api->GetInterfaceApi(EngineApiBindings.CefWebview__CefPanelInterfaceId, null,
                EngineApiBindings.TableVersion, size, table, &instance);
            return written == size && instance == s_panelInstance;
        }

        private delegate void BindTableDelegate(byte* table);

        private static void BindInterface(EngineApiMirror* api, uint interfaceId, string name, bool requiresInstance,
            BindTableDelegate bind, out void* instance)
        {
            instance = null;
            uint size = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, 0, null, null);
            if (size == 0)
            {
                throw new InvalidOperationException("取 " + name + " 函数表失败：编号 " + interfaceId + " 没有登记");
            }
            byte* table = stackalloc byte[(int)size];
            void* instanceLocal = null;
            uint written = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, size, table,
                &instanceLocal);
            instance = instanceLocal;
            if (written != size || (requiresInstance && instance == null))
            {
                throw new InvalidOperationException("取 " + name + " 函数表失败：写入 " + written + " / " + size +
                                                    " 字节，实例 " + ((long)instance));
            }
            bind(table);
        }
    }
}
