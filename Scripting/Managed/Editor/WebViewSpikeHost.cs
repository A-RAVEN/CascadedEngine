// imgui-webview-spike 1.1 / 2.1 / 3.1：窗口模式 WebView2 宿主（挂**主窗** HWND）+ CapturePreview 像素桥 +
// 输入注入（CDP `Input.dispatchMouseEvent`）。
//
// 与 EditorWindow / SpikeWindow 的关系：**同一套宿主模式**（引擎主线程建环境/控制器、每帧 Pump 轮询异步
// 任务、关闭先于宿主关闭、`CoreWebView2Controller` 不实现 IDisposable 所以用 `Close()`），区别只有三点：
//   ① 不建新窗 —— 控制器直接挂在已经存在的主窗 HWND 上（design D1：`CreateCoreWebView2ControllerAsync(主窗 Hwnd)`）；
//   ② 像素**留在进程内**：CapturePreviewAsync(PNG) → 纯 C# 解码（`PngDecoder`）→ 上传 480x320 外部
//      `GPUTexture` → 交 C# 的 `IImGui.SceneView` 显示（design D2）。不落盘、不经过宿主交换链；
//   ③ 输入走 **CDP**（`Input.dispatchMouseEvent`，Puppeteer 同款通道）—— 不是窗口消息：PostMessage 合成
//      鼠标消息实测对 WebView2 无效（U1' 裁决，见下面输入一节的注释与 evidence/3.1-U1-*.txt）。
//
// 子 HWND 摆屏外（design D1 写死 x=10000）但保持 visible：**不能**让它盖在父窗客户区上 —— 那样截图里
// 看到的网页像素是"OS 叠上来的"，不是 C# 采样显示的（视觉验收会变成假绿）。
//
// 等待上限 40 秒（spec R1 写死，用 Stopwatch 按真实时间算，不是帧数）；调用方每帧 5ms sleep 推进异步任务。
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading.Tasks;
using Microsoft.Web.WebView2.Core;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed.Assets.Importers;

namespace Scripting.Managed.Editor
{
    internal sealed class WebViewSpikeHost
    {
        // WebView2 控制器尺寸（design D1 写死：spike 不做 resize，跟随 ImGui 窗 resize 后置）。
        internal const int WebViewWidth = 480;
        internal const int WebViewHeight = 320;

        // 屏外位置（design D1：「如 x=10000」）：子窗保持 visible，只把它挪出父窗客户区。
        private const int OffscreenX = 10000;
        private const int OffscreenY = 10000;

        // 等待上限（spec R1 写死 40 秒）：环境 / 控制器 / 导航各自从这个时钟算；超时写可读错误。
        private static readonly TimeSpan WaitLimit = TimeSpan.FromSeconds(40);

        // 测试页按钮的写死几何（spec D4：left:20px; top:20px; width:120px; height:60px）——
        // 只用来在解码出的 PNG 上取"按钮中心那一点"当诊断读数，不参与任何判据换算。
        private const int TestButtonLeft = 20;
        private const int TestButtonTop = 20;
        private const int TestButtonWidth = 120;
        private const int TestButtonHeight = 60;

        internal IntPtr ParentHwnd { get; private set; }
        internal IntPtr ChildHwnd { get; private set; }
        /// <summary>子 HWND 的窗口类名（读数用：证明找到的是 WebView2 的 Chromium 子窗，不是别的东西）。</summary>
        internal string ChildClass = string.Empty;
        /// <summary>枚举到的候选子窗（`类名@句柄` 列表，读数用：找不到时能看清有什么）。</summary>
        internal string ChildCandidates = string.Empty;
        /// <summary>SetWindowPos 之后的子窗矩形（读数用：证明它真的在屏外）。</summary>
        internal string ChildRect = string.Empty;

        internal bool ControllerReady;
        internal bool NavigationDone;
        /// <summary>错误：**错误码 + 说明**（spec R1：运行时缺失/控制器创建失败 MUST 显式报错点名原因）。</summary>
        internal string Error = string.Empty;
        /// <summary>当前（或最近一次）导航目标。</summary>
        internal string Target = string.Empty;

        // 最近一次 PNG 解码的读数。
        internal string PngSize = "-";
        internal string PageSize = "-";
        internal string PngCenter = "-";
        internal string PngButton = "-";

        // 捕获计数（spec R2：webview_capture_ok/fail/skip + 最后捕获帧号）。
        internal int CaptureOk;
        internal int CaptureFail;
        internal int CaptureSkip;
        internal int LastCaptureFrame;
        internal string CaptureError = string.Empty;
        internal int CaptureIntervalTicks = 30;

