// imgui-webview-spike 1.1 / 2.1 / 3.1：ImGui 窗内嵌 WebView2 网页的 C# 探针（像素桥 + 输入注入 + 页面握手）。
//
// 门控：`CASCADED_IMGUI_WEBVIEW_PROBE` = 读数文件路径（不设 = Tick/OnFrame 零行为，生产不受影响）。
// 行为由 `CASCADED_IMGUI_WEBVIEW_PROBE_MODE` 选（每帧重读，所以同一个进程里可以切模式构造红态）：
//   * `green`      —— 绿态：加载 data: URL 测试页，悬停时经 CDP `Input.dispatchMouseEvent` 注入鼠标；
//   * `other-window` —— 绿态的对照版：行为与 green 相同（不重载页面），额外画一个 `Inspector` 窗，
//                    供用例构造「鼠标在其它 ImGui 窗上点击 → 页面计数不变」；
//   * `no-forward` —— 红态②：同一测试页，**不注入**任何鼠标事件（切到这个模式时重新导航，把页面重置成
//                     「按钮红、点击计数 0」）；
//   * `blank`      —— 红态③：显式白底负控页（data: URL，`#FFFFFF`；**不用 about:blank**，它跟随浏览器
//                     深色模式渲成 #121212）。区域像素应是空白白，证明像素来自网页而非宿主自绘；
//   * `no-host`    —— 红态①：根本不建 WebView2（ImGui 窗区域 = 窗背景，实测 (17,17,17,240)）；
//   * `no-runtime` —— 运行时缺失自检：不建 WebView2，写明确错误（错误码 + 门控名 + 模式名）。
//
// 线程：WebView2 环境/控制器在引擎主线程创建（`Host.Tick`），每帧 `Tick` 轮询推进异步任务；`OnFrame`
// 只在 C++ 驱动门控帧路径时被调（`IMGUIContext` 的 `SetFrameCallback`），里面只调 `IImGui.SceneView`
// 把宿主解出来的纹理画进 `WebView` 窗（design D2：外部 GPUTexture → `m_ExternalTexture` 采样路径）。
//
// 输入通道（测试驱动，不是产品绑定）：ImGui 的鼠标状态没有进 `IImGui` 绑定面（只有 Begin/End/Button/
// Text/Checkbox/SceneView），所以鼠标位置/左键/滚轮由 C++ 用例经环境变量给出：
//   `CASCADED_IMGUI_WEBVIEW_MOUSE` = "x,y"（ImGui 主视口本地坐标）、`..._MOUSE_BUTTON` = "1"/"0"、
//   `..._MOUSE_WHEEL` = 整数增量。未设 MOUSE 时退到真实窗口鼠标（`IWindow.GetMouseX/GetMouseY/IsMouseDown`），
//   供交互模式（截图验收）用真实鼠标驱动。
//
// 坐标换算：内容区把整张 480x320 的网页纹理拉伸显示，所以 ImGui 点 → 网页 CSS 点按
// `(mouse − 内容区原点) × 页面尺寸 / 内容区尺寸` 换算；DPI 钉成 1 后页面尺寸 = 480x320，与 design D3 的
// 「io.MousePos − 内容区原点」完全一致，只有内容区被拉伸时才是上面那条归一化式子。
// 坐标注入用的是 CDP 的 CSS px（页面里 `getBoundingClientRect` 量到的值直接可用）。
using System;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Editor;

namespace Scripting.Managed
{
    internal static unsafe class WebViewPanelProbe
    {
        internal const string ReadingsVariable = "CASCADED_IMGUI_WEBVIEW_PROBE";
        internal const string ModeVariable = "CASCADED_IMGUI_WEBVIEW_PROBE_MODE";
        internal const string MouseVariable = "CASCADED_IMGUI_WEBVIEW_MOUSE";
        internal const string MouseButtonVariable = "CASCADED_IMGUI_WEBVIEW_MOUSE_BUTTON";
        internal const string MouseWheelVariable = "CASCADED_IMGUI_WEBVIEW_MOUSE_WHEEL";
        internal const string ShutdownVariable = "CASCADED_IMGUI_WEBVIEW_PROBE_SHUTDOWN";

