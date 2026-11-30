// imgui-asset-browser 2.1 / 3.1 / design D2-D5：ImGui 窗内嵌**资产浏览器页面**（`assets.html`）的 C# 探针。
//
// 与 `WebViewPanelProbe`（spike 测试页）的关系：同一个通用宿主 `WebViewPanelHost`（离屏子窗 / DPI /
// sRGB / CapturePreview 桥 / CDP 输入 / 导航 4xx-5xx 判失败），本探针只提供**资产页的面板配置**：
//   * URL = `http://localhost:<CASCADED_EDITOR_PORT>/assets.html`（端口由只后端服务决定，默认 18390）；
//   * 尺寸写死 480x320（design D3，spike 常量；页面已自适应，块形直接渲染，前端零改动）；
//   * UDF = `%TEMP%\cascaded-imgui-asset-browser`；
//   * 资产树 oracle 脚本（ExecuteScript 读页面真值：条目总数 / 顶层目录名 / 各目录 details.open /
//     可见行数 / summary / 元素矩形 / 连接状态）；
//   * 读数键前缀 `asset_`（另写 `webview_capture_ok/fail/skip` 三个别名 —— tasks 2.1 明确点名这三个键，
//     资产探针的捕获计数与 spike 同口径）。
//
// 显示：`OnFrame` 里**单次**调 `IImGui.SceneView("资产浏览器", 1, texture)`（三参，内部自带 Begin/End，
// 与 spike 探针一致；不外包 Begin/End）。scene id 用 1（0 留给 spike 的 `WebView` 窗，C++ 用例按 id 读
// 内容区矩形）。
//
// 门控：`CASCADED_IMGUI_ASSET_BROWSER` = 读数文件路径（不设 = Tick/OnFrame 零行为，生产不受影响）。
// 模式（`CASCADED_IMGUI_ASSET_BROWSER_MODE`，每帧重读，用于进程内切红态）：
//   * `green`      —— 绿态：加载真实资产页，悬停时经 CDP 转发鼠标（折叠 / 刷新 / 滚动都走这条链）；
//   * `no-forward` —— 红态②：同一真实页，但**不注入**任何鼠标事件（点不动 ⇒ details.open 不变）；
//   * `blank`      —— 红态③：显式白底 data: URL（不用 about:blank，理由同 spike 探针）；
//   * `no-service` —— 红①：导航到**没有服务**的端口，宿主必须显式报导航失败（命名错误码）；
//   * `nav-503`    —— 红①附：导航到本探针自起的返回 503 的自检服务，宿主必须**把 503 当失败**
//                     （现状只判 IsSuccess 会把 503 错误页当成功 —— 本 change 修的就是这条）。
//
// 输入通道（测试驱动，不是产品绑定）：ImGui 鼠标状态没有进 `IImGui` 绑定面，所以 C++ 用例经环境变量
// 注入：`CASCADED_IMGUI_ASSET_BROWSER_MOUSE` = "x,y"（ImGui 主视口本地坐标）、`..._MOUSE_BUTTON`、
// `..._MOUSE_WHEEL`；未设 MOUSE 时退到真实窗口鼠标（交互 HOLD 截图验收用）。
using System;
using System.Globalization;
using System.IO;
using System.Net;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Editor;

namespace Scripting.Managed
{
    internal static unsafe class AssetBrowserProbe
    {
        internal const string ReadingsVariable = "CASCADED_IMGUI_ASSET_BROWSER";
        internal const string ModeVariable = "CASCADED_IMGUI_ASSET_BROWSER_MODE";
        internal const string MouseVariable = "CASCADED_IMGUI_ASSET_BROWSER_MOUSE";
        internal const string MouseButtonVariable = "CASCADED_IMGUI_ASSET_BROWSER_MOUSE_BUTTON";
        internal const string MouseWheelVariable = "CASCADED_IMGUI_ASSET_BROWSER_MOUSE_WHEEL";
        internal const string ShutdownVariable = "CASCADED_IMGUI_ASSET_BROWSER_SHUTDOWN";

        /// <summary>显示窗口名（**必须与 IMGUIContext.cpp 的 DockBuilder 名单逐字一致**，否则被 dock 不了）。</summary>
        internal const string WindowTitle = "资产浏览器";