        // ExecuteScriptAsync 页面握手（独立 oracle：按钮矩形 + 点击计数，spec R3）。
        internal string ButtonRect = "-";
        internal string ClickCount = "-";
        internal int ScriptFrame;
        internal string ScriptError = string.Empty;
        internal int ScriptIntervalTicks = 30;

        // 输入注入的错误（注入次数由探针自己记，读数是探针写的 webview_forward_*）。
        internal string InputError = string.Empty;

        internal GPUTexture Texture { get; private set; }
        internal int TextureFrame;
        private int m_TextureWidth;
        private int m_TextureHeight;

        private Task<CoreWebView2Environment> m_EnvironmentTask;
        private Task<CoreWebView2Controller> m_ControllerTask;
        private CoreWebView2Controller m_Controller;
        private int m_Step; // 0 = 未启动，1 = 等环境，2 = 等控制器，3 = 等导航，4 = 就绪
        private Stopwatch m_StepWatch;
        private bool m_NavigationFinished;
        private bool m_NavigationOk;
        private string m_NavigationError = string.Empty;

        private Task m_CaptureTask;
        private System.IO.MemoryStream m_CaptureStream;
        private int m_CaptureCountdown;

        private Task<string> m_ScriptTask;
        private int m_ScriptCountdown;

        /// <summary>启动环境创建（主线程调用）。失败返回 false 并给错误码+原因。</summary>
        internal bool Start(IntPtr parentHwnd, string dataFolder, out string error)
        {
            error = string.Empty;
            ParentHwnd = parentHwnd;
            if (ParentHwnd == IntPtr.Zero)
            {
                error = "E_WEBVIEW_PARENT_HWND：主窗 HWND 为空，无法挂窗口模式 WebView2 控制器";
                return false;
            }
            try
            {
                m_StepWatch = Stopwatch.StartNew();
                // 颜色确定性（实测校准前的主因）：CapturePreview 返回的是 Chromium 合成后的输出，
                // 默认会按**显示器 ICC 配置**做色彩管理 —— 纯 #0000FF 实测被转成 (40,10,245)（见
                // evidence 的校准记录）。`--force-color-profile=srgb` 把输出色彩空间钉成 sRGB，
                // 页面写死色才能逐字节对得上（否则写死值会随显示器配置变化）。
                var options = new CoreWebView2EnvironmentOptions("--force-color-profile=srgb");
                m_EnvironmentTask = CoreWebView2Environment.CreateAsync(null, dataFolder, options);
                m_Step = 1;
                return true;
            }
            catch (Exception ex)
            {
                error = "E_WEBVIEW_ENV_FAILED：WebView2 环境创建调用失败（运行时可能未安装）：" + Describe(ex);
                return false;
            }
        }