        /// <summary>显示窗口名（C++ 用例按名读窗矩形；独立于 DockBuilder 的分配名单，所以是浮动窗）。</summary>
        internal const string WindowTitle = "WebView";

        /// <summary>非 WebView 的对照窗（spec R3「其它窗点击计数不变」的落点，C++ 侧按名取矩形）。</summary>
        internal const string InspectorTitle = "Inspector";

        /// <summary>WebView2 用户数据目录：spike 专用，与编辑器默认目录隔离（spec R1 写死）。</summary>
        internal const string DataFolderName = "cascaded-imgui-webview-spike";

        /// <summary>
        /// 测试页（spec D4 写死）：底 #0000FF、按钮 #FF0000 固定在 left:20px;top:20px;width:120px;height:60px、
        /// 点击 → #00FF00 + 计数 ++、hover 无样式（只转发 move 不得变色）、按钮无文字（中心像素不被字压住）。
        /// 用 data: URL 内嵌，不落临时文件。
        /// </summary>
        private const string TestPageHtml =
            "<!doctype html><html><head><meta charset=\"utf-8\"><style>" +
            "html,body{margin:0;padding:0;width:100%;height:100%;background:#0000FF;overflow:hidden}" +
            "#btn{position:fixed;left:20px;top:20px;width:120px;height:60px;background:#FF0000;border:0;" +
            "padding:0;margin:0;outline:0;appearance:none;-webkit-appearance:none}" +
            "</style></head><body><button id=\"btn\" type=\"button\"></button><script>" +
            "window.__clicks=0;var b=document.getElementById('btn');" +
            "b.addEventListener('click',function(){window.__clicks+=1;b.style.background='#00FF00';});" +
            "</script></body></html>";

        /// <summary>
        /// 红态③ 的负控页（spec D5）：**显式白底**、无任何控件、无脚本。
        /// 不用 about:blank —— 它跟随浏览器色彩方案（实测深色模式下渲成 #121212 = (18,18,18)），
        /// 写死期望值就会随浏览器设置漂移；显式 `#FFFFFF` 与色彩方案无关。
        /// </summary>
        private const string BlankPageHtml =
            "<!doctype html><html style=\"margin:0;padding:0;width:100%;height:100%;background:#FFFFFF\">" +
            "<body style=\"margin:0;padding:0;width:100%;height:100%;background:#FFFFFF\"></body></html>";

        private static IImGui s_imgui;
        private static WebViewUI s_uiImplementation;
        private static ulong s_uiHandle;
        private static WebViewSpikeHost s_host;
        private static string s_dataFolder = string.Empty;
        private static string s_error = string.Empty;
        private static string s_probeError = string.Empty;
        private static string s_mode = "green";
        private static string s_lastMode = string.Empty;
        private static bool s_initialized;
        private static bool s_shutdown;
        private static string s_shutdownCleanup = "-";
        private static int s_tick;
        private static int s_frame;
        private static int s_display;
        private static SceneViewRect s_lastRect;
        private static bool s_hasLastRect;
        private static bool s_hovered;
        private static bool s_previousButtonDown;
        private static int s_forwardMove;
        private static int s_forwardDown;
        private static int s_forwardUp;
        private static int s_forwardWheel;
        private static int s_forwardSkip;
        private static int s_injectFrame;
        private static IntPtr s_parentHwnd;