        /// <summary>scene id（0 留给 spike 的 WebView 窗；C++ 用例按 1 读内容区矩形）。</summary>
        internal const int SceneId = 1;

        /// <summary>尺寸写死 480x320（design D3，沿用 spike 常量；本批不做 resize）。</summary>
        internal const int PanelWidth = 480;
        internal const int PanelHeight = 320;

        /// <summary>WebView2 用户数据目录（本 change 写死；与 spike / 编辑器默认目录隔离）。</summary>
        internal const string DataFolderName = "cascaded-imgui-asset-browser";

        /// <summary>编辑器服务默认端口（门控 `CASCADED_EDITOR_PORT` 优先；测试用 184xx）。</summary>
        internal const int DefaultEditorPort = 18390;

        /// <summary>红①「没有服务」的端口（固定、低于动态端口起点 49152；被占用则红态构造失败要显式报出）。</summary>
        internal const int NoServicePort = 18499;

        /// <summary>红①附「503 自检服务」的端口（本探针自己起一个只回 503 的 HttpListener）。</summary>
        internal const int Selftest503Port = 18498;

        /// <summary>
        /// 资产树 oracle（ExecuteScript，读页面真实值，不靠像素猜）：返回 10 段 `;` 分隔：
        ///   0 条目总数（`.tree-file` DOM 计数）          1 可见行数（offsetParent 非空）
        ///   2 顶层目录名（`|` 分隔）                      3 各目录 details.open（`名字=0/1`，`|` 分隔）
        ///   4 summary 文本                                5 树是否显示（1/0）
        ///   6 顶层目录 summary 矩形（`名字=l,t,w,h`）      7 刷新按钮矩形（l,t,w,h）
        ///   8 连接状态文本                                9 页面视口（`宽x高`）
        /// 页面没有资产树元素（白底负控页 / 错误页）时返回 "none"。
        /// </summary>
        internal const string AssetTreeScript =
            "(function(){" +
            "var tree=document.getElementById('asset-tree');" +
            "var summary=document.getElementById('asset-summary');" +
            "if(!tree||!summary){return 'none';}" +
            "function rect(el){if(!el){return 'none';}var r=el.getBoundingClientRect();" +
            "return [r.left,r.top,r.width,r.height].join(',');}" +
            "var files=tree.querySelectorAll('.tree-file');" +
            // 可见行 = **沿祖先 details 链逐个查 open**（确定性 DOM 状态，不依赖布局）：
            // 实测 `offsetParent` 在闭合的 `<details>` 里仍非 null（Chrome 对 details 内容的隐藏方式
            // 不保证把后代 offsetParent 置空），拿它统计会把折叠掉的行算成可见 —— 折叠后读数一直 30。
            "var visible=0;" +
            "for(var i=0;i<files.length;i++){" +
            "var node=files[i].parentElement;var hidden=false;" +
            "while(node&&node!==tree){" +
            "if(node.tagName==='DETAILS'&&!node.open){hidden=true;break;}" +
            "node=node.parentElement;}" +
            "if(!hidden){visible++;}}" +
            "var topUl=tree.querySelector('ul.tree-root');" +
            "var top=[];var dirRects=[];" +
            "if(topUl){for(var j=0;j<topUl.children.length;j++){" +
            "var li=topUl.children[j];" +
            "if(!li.classList||!li.classList.contains('tree-dir')){continue;}" +
            "var details=li.querySelector('details');" +
            "var sm=details?details.querySelector('summary'):null;" +
            "if(sm){top.push(sm.textContent);dirRects.push(sm.textContent+'='+rect(sm));}}}" +
            "var all=tree.querySelectorAll('.tree-dir > details');" +
            "var open=[];" +
            "for(var k=0;k<all.length;k++){var s=all[k].querySelector('summary');" +
            "open.push((s?s.textContent:'?')+'='+(all[k].open?1:0));}" +
            "var refresh=document.getElementById('refresh-assets');" +
            "var status=document.getElementById('connection-status');" +
            "return [files.length,visible,top.join('|'),open.join('|'),summary.textContent," +
            "tree.hidden?0:1,dirRects.join('|'),rect(refresh)," +
            "(status?status.textContent:''),window.innerWidth+'x'+window.innerHeight].join(';');" +
            "})()";