        /// <summary>
        /// 每帧推进状态机（主线程，不阻塞）：环境 → 控制器（含子窗摆屏外）→ 导航 → 就绪后推进捕获与握手。
        /// </summary>
        internal void Pump(int frame)
        {
            if (Error.Length != 0 || m_Step == 0)
            {
                return;
            }
            try
            {
                if (m_Step == 1)
                {
                    if (m_EnvironmentTask == null)
                    {
                        Fail("E_WEBVIEW_ENV_FAILED：WebView2 环境任务为空");
                        return;
                    }
                    if (m_EnvironmentTask.IsFaulted)
                    {
                        Fail("E_WEBVIEW_ENV_FAILED：WebView2 环境创建失败（运行时可能未安装）：" +
                             Describe(m_EnvironmentTask.Exception));
                        return;
                    }
                    if (!m_EnvironmentTask.IsCompleted)
                    {
                        if (m_StepWatch.Elapsed > WaitLimit)
                        {
                            Fail("E_WEBVIEW_ENV_FAILED：WebView2 环境创建超过 " + WaitLimit.TotalSeconds + " 秒未完成");
                        }
                        return;
                    }
                    m_ControllerTask = m_EnvironmentTask.Result.CreateCoreWebView2ControllerAsync(ParentHwnd);
                    m_Step = 2;
                    m_StepWatch.Restart();
                    return;
                }
                if (m_Step == 2)
                {
                    if (m_ControllerTask == null)
                    {
                        Fail("E_WEBVIEW_CONTROLLER_FAILED：WebView2 控制器任务为空");
                        return;
                    }
                    if (m_ControllerTask.IsFaulted)
                    {
                        Fail("E_WEBVIEW_CONTROLLER_FAILED：WebView2 控制器创建失败：" +
                             Describe(m_ControllerTask.Exception));
                        return;
                    }
                    if (!m_ControllerTask.IsCompleted)
                    {
                        if (m_StepWatch.Elapsed > WaitLimit)
                        {
                            Fail("E_WEBVIEW_CONTROLLER_FAILED：WebView2 控制器创建超过 " +
                                 WaitLimit.TotalSeconds + " 秒未完成");
                        }
                        return;
                    }
                    m_Controller = m_ControllerTask.Result;
                    // 固定 480x320（design D1）：Bounds 相对父窗客户区，本 spike 不做 resize。
                    m_Controller.Bounds = new System.Drawing.Rectangle(0, 0, WebViewWidth, WebViewHeight);
                    // design D3 写死 DPI=1：**先关掉"自动跟踪显示器缩放"**，再把光栅化比例钉成 1.0。
                    // 只设 RasterizationScale=1.0 不够：`ShouldDetectMonitorScaleChanges` 默认 true，
                    // WebView2 会按显示器 DPI 把它改回 1.25 —— 实测系统 125% 时页面 CSS 视口变成
                    // 384x256（= 480x320 ÷ 1.25）、而 PNG 是 480x320，坐标与写死值对不上。
                    // SDK 文档原话：Apps that want to set their own rasterization scale should set
                    // this property to false to avoid the WebView2 updating the RasterizationScale.
                    m_Controller.ShouldDetectMonitorScaleChanges = false;
                    m_Controller.RasterizationScale = 1.0;
                    m_Controller.CoreWebView2.NavigationCompleted += OnNavigationCompleted;
                    LocateChildWindow();
                    ControllerReady = true;
                    m_Step = 3;
                    m_StepWatch.Restart();
                    if (Target.Length != 0)
                    {
                        m_Controller.CoreWebView2.Navigate(Target);
                    }
                    else
                    {
                        Fail("E_WEBVIEW_NAV_FAILED：控制器就绪时没有导航目标（调用方没先 Navigate）");
                    }
                    return;
                }
                if (m_Step == 3)
                {
                    if (m_NavigationFinished)
                    {
                        if (!m_NavigationOk)
                        {
                            Fail("E_WEBVIEW_NAV_FAILED：导航失败：" + m_NavigationError + "；目标 " + Target);
                            return;
                        }
                        NavigationDone = true;
                        m_Step = 4;
                        // 捕获时机 ①：导航完成立刻排一次抓窗（拿到第一张网页像素）。
                        m_CaptureCountdown = 0;
                        m_ScriptCountdown = 0;
                        return;
                    }
                    if (m_StepWatch.Elapsed > WaitLimit)
                    {
                        Fail("E_WEBVIEW_NAV_FAILED：导航超过 " + WaitLimit.TotalSeconds + " 秒未完成；目标 " + Target);
                    }
                    return;
                }
                PumpCapture(frame);
                PumpScript(frame);
                if (ChildHwnd == IntPtr.Zero)
                {
                    // 控制器就绪那一刻子窗可能还没建出来（异步）：每帧再找一次，找到就摆屏外。
                    LocateChildWindow();
                }
            }
            catch (Exception ex)
            {
                Fail("E_WEBVIEW_PUMP_FAILED：宿主状态机异常：" + Describe(ex));
            }
        }

        /// <summary>
        /// 下发（或改航）到新目标。首次调用在控制器就绪之前只是记下目标；之后调用立刻重新导航。
        /// 重新导航 = 新文档：点击计数与按钮色都回到测试页初值（红②/红③ 红态要用它重置）。
        /// </summary>
        internal void Navigate(string url)
        {
            Target = url ?? string.Empty;
            m_NavigationFinished = false;
            m_NavigationOk = false;
            if (m_Controller == null)
            {
                return;
            }
            if (m_Step == 4)
            {
                m_Step = 3;
                // 新文档没到之前 nav 读数必须掉回 0：用例靠 0 → 1 的跳变判"重新导航真的走完了一轮"。
                NavigationDone = false;
                m_StepWatch.Restart();
                m_CaptureCountdown = 0;
                m_ScriptCountdown = 0;
                m_Controller.CoreWebView2.Navigate(Target);
            }
        }

        /// <summary>事件触发的一次抓窗（导航完成 / 注入后）。正在抓的那一次还没回来时计一次 skip（不静默合并）。</summary>
        internal void RequestCapture()
        {
            if (m_Step != 4)
            {
                ++CaptureSkip;
                return;
            }
            if (m_CaptureTask != null)
            {
                ++CaptureSkip;
                return;
            }
            m_CaptureCountdown = 0;
        }

        /// <summary>事件触发的一次页面握手（点击注入后立刻重读计数）。</summary>
        internal void RequestScript()
        {
            if (m_Step != 4)
            {
                return;
            }
            if (m_ScriptTask != null)
            {
                return;
            }
            m_ScriptCountdown = 0;
        }