        /// <summary>实现类：C# 侧唯一被 C++ 每帧调用的反向回调（门控帧路径）。</summary>
        private sealed class WebViewUI : ImGuiUIBase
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
                    s_probeError = "OnFrame 异常：" + ex.GetType().Name + ":" + ex.Message;
                }
                WriteBlock();
            }
        }

        /// <summary>宿主每帧调用一次；读数文件没设时立即返回（生产零行为）。</summary>
        internal static void Tick(EngineApiMirror* api)
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
            if (string.IsNullOrEmpty(path) || api == null)
            {
                return;
            }
            ++s_tick;
            if (!s_initialized)
            {
                try
                {
                    Initialize(api);
                }
                catch (Exception ex)
                {
                    s_error = "E_WEBVIEW_INIT_FAILED：探针初始化异常：" + ex.GetType().Name + ":" + ex.Message;
                    s_initialized = true;
                }
            }
            if (s_imgui == null)
            {
                return;
            }
            if (!s_shutdown && Environment.GetEnvironmentVariable(ShutdownVariable) == "1")
            {
                ShutdownHost();
                return;
            }
            if (s_shutdown)
            {
                return;
            }
            if (s_error.Length == 0 && s_host == null)
            {
                return; // no-host / no-runtime：明确的不建宿主路径，OnFrame 只画空窗
            }
            s_mode = ReadMode();
            try
            {
                ApplyModeChange();
                if (s_host != null)
                {
                    s_host.Pump(s_tick);
                    PumpInput();
                }
            }
            catch (Exception ex)
            {
                s_error = "E_WEBVIEW_TICK_FAILED：探针每帧推进异常：" + ex.GetType().Name + ":" + ex.Message;
            }
        }

        private static void Initialize(EngineApiMirror* api)
        {
            BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiInterfaceId, "IImGui",
                table => IImGuiBindings.Bind(table), out void* imguiInstance);
            s_imgui = new IImGui(new IImGuiLease { Self = imguiInstance });
            BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiUIInterfaceId, "IImGuiUI",
                table => IImGuiUIBindings.Bind(table), out _);
            s_uiImplementation = new WebViewUI();
            s_uiHandle = IImGuiUIBindings.Create(s_uiImplementation);
            Write("ui_handle=" + s_uiHandle.ToString(CultureInfo.InvariantCulture));
            Write("ui_created=1");
            s_mode = ReadMode();
            s_lastMode = s_mode;
            if (s_mode == "no-runtime")
            {
                // 运行时缺失自检（spec R1 场景三）：显式报错，点名错误码 + 门控名 + 模式名，不许静默黑屏。
                s_error = "E_WEBVIEW_RUNTIME_MISSING：WebView2 运行时缺失（自检门控 " + ModeVariable + "=" +
                          s_mode + " 模拟；不建环境/控制器）";
                Host.LogFromEditor("[webview 探针] " + s_error);
                s_initialized = true;
                return;
            }
            if (s_mode == "no-host")
            {
                // 红态①：门控不建 WebView2 —— 只画空 ImGui 窗（区域 = 窗背景 14,14,14）。
                Host.LogFromEditor("[webview 探针] 红态门控 " + ModeVariable + "=no-host：不建 WebView2 宿主");
                s_initialized = true;
                return;
            }
            s_dataFolder = Path.Combine(Path.GetTempPath(), DataFolderName);
            try
            {
                Directory.CreateDirectory(s_dataFolder);
            }
            catch (Exception ex)
            {
                s_error = "E_WEBVIEW_UDF_FAILED：WebView2 用户数据目录创建失败：" + ex.GetType().Name + ":" +
                          ex.Message;
                Host.LogFromEditor("[webview 探针] " + s_error);
                s_initialized = true;
                return;
            }
            Write("webview_udf_path=" + s_dataFolder);
            IWindow mainWindow = Host.ScriptMainWindow();
            if (mainWindow == null)
            {
                s_error = "E_WEBVIEW_PARENT_HWND：主窗表面对象取不到（" + ReadingsVariable + " 门控下要挂主窗 HWND）";
                Host.LogFromEditor("[webview 探针] " + s_error);
                s_initialized = true;
                return;
            }
            try
            {
                IntPtr handlePointer = mainWindow.GetNativeWindowHandle();
                s_parentHwnd = handlePointer == IntPtr.Zero ? IntPtr.Zero : Marshal.ReadIntPtr(handlePointer);
            }
            catch (Exception ex)
            {
                s_error = "E_WEBVIEW_PARENT_HWND：取主窗 HWND 失败：" + ex.GetType().Name + ":" + ex.Message;
                s_parentHwnd = IntPtr.Zero;
            }
            if (s_parentHwnd == IntPtr.Zero)
            {
                if (s_error.Length == 0)
                {
                    s_error = "E_WEBVIEW_PARENT_HWND：主窗 HWND 为空";
                }
                Host.LogFromEditor("[webview 探针] " + s_error);
                s_initialized = true;
                return;
            }
            s_host = new WebViewSpikeHost();
            if (!s_host.Start(s_parentHwnd, s_dataFolder, out string startError))
            {
                s_error = startError;
                s_host = null;
                Host.LogFromEditor("[webview 探针] " + s_error);
            }
            else
            {
                s_host.Navigate(UrlForMode(s_mode));
                Host.LogFromEditor("[webview 探针] 宿主已启动：主窗 HWND " + (long)s_parentHwnd + "、UDF " +
                                   s_dataFolder + "、模式 " + s_mode);
            }
            s_initialized = true;
        }

        /// <summary>模式切换：URL 变了要重导航；回到测试页时也强制重载（把点击计数/按钮色重置成初值）。
        /// 例外：`green` ↔ `other-window` 是同一测试页的两种画法（只差一个对照窗），**不重载**——
        /// 用例要靠不中断的点击计数证明「其它窗点击不变」。</summary>
        private static void ApplyModeChange()
        {
            if (s_host == null)
            {
                return;
            }
            bool changed = s_mode != s_lastMode;
            string desired = UrlForMode(s_mode);
            if (!changed && s_host.Target == desired)
            {
                return;
            }
            if (changed && IsFlashbackPair(s_mode, s_lastMode) && s_host.Target == desired)
            {
                s_lastMode = s_mode;
                return;
            }
            s_lastMode = s_mode;
            s_previousButtonDown = false;
            s_host.Navigate(desired);
            Host.LogFromEditor("[webview 探针] 导航目标切换：" + desired + "（模式 " + s_mode + "）");
        }

        /// <summary>`green` / `other-window` 是同一测试页的两种画法：互相切换不重载。</summary>
        private static bool IsFlashbackPair(string mode, string previous)
        {
            return (mode == "green" || mode == "other-window") &&
                   (previous == "green" || previous == "other-window");
        }

        private static string ReadMode()
        {
            string value = Environment.GetEnvironmentVariable(ModeVariable);
            return string.IsNullOrEmpty(value) ? "green" : value;
        }

        private static string UrlForMode(string mode)
        {
            if (mode == "blank")
            {
                // 红态③ 的负控页：**显式白底**的 data: URL，而不是 about:blank。
                // about:blank 会跟随浏览器的色彩方案（实测本机深色模式渲成 #121212 = 18,18,18），
                // 写死期望 (255,255,255) 就与浏览器设置有关了；显式 #FFFFFF 与色彩方案无关。
                return "data:text/html;base64," +
                       Convert.ToBase64String(Encoding.UTF8.GetBytes(BlankPageHtml));
            }
            // data: URL 内嵌测试页（base64：只含 ASCII，UTF-8 编码后与 UTF-16 无关）。
            return "data:text/html;base64," +
                   Convert.ToBase64String(Encoding.UTF8.GetBytes(TestPageHtml));
        }

        /// <summary>
        /// 输入注入（spec R3）：内容区悬停时经 CDP `Input.dispatchMouseEvent` 把移动/按下/释放/滚轮
        /// 注入网页；非悬停不注入（记一次 skip，别让"没转发"看起来像"没发生"）。
        /// 只在 green / other-window 下注入（no-forward 是红态②的构造，不注入不是"非悬停"）。
        /// </summary>
        private static void PumpInput()
        {
            if (s_host == null || !s_host.ControllerReady || !s_host.NavigationDone)
            {
                return;
            }
            if (s_mode != "green" && s_mode != "other-window")
            {
                s_hovered = false;
                return;
            }
            if (!TryReadMouse(out float mouseX, out float mouseY))
            {
                s_hovered = false;
                return;
            }
            bool down = ReadMouseButtonDown();
            int wheel = ReadMouseWheel();
            SceneViewRect rect = s_lastRect;
            bool hovered = s_hasLastRect && rect.width > 0.0f && rect.height > 0.0f &&
                           mouseX >= rect.x && mouseY >= rect.y &&
                           mouseX < rect.x + rect.width && mouseY < rect.y + rect.height;
            s_hovered = hovered;
            if (!hovered)
            {
                // spec R3：非悬停 MUST NOT 注入 —— 记一次 skip，别让"没转发"看起来像"没发生"。
                ++s_forwardSkip;
                return;
            }
            int pageWidth = s_host.PageWidth() > 0 ? s_host.PageWidth() : WebViewSpikeHost.WebViewWidth;
            int pageHeight = s_host.PageHeight() > 0 ? s_host.PageHeight() : WebViewSpikeHost.WebViewHeight;
            int pageX = ToPage(mouseX - rect.x, rect.width, pageWidth);
            int pageY = ToPage(mouseY - rect.y, rect.height, pageHeight);
            ++s_injectFrame;
            // 输入走 CDP（`Input.dispatchMouseEvent`）：PostMessage 合成鼠标消息实测对 WebView2 无效
            //（坐标已命中按钮、消息也发出去了，页面点击计数仍是 0）—— 见 evidence/3.1-U1-*.txt。
            if (s_host.DispatchMouseMove(pageX, pageY, down))
            {
                ++s_forwardMove;
            }
            if (down && !s_previousButtonDown)
            {
                if (s_host.DispatchMousePressed(pageX, pageY))
                {
                    ++s_forwardDown;
                }
                s_host.RequestScript();
            }
            if (!down && s_previousButtonDown)
            {
                if (s_host.DispatchMouseReleased(pageX, pageY))
                {
                    ++s_forwardUp;
                }
                // 捕获时机 ②：注入（点击释放）后立刻排一次抓窗，让"点击后变绿"这帧像素尽快到达。
                s_host.RequestCapture();
                s_host.RequestScript();
            }
            if (wheel != 0)
            {
                if (s_host.DispatchMouseWheel(pageX, pageY, wheel))
                {
                    ++s_forwardWheel;
                }
            }
            s_previousButtonDown = down;
        }

        private static int ToPage(float offset, float contentLength, int pageLength)
        {
            if (contentLength <= 0.0f)
            {
                return 0;
            }
            int value = (int)Math.Round(offset * pageLength / contentLength);
            if (value < 0)
            {
                return 0;
            }
            return value >= pageLength ? pageLength - 1 : value;
        }

        /// <summary>
        /// 鼠标位置：优先环境变量（测试确定性注入），未设时读真实窗口鼠标（交互模式 / 截图验收）。
        /// </summary>
        private static bool TryReadMouse(out float x, out float y)
        {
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
                    return true;
                }
                return false;
            }
            IWindow mainWindow = Host.ScriptMainWindow();
            if (mainWindow == null)
            {
                return false;
            }
            try
            {
                x = mainWindow.GetMouseX();
                y = mainWindow.GetMouseY();
                return true;
            }
            catch (Exception)
            {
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
            IWindow mainWindow = Host.ScriptMainWindow();
            if (mainWindow == null)
            {
                return false;
            }
            try
            {
                return mainWindow.IsMouseDown(0);
            }
            catch (Exception)
            {
                return false;
            }
        }

        private static int ReadMouseWheel()
        {
            // 滚轮没有 IWindow 查询面（只有环境变量注入）—— spike 的滚轮转发只验证"能发出去"。
            string injected = Environment.GetEnvironmentVariable(MouseWheelVariable);
            return int.TryParse(injected, NumberStyles.Integer, CultureInfo.InvariantCulture, out int delta) ? delta : 0;
        }

        /// <summary>画本帧内容：有纹理走 `SceneView`（外部纹理采样路径），没有就画一个空窗。</summary>
        private static void Draw()
        {
            GPUTexture texture = s_host != null ? s_host.Texture : null;
            if (texture != null)
            {
                SceneViewRect rect = s_imgui.SceneView(WindowTitle, 0, texture);
                s_lastRect = rect;
                s_hasLastRect = true;
                s_display = 1;
            }
            else
            {
                bool open = s_imgui.Begin(WindowTitle, 0);
                if (open)
                {
                    // **固定的短文本**：窗口宽度由最长文本行决定，红态①/运行时缺失自检都在窗中心取样 ——
                    // 把完整错误塞进窗口会把它撑到 800+ 宽（实测 no-runtime 801x184），取样点落到窗外。
                    // 完整错误在读数 `webview_error` / `webview_host_error` 里，窗口里只留一句短的。
                    s_imgui.Text("WebView2：没有可显示的纹理");
                    // 撑高窗口：取样点在窗中心偏下（标题栏之下、文字行留白处），远离边框与缩放手柄。
                    for (int blank = 0; blank < 8; ++blank)
                    {
                        s_imgui.Text(" ");
                    }
                }
                s_imgui.End();
                s_hasLastRect = false;
                s_lastRect = default;
                s_display = 0;
            }
            // 对照窗：**只在 other-window 模式**画（spec R3「其它窗点击计数不变」的落点）。平时不画，
            // 免得它的面板遮住 WebView 浮窗的采样点（像素判据要的是网页像素，不是别的窗的背景）。
            if (s_mode == "other-window")
            {
                bool inspectorOpen = s_imgui.Begin(InspectorTitle, 0);
                if (inspectorOpen)
                {
                    s_imgui.Text("webview spike：非 WebView 窗（点击不应转发）");
                }
                s_imgui.End();
            }
        }

        private static void WriteBlock()
        {
            var block = new StringBuilder(1024);
            Append(block, "webview_mode", s_mode);
            Append(block, "webview_tick", s_tick);
            Append(block, "webview_frame", s_frame);
            Append(block, "webview_error", s_error.Length == 0 ? "-" : s_error);
            Append(block, "webview_probe_error", s_probeError.Length == 0 ? "-" : s_probeError);
            Append(block, "webview_controller", s_host != null && s_host.ControllerReady ? 1 : 0);
            Append(block, "webview_nav", s_host != null && s_host.NavigationDone ? 1 : 0);
            Append(block, "webview_url", s_host != null && s_host.Target.Length != 0 ? s_host.Target : "-");
            Append(block, "webview_host_hwnd", (long)s_parentHwnd);
            Append(block, "webview_child_hwnd", s_host == null ? 0L : (long)s_host.ChildHwnd);
            Append(block, "webview_child_class",
                s_host == null || s_host.ChildClass.Length == 0 ? "-" : s_host.ChildClass);
            Append(block, "webview_child_candidates",
                s_host == null || s_host.ChildCandidates.Length == 0 ? "-" : s_host.ChildCandidates);
            Append(block, "webview_child_rect",
                s_host == null || s_host.ChildRect.Length == 0 ? "-" : s_host.ChildRect);
            Append(block, "webview_host_error",
                s_host == null || s_host.Error.Length == 0 ? "-" : s_host.Error);
            Append(block, "webview_display", s_display);
            Append(block, "webview_rect", s_hasLastRect
                ? Text(s_lastRect.x) + "," + Text(s_lastRect.y) + "," + Text(s_lastRect.width) + "," +
                  Text(s_lastRect.height)
                : "-");
            Append(block, "webview_png_size", s_host == null ? "-" : s_host.PngSize);
            Append(block, "webview_page_size", s_host == null ? "-" : s_host.PageSize);
            Append(block, "webview_png_center", s_host == null ? "-" : s_host.PngCenter);
            Append(block, "webview_png_button", s_host == null ? "-" : s_host.PngButton);
            Append(block, "webview_capture_ok", s_host == null ? 0 : s_host.CaptureOk);
            Append(block, "webview_capture_fail", s_host == null ? 0 : s_host.CaptureFail);
            Append(block, "webview_capture_skip", s_host == null ? 0 : s_host.CaptureSkip);
            Append(block, "webview_capture_frame", s_host == null ? 0 : s_host.LastCaptureFrame);
            Append(block, "webview_capture_error",
                s_host == null || s_host.CaptureError.Length == 0 ? "-" : s_host.CaptureError);
            Append(block, "webview_button_rect", s_host == null ? "-" : s_host.ButtonRect);
            Append(block, "webview_click_count", s_host == null ? "-" : s_host.ClickCount);
            Append(block, "webview_script_frame", s_host == null ? 0 : s_host.ScriptFrame);
            Append(block, "webview_script_error",
                s_host == null || s_host.ScriptError.Length == 0 ? "-" : s_host.ScriptError);
            Append(block, "webview_hovered", s_hovered ? 1 : 0);
            Append(block, "webview_forward_move", s_forwardMove);
            Append(block, "webview_forward_down", s_forwardDown);
            Append(block, "webview_forward_up", s_forwardUp);
            Append(block, "webview_forward_wheel", s_forwardWheel);
            Append(block, "webview_forward_skip", s_forwardSkip);
            Append(block, "webview_inject_frame", s_injectFrame);
            Append(block, "webview_input_error",
                s_host == null || s_host.InputError.Length == 0 ? "-" : s_host.InputError);
            Append(block, "webview_shutdown", s_shutdown ? 1 : 0);
            Append(block, "webview_udf_path", s_dataFolder.Length == 0 ? "-" : s_dataFolder);
            Append(block, "webview_udf_cleanup", s_shutdownCleanup);
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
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
                // 读数文件写不进去不影响引擎行为；C++ 侧读不到会自己报"没有读数"。
            }
        }

        private static void Append(StringBuilder block, string key, object value)
        {
            block.Append(key).Append('=')
                .Append(Convert.ToString(value, CultureInfo.InvariantCulture))
                .Append('\n');
        }

        private static string Text(float value)
        {
            return value.ToString("F2", CultureInfo.InvariantCulture);
        }

        private static void Write(string line)
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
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

        // ---- 反向接口绑定（与 DockingFrameProbe 同一口径：跨模块只走函数表）----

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

        /// <summary>关闭宿主（控制器 + 纹理 + UDF 残留检查）。可由门控 `..._PROBE_SHUTDOWN=1` 提前触发。</summary>
        private static void ShutdownHost()
        {
            s_shutdown = true;
            s_shutdownCleanup = s_host == null ? "absent" : s_host.Shutdown(s_dataFolder);
            Host.LogFromEditor("[webview 探针] 宿主已关闭（UDF 收尾：" + s_shutdownCleanup + "）");
            Write("webview_shutdown=1");
            Write("webview_udf_cleanup=" + s_shutdownCleanup);
        }

        /// <summary>`Host.Shutdown` 的收尾（先于 hostfxr_close / 引擎窗口销毁）：关控制器、放纹理。</summary>
        internal static void Shutdown()
        {
            if (s_shutdown || s_host == null)
            {
                return;
            }
            ShutdownHost();
        }
    }
}