        /// <summary>
        /// 红态③ 的负控页：**显式白底**、无资产树元素、无脚本（与 spike 探针同一理由不用 about:blank：
        /// 它跟随浏览器色彩方案，写死 (255,255,255) 会随浏览器设置漂移）。
        /// </summary>
        private const string BlankPageHtml =
            "<!doctype html><html style=\"margin:0;padding:0;width:100%;height:100%;background:#FFFFFF\">" +
            "<body style=\"margin:0;padding:0;width:100%;height:100%;background:#FFFFFF\"></body></html>";

        private static IImGui s_imgui;
        private static AssetBrowserUI s_uiImplementation;
        private static ulong s_uiHandle;
        private static WebViewPanelHost s_host;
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

        // 资产树 oracle 结果（ExecuteScript 解析写进这些字段；读数键 `asset_tree_*`）。
        private static string s_treeFileCount = "-";
        private static string s_treeVisibleFiles = "-";
        private static string s_treeTopDirs = "-";
        private static string s_treeOpenDirs = "-";
        private static string s_treeSummary = "-";
        private static string s_treePresent = "0";
        private static string s_treeDirRects = "-";
        private static string s_treeRefreshRect = "-";
        private static string s_connectionStatus = "-";

        /// <summary>红态 nav-503 的自检服务（只在探针进程内起，只回 503，用后关）。</summary>
        private static HttpListener s_selftest503Listener;
        private static Thread s_selftest503Thread;