        // ---------------------------------------------------------------------------------------------
        // 捕获：CapturePreviewAsync(PNG) → PngDecoder → 上传 480x320 外部纹理
        // ---------------------------------------------------------------------------------------------

        private void PumpCapture(int frame)
        {
            if (m_Controller == null || !NavigationDone || m_Step != 4)
            {
                return;
            }
            if (m_CaptureTask != null)
            {
                if (!m_CaptureTask.IsCompleted)
                {
                    return;
                }
                bool ok = !m_CaptureTask.IsFaulted && !m_CaptureTask.IsCanceled;
                System.IO.MemoryStream stream = m_CaptureStream;
                m_CaptureStream = null;
                m_CaptureTask = null;
                if (ok && stream != null && stream.Length != 0)
                {
                    CompleteCapture(stream.ToArray(), frame);
                }
                else
                {
                    ++CaptureFail;
                    CaptureError = "E_WEBVIEW_CAPTURE_FAILED：CapturePreviewAsync 任务失败或内容为空";
                }
                m_CaptureCountdown = CaptureIntervalTicks;
                return;
            }
            if (m_CaptureCountdown > 0)
            {
                --m_CaptureCountdown;
                return;
            }
            try
            {
                var stream = new System.IO.MemoryStream();
                m_CaptureStream = stream;
                m_CaptureTask = m_Controller.CoreWebView2.CapturePreviewAsync(
                    CoreWebView2CapturePreviewImageFormat.Png, stream);
            }
            catch (Exception ex)
            {
                ++CaptureFail;
                CaptureError = "E_WEBVIEW_CAPTURE_FAILED：CapturePreviewAsync 调用失败：" + Describe(ex);
            }
        }

        /// <summary>解码 PNG → 记诊断像素 → 上传纹理。任何一步失败都记 fail（保留上一帧纹理，不静默）。</summary>
        private void CompleteCapture(byte[] png, int frame)
        {
            DecodedPng decoded;
            try
            {
                decoded = PngDecoder.Decode(png, "CapturePreviewAsync 的网页 PNG");
            }
            catch (Exception ex)
            {
                ++CaptureFail;
                CaptureError = "E_WEBVIEW_DECODE_FAILED：纯 C# PNG 解码失败：" + Describe(ex);
                return;
            }
            PngSize = decoded.Width + "x" + decoded.Height;
            PngCenter = PixelText(decoded, decoded.Width / 2, decoded.Height / 2);
            int buttonX = decoded.Width / 2;
            int buttonY = decoded.Height / 2;
            int pageWidth = PageWidth();
            int pageHeight = PageHeight();
            if (pageWidth > 0 && pageHeight > 0)
            {
                buttonX = (TestButtonLeft + TestButtonWidth / 2) * decoded.Width / pageWidth;
                buttonY = (TestButtonTop + TestButtonHeight / 2) * decoded.Height / pageHeight;
            }
            PngButton = PixelText(decoded, buttonX, buttonY);
            string error;
            if (!Upload(decoded, out error))
            {
                ++CaptureFail;
                CaptureError = error;
                return;
            }
            ++CaptureOk;
            LastCaptureFrame = frame;
        }

        private bool Upload(DecodedPng decoded, out string error)
        {
            error = string.Empty;
            if (decoded.Width <= 0 || decoded.Height <= 0 || decoded.Pixels == null ||
                decoded.Pixels.Length != decoded.Width * decoded.Height * 4)
            {
                error = "E_WEBVIEW_UPLOAD_FAILED：解码结果的尺寸/字节数不合法（" + decoded.Width + "x" +
                        decoded.Height + "、" + (decoded.Pixels == null ? 0 : decoded.Pixels.Length) + " 字节）";
                return false;
            }
            ScriptRenderBackend backend = Host.DockingRenderBackend();
            if (backend == null)
            {
                error = "E_WEBVIEW_UPLOAD_FAILED：渲染后端糖层取不到（CRenderBackend 表未绑定）";
                return false;
            }
            try
            {
                if (Texture == null || m_TextureWidth != decoded.Width || m_TextureHeight != decoded.Height)
                {
                    ReleaseTexture();
                    // 外部纹理要同时能：被 ImGui pass 采样（eSampled）、被上传写（eTransferDst）、
                    // 被测试按字节读回（eTransferSrc，与 docking 批同一口径）。
                    ETextureAccessType access = (ETextureAccessType)((byte)ETextureAccessType.eSampled |
                        (byte)ETextureAccessType.eTransferDst | (byte)ETextureAccessType.eTransferSrc);
                    var descriptor = new GPUTextureDescriptor
                    {
                        format = ETextureFormat.E_R8G8B8A8_UNORM,
                        textureType = ETextureType.e2D,
                        width = (uint)decoded.Width,
                        height = (uint)decoded.Height,
                        layers = 1u,
                        mipLevels = 1u,
                        samples = EMultiSampleCount.e1,
                    };
                    Texture = backend.Native.CreateGPUTexture(descriptor, access);
                    if (Texture == null)
                    {
                        error = "E_WEBVIEW_UPLOAD_FAILED：CreateGPUTexture 返回空：" + backend.GetLastError();
                        return false;
                    }
                    m_TextureWidth = decoded.Width;
                    m_TextureHeight = decoded.Height;
                }
                using (GPUGraph upload = GPUGraph.Create())
                {
                    if (upload == null)
                    {
                        error = "E_WEBVIEW_UPLOAD_FAILED：GPUGraph.Create 返回空：" + backend.GetLastError();
                        return false;
                    }
                    ImageHandle image = ImageHandle.FromGPUTexture(Texture);
                    ScriptUpload.ScheduleData(upload, image, decoded.Pixels);
                    upload.Finalize(image, ETextureAccessType.eSampled);
                    backend.Native.ExecuteGraph(upload);
                    backend.Native.WaitIdle();
                }
                TextureFrame = LastCaptureFrame;
                return true;
            }
            catch (Exception ex)
            {
                error = "E_WEBVIEW_UPLOAD_FAILED：上传纹理异常：" + Describe(ex);
                return false;
            }
        }

        // ---------------------------------------------------------------------------------------------
        // 页面握手：ExecuteScriptAsync 读按钮矩形 + 点击计数（独立 oracle，不靠像素猜，spec R3）
        // ---------------------------------------------------------------------------------------------

        // 返回 [按钮左, 上, 宽, 高, 点击计数, 页面宽, 页面高]，逗号分隔；按钮不存在（about:blank）时返回 "none"。
        internal const string HandshakeScript =
            "(function(){var b=document.getElementById('btn');" +
            "if(!b){return 'none';}" +
            "var r=b.getBoundingClientRect();" +
            "return [r.left,r.top,r.width,r.height,(window.__clicks||0),window.innerWidth,window.innerHeight].join(',');" +
            "})()";

        private void PumpScript(int frame)
        {
            if (m_Controller == null || !NavigationDone || m_Step != 4)
            {
                return;
            }
            if (m_ScriptTask != null)
            {
                if (!m_ScriptTask.IsCompleted)
                {
                    return;
                }
                Task<string> task = m_ScriptTask;
                m_ScriptTask = null;
                if (task.IsFaulted || task.IsCanceled)
                {
                    ScriptError = "E_WEBVIEW_SCRIPT_FAILED：ExecuteScriptAsync 任务失败：" + Describe(task.Exception);
                }
                else
                {
                    ApplyHandshake(task.Result);
                }
                ScriptFrame = frame;
                m_ScriptCountdown = ScriptIntervalTicks;
                return;
            }
            if (m_ScriptCountdown > 0)
            {
                --m_ScriptCountdown;
                return;
            }
            try
            {
                m_ScriptTask = m_Controller.CoreWebView2.ExecuteScriptAsync(HandshakeScript);
            }
            catch (Exception ex)
            {
                ScriptError = "E_WEBVIEW_SCRIPT_FAILED：ExecuteScriptAsync 调用失败：" + Describe(ex);
            }
        }

        private void ApplyHandshake(string json)
        {
            string text = UnwrapJsonString(json);
            if (text == "none" || text == "null" || text.Length == 0)
            {
                // about:blank 负控：页面没有按钮 —— 这不是错误，是把"没有测试页"记成可读值。
                ButtonRect = "none";
                ClickCount = "none";
                PageSize = "none";
                return;
            }
            string[] parts = text.Split(',');
            if (parts.Length != 7)
            {
                ScriptError = "E_WEBVIEW_SCRIPT_FAILED：握手返回值不是 7 段（" + text + "）";
                return;
            }
            ButtonRect = parts[0] + "," + parts[1] + "," + parts[2] + "," + parts[3];
            ClickCount = parts[4];
            PageSize = parts[5] + "x" + parts[6];
        }