        /// <summary>实现类：C# 侧唯一被 C++ 每帧调用的反向回调（门控帧路径）。</summary>
        private sealed class AssetBrowserUI : ImGuiUIBase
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
                try
                {
                    // 读数写入也在 try 里：OnFrame 是**反向代理回调**，任何托管异常穿出到 C++ 未被捕获
                    // 都会终止进程（核心原则：回调里只允许记录错误，不允许抛出）。
                    WriteBlock();
                }
                catch (Exception ex)
                {
                    s_probeError = "OnFrame 读数异常：" + ex.GetType().Name + ":" + ex.Message;
                }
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
                    s_error = "E_ASSETBROWSER_INIT_FAILED：探针初始化异常：" + ex.GetType().Name + ":" + ex.Message;
                    s_initialized = true;
                }
            }
            if (s_imgui == null)
            {
                return;
            }
            if (!s_shutdown && Environment.GetEnvironmentVariable(ShutdownVariable) == "1")
            {
                try
                {
                    ShutdownHost();
                }
                catch (Exception ex)
                {
                    // 关闭路径也必须干净失败：控制器已部分关闭时 WebView2 可能抛，记命名错误码，
                    // 不让异常穿出 Tick（Host.Tick 的 catch 会把整个 Tick 判错，读数就断在半路）。
                    s_error = "E_ASSETBROWSER_SHUTDOWN_FAILED：关闭宿主时异常：" + ex.GetType().Name + ":" + ex.Message;
                    s_shutdown = true;
                    s_shutdownCleanup = "close-failed";
                    WriteBlock();
                }
                return;
            }
            if (s_shutdown)
            {
                return;
            }
            if (s_error.Length == 0 && s_host == null)
            {
                return;
            }
            s_mode = ReadMode();
            try
            {
                ApplyModeChange();
                if (s_host != null)
                {
                    s_host.Pump(s_tick);
                    // 纹理尺寸跟随 ImGui 内容区（SceneView 是拉伸绘制；1:1 才不糊）。
                    SyncPanelSize();
                    PumpInput();
                }
            }
            catch (Exception ex)
            {
                s_error = "E_ASSETBROWSER_TICK_FAILED：探针每帧推进异常：" + ex.GetType().Name + ":" + ex.Message;
            }
        }

        private static void Initialize(EngineApiMirror* api)
        {
            BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiInterfaceId, "IImGui",
                table => IImGuiBindings.Bind(table), out void* imguiInstance);
            s_imgui = new IImGui(new IImGuiLease { Self = imguiInstance });
            BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiUIInterfaceId, "IImGuiUI",
                table => IImGuiUIBindings.Bind(table), out _);
            s_uiImplementation = new AssetBrowserUI();
            s_uiHandle = IImGuiUIBindings.Create(s_uiImplementation);
            Write("ui_handle=" + s_uiHandle.ToString(CultureInfo.InvariantCulture));
            Write("ui_created=1");
            s_mode = ReadMode();
            s_lastMode = s_mode;
            s_dataFolder = Path.Combine(Path.GetTempPath(), DataFolderName);
            try
            {
                Directory.CreateDirectory(s_dataFolder);
            }
            catch (Exception ex)
            {
                s_error = "E_ASSETBROWSER_UDF_FAILED：WebView2 用户数据目录创建失败：" + ex.GetType().Name + ":" +
                          ex.Message;
                Host.LogFromEditor("[资产浏览器 探针] " + s_error);
                s_initialized = true;
                return;
            }
            Write("asset_udf_path=" + s_dataFolder);
            if (s_mode == "nav-503" && !StartSelftest503Server(out string selftestError))
            {
                // 红态构造失败必须显式：503 自检服务起不来（端口被占）时，报命名错误码，不静默变成绿。
                s_error = selftestError;
                Host.LogFromEditor("[资产浏览器 探针] " + s_error);
                s_initialized = true;
                return;
            }
            IWindow mainWindow = Host.ScriptMainWindow();
            if (mainWindow == null)
            {
                s_error = "E_ASSETBROWSER_PARENT_HWND：主窗表面对象取不到（" + ReadingsVariable + " 门控下要挂主窗 HWND）";
                Host.LogFromEditor("[资产浏览器 探针] " + s_error);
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
                s_error = "E_ASSETBROWSER_PARENT_HWND：取主窗 HWND 失败：" + ex.GetType().Name + ":" + ex.Message;
                s_parentHwnd = IntPtr.Zero;
            }
            if (s_parentHwnd == IntPtr.Zero)
            {
                if (s_error.Length == 0)
                {
                    s_error = "E_ASSETBROWSER_PARENT_HWND：主窗 HWND 为空";
                }
                Host.LogFromEditor("[资产浏览器 探针] " + s_error);
                s_initialized = true;
                return;
            }
            var config = new WebViewPanelConfig
            {
                Url = UrlForMode(s_mode),
                Width = PanelWidth,
                Height = PanelHeight,
                DataFolderName = DataFolderName,
                ReadingPrefix = "asset",
                ErrorPrefix = "E_ASSETBROWSER",
                HandshakeScript = AssetTreeScript,
                ApplyHandshake = ApplyHandshake,
            };
            s_host = new WebViewPanelHost(config);
            if (!s_host.Start(s_parentHwnd, s_dataFolder, out string startError))
            {
                s_error = startError;
                s_host = null;
                Host.LogFromEditor("[资产浏览器 探针] " + s_error);
            }
            else
            {
                s_host.Navigate(UrlForMode(s_mode));
                Host.LogFromEditor("[资产浏览器 探针] 宿主已启动：主窗 HWND " + (long)s_parentHwnd + "、UDF " +
                                   s_dataFolder + "、模式 " + s_mode + "、目标 " + UrlForMode(s_mode));
            }
            s_initialized = true;
        }

        /// <summary>
        /// oracle 解析（资产树 10 段）：写 `asset_tree_*` 读数；页面尺寸回填宿主（CSS↔ImGui 坐标换算用）。
        /// 返回 false = 段数不对（宿主会写 `asset_script_error`，不静默）。
        /// </summary>
        private static bool ApplyHandshake(string text, WebViewPanelHost host)
        {
            if (text == "none" || text == "null" || text.Length == 0)
            {
                // 白底负控页 / 非资产页：没有资产树元素 —— 这是可读的"没有树"，不是错误。
                s_treeFileCount = "0";
                s_treeVisibleFiles = "0";
                s_treeTopDirs = "-";
                s_treeOpenDirs = "-";
                s_treeSummary = "-";
                s_treePresent = "0";
                s_treeDirRects = "-";
                s_treeRefreshRect = "-";
                s_connectionStatus = "-";
                host.PageSize = "none";
                return true;
            }
            string[] parts = text.Split(';');
            if (parts.Length != 10)
            {
                return false;
            }
            s_treeFileCount = parts[0];
            s_treeVisibleFiles = parts[1];
            s_treeTopDirs = parts[2].Length == 0 ? "-" : parts[2];
            s_treeOpenDirs = parts[3].Length == 0 ? "-" : parts[3];
            s_treeSummary = parts[4].Length == 0 ? "-" : parts[4];
            s_treePresent = parts[5];
            s_treeDirRects = parts[6].Length == 0 ? "-" : parts[6];
            s_treeRefreshRect = parts[7];
            s_connectionStatus = parts[8].Length == 0 ? "-" : parts[8];
            int separator = parts[9].IndexOf('x');
            if (separator <= 0 ||
                !int.TryParse(parts[9].Substring(0, separator), NumberStyles.Integer, CultureInfo.InvariantCulture,
                    out int pageWidth) ||
                !int.TryParse(parts[9].Substring(separator + 1), NumberStyles.Integer, CultureInfo.InvariantCulture,
                    out int pageHeight))
            {
                return false;
            }
            host.SetPageSize(pageWidth, pageHeight);
            return true;
        }

        /// <summary>模式切换：URL 变了要重导航（红态切换靠它重置页面）。</summary>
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
            s_lastMode = s_mode;
            s_previousButtonDown = false;
            s_host.Navigate(desired);
            Host.LogFromEditor("[资产浏览器 探针] 导航目标切换：" + desired + "（模式 " + s_mode + "）");
        }

        private static string ReadMode()
        {
            string value = Environment.GetEnvironmentVariable(ModeVariable);
            return string.IsNullOrEmpty(value) ? "green" : value;
        }

        private static int EditorPort()
        {
            string text = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PORT");
            return int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out int port) &&
                   port >= 1 && port <= 65535
                ? port
                : DefaultEditorPort;
        }

        private static string UrlForMode(string mode)
        {
            if (mode == "blank")
            {
                return "data:text/html;base64," +
                       Convert.ToBase64String(Encoding.UTF8.GetBytes(BlankPageHtml));
            }
            if (mode == "no-service")
            {
                // 红①：没有任何服务监听这个端口 ⇒ 宿主导航必须失败并写命名错误码。
                return "http://localhost:" + NoServicePort + "/assets.html";
            }
            if (mode == "nav-503")
            {
                // 红①附：服务在、但回 503（页面没构建的错误页形态）⇒ 宿主必须把 5xx 当失败。
                return "http://localhost:" + Selftest503Port + "/assets.html";
            }
            return "http://localhost:" + EditorPort() + "/assets.html";
        }

        // -----------------------------------------------------------------------------------------
        // 红态 nav-503 的自检服务：只回 503（不写真文件、不碰编辑器服务）
        // -----------------------------------------------------------------------------------------

        private static bool StartSelftest503Server(out string error)
        {
            error = string.Empty;
            try
            {
                s_selftest503Listener = new HttpListener();
                s_selftest503Listener.Prefixes.Add("http://localhost:" + Selftest503Port + "/");
                s_selftest503Listener.Start();
            }
            catch (Exception ex)
            {
                s_selftest503Listener = null;
                error = "E_ASSETBROWSER_SELFTEST_503：503 自检服务起不来（端口 " + Selftest503Port +
                        " 可能被占用）：" + WebViewPanelHost.Describe(ex);
                return false;
            }
            s_selftest503Thread = new Thread(() =>
            {
                while (true)
                {
                    HttpListenerContext context;
                    try
                    {
                        context = s_selftest503Listener.GetContext();
                    }
                    catch (Exception)
                    {
                        return; // Stop/Close 之后的正常退出
                    }
                    try
                    {
                        byte[] body = Encoding.UTF8.GetBytes("503 自检错误页（页面未构建）");
                        context.Response.StatusCode = 503;
                        context.Response.ContentType = "text/html; charset=utf-8";
                        context.Response.OutputStream.Write(body, 0, body.Length);
                        context.Response.Close();
                    }
                    catch (Exception)
                    {
                        // 单个请求写失败不影响自检服务（下一次请求照常回 503）。
                    }
                }
            })
            {
                IsBackground = true,
                Name = "资产浏览器探针 503 自检服务",
            };
            s_selftest503Thread.Start();
            return true;
        }

        private static void StopSelftest503Server()
        {
            try
            {
                s_selftest503Listener?.Stop();
                s_selftest503Listener?.Close();
            }
            catch (Exception)
            {
                // 关闭路径的异常不覆盖已记录的失败原因。
            }
            s_selftest503Listener = null;
            s_selftest503Thread = null;
        }

        // -----------------------------------------------------------------------------------------
        // 输入：ImGui 鼠标位置 → 内容区判定 → CSS 坐标 → CDP 转发（完整链，不直发 CDP）
        // -----------------------------------------------------------------------------------------

        private static void PumpInput()
        {
            if (s_host == null || !s_host.ControllerReady || !s_host.NavigationDone)
            {
                return;
            }
            if (s_mode != "green")
            {
                // no-forward（红态②）/ blank / no-service / nav-503：不注入任何鼠标事件。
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
                ++s_forwardSkip;
                return;
            }
            int pageWidth = s_host.PageWidth() > 0 ? s_host.PageWidth() : PanelWidth;
            int pageHeight = s_host.PageHeight() > 0 ? s_host.PageHeight() : PanelHeight;
            int pageX = ToPage(mouseX - rect.x, rect.width, pageWidth);
            int pageY = ToPage(mouseY - rect.y, rect.height, pageHeight);
            ++s_injectFrame;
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

        /// <summary>
        /// 纹理尺寸跟随内容区（2.1 / 4.2）：SceneView 把纹理拉伸画进内容区，纹理尺寸 = 内容区尺寸才 1:1
        /// 不糊。内容区取上一帧 SceneView 的返回值（首帧可能是浮动窗尺寸，几帧内收敛到 dock 节点尺寸）。
        /// </summary>
        private static void SyncPanelSize()
        {
            if (s_host == null || !s_host.ControllerReady || !s_hasLastRect)
            {
                return;
            }
            if (s_lastRect.width < 1.0f || s_lastRect.height < 1.0f)
            {
                return;
            }
            int width = (int)Math.Round(s_lastRect.width);
            int height = (int)Math.Round(s_lastRect.height);
            s_host.Resize(width, height);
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
            string injected = Environment.GetEnvironmentVariable(MouseWheelVariable);
            return int.TryParse(injected, NumberStyles.Integer, CultureInfo.InvariantCulture, out int delta) ? delta : 0;
        }

        // -----------------------------------------------------------------------------------------
        // 显示：`SceneView("资产浏览器", 1, texture)` 单调用（三参，内部自带 Begin/End）
        // -----------------------------------------------------------------------------------------

        private static void Draw()
        {
            GPUTexture texture = s_host != null ? s_host.Texture : null;
            if (texture != null)
            {
                SceneViewRect rect = s_imgui.SceneView(WindowTitle, SceneId, texture);
                s_lastRect = rect;
                s_hasLastRect = true;
                s_display = 1;
            }
            else
            {
                bool open = s_imgui.Begin(WindowTitle, 0);
                if (open)
                {
                    s_imgui.Text("资产浏览器：没有可显示的网页像素");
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
        }

        // -----------------------------------------------------------------------------------------
        // 读数（`asset_*`；另写 `webview_capture_ok/fail/skip` 别名，tasks 2.1 点名这三个键）
        // -----------------------------------------------------------------------------------------

        private static void WriteBlock()
        {
            var block = new StringBuilder(1536);
            Append(block, "asset_mode", s_mode);
            Append(block, "asset_tick", s_tick);
            Append(block, "asset_frame", s_frame);
            // 统一错误通道：探针级错误优先；没有时把宿主的传输层错误（导航失败/运行时缺失等）并进来 ——
            // 红①「无服务」的命名错误码 `E_ASSETBROWSER_NAV_FAILED` 因此在 `asset_error` 里可读，
            // `asset_host_error` 仍保留原始传输错误（两个键都给，判据与诊断各取所需）。
            string effectiveError = s_error.Length != 0
                ? s_error
                : (s_host != null && s_host.Error.Length != 0 ? s_host.Error : "-");
            Append(block, "asset_error", effectiveError);
            Append(block, "asset_probe_error", s_probeError.Length == 0 ? "-" : s_probeError);
            if (s_host != null)
            {
                s_host.WriteReadings(block);
            }
            else
            {
                // 启动失败 / 运行时异常：键仍必须存在（缺键判红），值取空态。
                Append(block, "asset_controller", 0);
                Append(block, "asset_nav", 0);
                Append(block, "asset_url", "-");
                Append(block, "asset_host_hwnd", (long)s_parentHwnd);
                Append(block, "asset_child_hwnd", 0L);
                Append(block, "asset_child_class", "-");
                Append(block, "asset_child_candidates", "-");
                Append(block, "asset_child_rect", "-");
                Append(block, "asset_host_error", "-");
                Append(block, "asset_png_size", "-");
                Append(block, "asset_page_size", "-");
                Append(block, "asset_png_center", "-");
                Append(block, "asset_png_sample", "-");
                Append(block, "asset_capture_ok", 0);
                Append(block, "asset_capture_fail", 0);
                Append(block, "asset_capture_skip", 0);
                Append(block, "asset_capture_frame", 0);
                Append(block, "asset_capture_error", "-");
                Append(block, "asset_script_frame", 0);
                Append(block, "asset_script_error", "-");
                Append(block, "asset_input_error", "-");
            }
            Append(block, "asset_nav_http", s_host == null ? 0 : s_host.NavigationHttpStatus);
            Append(block, "asset_display", s_display);
            Append(block, "asset_rect", s_hasLastRect
                ? Text(s_lastRect.x) + "," + Text(s_lastRect.y) + "," + Text(s_lastRect.width) + "," +
                  Text(s_lastRect.height)
                : "-");
            Append(block, "asset_tree_file_count", s_treeFileCount);
            Append(block, "asset_tree_visible_files", s_treeVisibleFiles);
            Append(block, "asset_tree_top_dirs", s_treeTopDirs);
            Append(block, "asset_tree_open_dirs", s_treeOpenDirs);
            Append(block, "asset_tree_summary", s_treeSummary);
            Append(block, "asset_tree_present", s_treePresent);
            Append(block, "asset_tree_dir_rects", s_treeDirRects);
            Append(block, "asset_tree_refresh_rect", s_treeRefreshRect);
            Append(block, "asset_connection_status", s_connectionStatus);
            Append(block, "asset_hovered", s_hovered ? 1 : 0);
            Append(block, "asset_forward_move", s_forwardMove);
            Append(block, "asset_forward_down", s_forwardDown);
            Append(block, "asset_forward_up", s_forwardUp);
            Append(block, "asset_forward_wheel", s_forwardWheel);
            Append(block, "asset_forward_skip", s_forwardSkip);
            Append(block, "asset_inject_frame", s_injectFrame);
            // tasks 2.1 点名这三个计数键（与 spike 同口径）：资产探针的捕获计数同时写 asset_* 与 webview_*。
            Append(block, "webview_capture_ok", s_host == null ? 0 : s_host.CaptureOk);
            Append(block, "webview_capture_fail", s_host == null ? 0 : s_host.CaptureFail);
            Append(block, "webview_capture_skip", s_host == null ? 0 : s_host.CaptureSkip);
            Append(block, "asset_shutdown", s_shutdown ? 1 : 0);
            Append(block, "asset_udf_path", s_dataFolder.Length == 0 ? "-" : s_dataFolder);
            Append(block, "asset_udf_cleanup", s_shutdownCleanup);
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

        /// <summary>关闭宿主（控制器 + 纹理 + UDF 残留检查）+ 关 503 自检服务。可由门控提前触发。</summary>
        private static void ShutdownHost()
        {
            s_shutdown = true;
            s_shutdownCleanup = s_host == null ? "absent" : s_host.Shutdown(s_dataFolder);
            StopSelftest503Server();
            Host.LogFromEditor("[资产浏览器 探针] 宿主已关闭（UDF 收尾：" + s_shutdownCleanup + "）");
            Write("asset_shutdown=1");
            Write("asset_udf_cleanup=" + s_shutdownCleanup);
        }

        /// <summary>`Host.Shutdown` 的收尾（先于 hostfxr_close / 引擎窗口销毁）：关控制器、放纹理。</summary>
        internal static void Shutdown()
        {
            if (s_shutdown || s_host == null)
            {
                StopSelftest503Server();
                return;
            }
            ShutdownHost();
        }
    }
}