        /// <summary>`ExecuteScriptAsync` 把结果再 JSON 编码一层（字符串结果变成带引号的串），这里剥一层。</summary>
        private static string UnwrapJsonString(string json)
        {
            if (string.IsNullOrEmpty(json))
            {
                return string.Empty;
            }
            string trimmed = json.Trim();
            if (trimmed.Length >= 2 && trimmed[0] == '"' && trimmed[trimmed.Length - 1] == '"')
            {
                var builder = new StringBuilder(trimmed.Length);
                for (int index = 1; index < trimmed.Length - 1; ++index)
                {
                    char value = trimmed[index];
                    if (value == '\\' && index + 1 < trimmed.Length - 1)
                    {
                        char next = trimmed[++index];
                        switch (next)
                        {
                            case 'n':
                                builder.Append('\n');
                                break;
                            case 'r':
                                builder.Append('\r');
                                break;
                            case 't':
                                builder.Append('\t');
                                break;
                            case '"':
                                builder.Append('"');
                                break;
                            case '\\':
                                builder.Append('\\');
                                break;
                            case 'u':
                                if (index + 4 < trimmed.Length)
                                {
                                    string hex = trimmed.Substring(index + 1, 4);
                                    if (int.TryParse(hex, System.Globalization.NumberStyles.HexNumber,
                                                     System.Globalization.CultureInfo.InvariantCulture, out int code))
                                    {
                                        builder.Append((char)code);
                                    }
                                    index += 4;
                                }
                                break;
                            default:
                                builder.Append(next);
                                break;
                        }
                        continue;
                    }
                    builder.Append(value);
                }
                return builder.ToString();
            }
            return trimmed;
        }

        internal int PageWidth()
        {
            string size = PageSize;
            int index = size.IndexOf('x');
            if (index <= 0)
            {
                return 0;
            }
            return int.TryParse(size.Substring(0, index), out int width) ? width : 0;
        }

        internal int PageHeight()
        {
            string size = PageSize;
            int index = size.IndexOf('x');
            if (index < 0 || index + 1 >= size.Length)
            {
                return 0;
            }
            return int.TryParse(size.Substring(index + 1), out int height) ? height : 0;
        }

        // ---------------------------------------------------------------------------------------------
        // 子窗定位（**只为把 WebView2 摆到屏外**，避免它盖在 ImGui 窗体上；输入不再走窗口消息）
        // ---------------------------------------------------------------------------------------------

        private delegate bool EnumChildProc(IntPtr hwnd, IntPtr lParam);

        [DllImport("user32.dll", SetLastError = true)]
        private static extern bool EnumChildWindows(IntPtr parent, EnumChildProc callback, IntPtr lParam);

        [DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        private static extern int GetClassNameW(IntPtr hwnd, StringBuilder name, int maxCount);

        [DllImport("user32.dll", SetLastError = true)]
        private static extern bool SetWindowPos(IntPtr hwnd, IntPtr insertAfter, int x, int y, int width, int height,
            uint flags);

        [DllImport("user32.dll", SetLastError = true)]
        private static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);

        // Win32 的 RECT 是 (left, top, right, bottom) —— 不是 (x, y, 宽, 高)。
        [StructLayout(LayoutKind.Sequential)]
        private struct RECT
        {
            internal int Left;
            internal int Top;
            internal int Right;
            internal int Bottom;
        }

        private const uint SWP_NOZORDER = 0x0004;
        private const uint SWP_NOACTIVATE = 0x0010;
        private const uint SWP_SHOWWINDOW = 0x0040;

        /// <summary>
        /// 找到 WebView2 的 Chromium 子窗并把它摆到屏外（保持 visible）。这一步只为**视觉隔离**
        /// （不让 WebView2 盖在 ImGui 窗上）与读数可核；输入走 CDP，不用这个句柄。
        /// 候选清单写进读数，找不到时读数里能看清有什么。
        /// </summary>
        private void LocateChildWindow()
        {
            var candidates = new List<KeyValuePair<string, IntPtr>>();
            try
            {
                EnumChildWindows(ParentHwnd, (hwnd, _) =>
                {
                    string className = ReadClassName(hwnd);
                    if (className.IndexOf("Chrome_", StringComparison.Ordinal) >= 0)
                    {
                        candidates.Add(new KeyValuePair<string, IntPtr>(className, hwnd));
                    }
                    return true;
                }, IntPtr.Zero);
            }
            catch (Exception ex)
            {
                ChildCandidates = "枚举失败：" + Describe(ex);
            }
            var names = new StringBuilder();
            for (int index = 0; index < candidates.Count; ++index)
            {
                if (index != 0)
                {
                    names.Append(' ');
                }
                names.Append(candidates[index].Key).Append('@').Append((long)candidates[index].Value);
            }
            ChildCandidates = candidates.Count == 0 ? "（没有 Chrome_ 子窗）" : names.ToString();
            // 选中目标：**控制器自己的直接子窗**（Chrome_WidgetWin_*，实测就是它）；
            // 没有它时退到任意 Chrome_ 子窗（例如 Chrome_RenderWidgetHostHWND），读数里记下类名 ——
            // 这个句柄只用于"摆到屏外"和读数，输入不再经过窗口消息。
            IntPtr chosen = IntPtr.Zero;
            string chosenClass = string.Empty;
            foreach (var candidate in candidates)
            {
                if (candidate.Key.StartsWith("Chrome_WidgetWin", StringComparison.Ordinal))
                {
                    chosen = candidate.Value;
                    chosenClass = candidate.Key;
                    break;
                }
            }
            if (chosen == IntPtr.Zero && candidates.Count != 0)
            {
                chosen = candidates[0].Value;
                chosenClass = candidates[0].Key;
            }
            ChildHwnd = chosen;
            ChildClass = chosenClass;
            if (ChildHwnd == IntPtr.Zero)
            {
                return;
            }
            bool moved = SetWindowPos(ChildHwnd, IntPtr.Zero, OffscreenX, OffscreenY, WebViewWidth, WebViewHeight,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            if (!moved)
            {
                InputError = "E_WEBVIEW_SETPOS_FAILED：SetWindowPos 失败（GetLastError=" +
                             Marshal.GetLastWin32Error() + "）";
                return;
            }
            if (GetWindowRect(ChildHwnd, out RECT rect))
            {
                ChildRect = rect.Left + "," + rect.Top + "," + (rect.Right - rect.Left) + "," +
                            (rect.Bottom - rect.Top);
            }
        }

        private static string ReadClassName(IntPtr hwnd)
        {
            var buffer = new StringBuilder(256);
            int length = GetClassNameW(hwnd, buffer, buffer.Capacity);
            return length <= 0 ? string.Empty : buffer.ToString(0, length);
        }

        // ---------------------------------------------------------------------------------------------
        // 输入注入：CDP `Input.dispatchMouseEvent`（Puppeteer 同款官方自动化通道）
        //
        // **为什么不是 PostMessage**（本 change 的 U1' 实测结论）：把合成 WM_MOUSEMOVE /
        // WM_LBUTTONDOWN / WM_LBUTTONUP PostMessage 到 WebView2 子窗 `Chrome_WidgetWin_0` 后，
        // 坐标已确认落在按钮中心、forward_down/up 都发成功，页面点击计数仍是 0 —— Chromium 的输入
        // 管线走浏览器侧注入（CDP），不读窗口消息队列里的合成消息（SendMessage 同病）。
        // 证据见 `openspec/changes/imgui-webview-spike/evidence/3.1-U1-*.txt`。
        //
        // 坐标：CSS px（`ShouldDetectMonitorScaleChanges=false` + `RasterizationScale=1.0` 后
        // CSS 视口 = 物理 480x320，页面里量到的 20,20,120,60 直接可用）。
        // ---------------------------------------------------------------------------------------------

        internal bool DispatchMouseMove(int pageX, int pageY, bool leftDown)
        {
            return DispatchMouse("mouseMoved", pageX, pageY, null, leftDown ? 1 : 0, 0, 0);
        }

        internal bool DispatchMousePressed(int pageX, int pageY)
        {
            return DispatchMouse("mousePressed", pageX, pageY, "left", 1, 1, 0);
        }

        internal bool DispatchMouseReleased(int pageX, int pageY)
        {
            return DispatchMouse("mouseReleased", pageX, pageY, "left", 0, 1, 0);
        }

        internal bool DispatchMouseWheel(int pageX, int pageY, int delta)
        {
            // CDP 的 deltaY 正负与页面滚动方向一致（正 = 向下滚）。
            return DispatchMouse("mouseWheel", pageX, pageY, null, 0, 0, delta);
        }

        internal const string CdpMethod = "Input.dispatchMouseEvent";

        private bool DispatchMouse(string type, int pageX, int pageY, string button, int buttons, int clickCount,
            int wheelDelta)
        {
            if (m_Controller == null || m_Step != 4)
            {
                InputError = "E_WEBVIEW_INPUT_FAILED：控制器未就绪时收到鼠标注入请求（" + type + "）";
                return false;
            }
            var json = new StringBuilder(160);
            json.Append("{\"type\":\"").Append(type).Append("\",\"x\":").Append(pageX)
                .Append(",\"y\":").Append(pageY)
                .Append(",\"buttons\":").Append(buttons);
            if (button != null)
            {
                json.Append(",\"button\":\"").Append(button).Append('"');
            }
            if (clickCount != 0)
            {
                json.Append(",\"clickCount\":").Append(clickCount);
            }
            if (type == "mouseWheel")
            {
                json.Append(",\"deltaX\":0,\"deltaY\":").Append(wheelDelta);
            }
            json.Append('}');
            try
            {
                Task<string> task = m_Controller.CoreWebView2.CallDevToolsProtocolMethodAsync(CdpMethod, json.ToString());
                // 异步结果在下一帧/回调里看：失败写 InputError（读数可见），不静默。
                TrackInputTask(task);
                return true;
            }
            catch (Exception ex)
            {
                InputError = "E_WEBVIEW_INPUT_FAILED：CDP " + CdpMethod + " 调用失败：" + Describe(ex);
                return false;
            }
        }

        private void TrackInputTask(Task<string> task)
        {
            task.ContinueWith(completed =>
            {
                if (!completed.IsFaulted && !completed.IsCanceled)
                {
                    return;
                }
                try
                {
                    InputError = "E_WEBVIEW_INPUT_FAILED：CDP " + CdpMethod + " 任务失败：" +
                                 Describe(completed.Exception);
                }
                catch (Exception)
                {
                    // 回调用途只是记录失败原因；记录本身再出错不覆盖别的东西。
                }
            }, TaskContinuationOptions.ExecuteSynchronously);
        }

        // ---------------------------------------------------------------------------------------------
        // 关闭 / 释放
        // ---------------------------------------------------------------------------------------------

        /// <summary>关闭控制器（必须在创建它的主线程调用）。读数据目录的残留情况（design D1 的 UDF 残留检查）。</summary>
        internal string Shutdown(string dataFolder)
        {
            string cleanup = "-";
            try
            {
                if (m_Controller != null)
                {
                    m_Controller.Close();
                    m_Controller = null;
                }
            }
            catch (Exception ex)
            {
                cleanup = "E_WEBVIEW_CLOSE_FAILED：" + Describe(ex);
            }
            m_Step = 0;
            ReleaseTexture();
            if (dataFolder != null && dataFolder.Length != 0)
            {
                cleanup = TryDeleteFolder(dataFolder);
            }
            return cleanup;
        }

        /// <summary>
        /// 尽力删除 spike 专用的 WebView2 数据目录；返回可读结果（removed / partial:剩余文件数 / 失败原因）。
        /// Edge 子进程可能还没退出（锁着文件），所以这里只报结果，不把"删不干净"当成致命错误。
        /// </summary>
        private static string TryDeleteFolder(string path)
        {
            try
            {
                if (!System.IO.Directory.Exists(path))
                {
                    return "absent";
                }
                System.IO.Directory.Delete(path, true);
                return "removed";
            }
            catch (Exception ex)
            {
                int leftover = CountFiles(path);
                return "partial:" + leftover + "（" + Describe(ex) + "）";
            }
        }

        private static int CountFiles(string path)
        {
            try
            {
                return System.IO.Directory.Exists(path)
                    ? System.IO.Directory.GetFiles(path, "*", System.IO.SearchOption.AllDirectories).Length
                    : 0;
            }
            catch (Exception)
            {
                return -1;
            }
        }

        internal void ReleaseTexture()
        {
            if (Texture != null)
            {
                try
                {
                    Texture.Dispose();
                }
                catch (Exception)
                {
                    // 关闭路径的异常不覆盖已经记录的失败原因。
                }
                Texture = null;
            }
            m_TextureWidth = 0;
            m_TextureHeight = 0;
        }

        private void OnNavigationCompleted(object sender, CoreWebView2NavigationCompletedEventArgs args)
        {
            m_NavigationFinished = true;
            m_NavigationOk = args.IsSuccess;
            if (!m_NavigationOk)
            {
                m_NavigationError = args.WebErrorStatus + "（HttpStatus=" + args.HttpStatusCode + "）";
            }
        }

        private void Fail(string reason)
        {
            if (Error.Length == 0)
            {
                Error = reason;
            }
        }

        private static string PixelText(DecodedPng png, int x, int y)
        {
            if (x < 0 || y < 0 || x >= png.Width || y >= png.Height ||
                png.Pixels == null || png.Pixels.Length < png.Width * png.Height * 4)
            {
                return "-";
            }
            int index = (y * png.Width + x) * 4;
            return png.Pixels[index] + "," + png.Pixels[index + 1] + "," + png.Pixels[index + 2] + "," +
                   png.Pixels[index + 3];
        }

        private static string Describe(Exception exception)
        {
            if (exception == null)
            {
                return "未知异常";
            }
            Exception baseError = exception is AggregateException aggregate
                ? aggregate.GetBaseException()
                : exception;
            return baseError.GetType().Name + ":" + baseError.Message;
        }
    }
}
