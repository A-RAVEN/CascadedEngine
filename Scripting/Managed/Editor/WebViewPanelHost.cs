// imgui-asset-browser 1.2 / design D2：**通用 WebView 面板宿主**（从 `WebViewSpikeHost` 提炼）。
//
// 分工（design D2 的「传输与面板配置分离」）：
//   * **传输层**（本类，与面板无关）：离屏子窗 + DPI 钉死（ShouldDetectMonitorScaleChanges=false 且
//     RasterizationScale=1.0）+ sRGB 色彩钉死 + CapturePreview 像素桥（PNG 解码 → 外部 GPU 纹理）+
//     CDP 鼠标输入（`Input.dispatchMouseEvent`）+ 导航状态机（**4xx/5xx 一律失败**）；
//   * **每面板配置**（`WebViewPanelConfig`）：URL/尺寸/UDF 目录名/门控前缀（读数键与错误码）/
//     页面握手脚本/oracle 解析/解码后采样/读数 writer。
//
// 从 spike 宿主提炼时**不改传输行为**：等待上限仍是 40 秒、捕获仍每 30 帧一轮、输入仍走 CDP
//（PostMessage 合成鼠标消息对 WebView2 无效，见 `imgui-webview-spike/evidence/3.1-U1-*.txt`）、
// 子窗仍摆在屏外（保持 visible，只挪出父窗客户区，避免截图拍到「OS 叠上来的网页像素」）。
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
    /// <summary>
    /// 一个 WebView 面板的配置（design D2：URL/尺寸/UDF/门控前缀/握手脚本/oracle 解析/读数 writer）。
    /// 传输层只读这些字段，不认识任何具体页面。
    /// </summary>
    internal sealed class WebViewPanelConfig
    {
        /// <summary>首次导航目标（`Navigate` 可改航）。</summary>
        internal string Url = string.Empty;

        /// <summary>WebView2 控制器与子窗尺寸（设计写死 480x320；两个面板当前同尺寸）。</summary>
        internal int Width = 480;
        internal int Height = 320;

        /// <summary>统一临时根（`CascadedTemp.Root`）下的用户数据目录名（面板之间必须互不相同，避免抢锁）。</summary>
        internal string DataFolderName = string.Empty;

        /// <summary>读数键前缀（spike = `webview`，资产浏览器 = `asset`）。</summary>
        internal string ReadingPrefix = "webview";

        /// <summary>错误码前缀（spike = `E_WEBVIEW`，资产浏览器 = `E_ASSETBROWSER`）。</summary>
        internal string ErrorPrefix = "E_WEBVIEW";

        /// <summary>页面握手脚本（`ExecuteScriptAsync` 的源码）。空串 = 不跑握手。</summary>
        internal string HandshakeScript = string.Empty;

        /// <summary>
        /// oracle 解析：参数是剥离 JSON 外层引号后的握手返回文本；由面板把页面真值写进自己的读数
        /// （页面尺寸经 `host.SetPageSize` 回填，供 CSS↔ImGui 坐标换算）。返回 false = 解析失败。
        /// </summary>
        internal Func<string, WebViewPanelHost, bool> ApplyHandshake;

        /// <summary>
        /// 解码后采样（可选）：面板可以在 PNG 解出来的像素上取自己的诊断点（spike 的按钮中心）。
        /// 不设时 `PngSample` 保持 `-`。
        /// </summary>
        internal Action<WebViewPanelHost, DecodedPng> SampleDecodedPng;

        /// <summary>采样读数的键名后缀（`{prefix}_png_button`，spike 稳定键集写死）。</summary>
        internal string SampleReadingKey = "png_sample";

        /// <summary>读数 writer（可选）：由面板追加自己的读数键（宿主先写通用键再调它）。</summary>
        internal Action<StringBuilder, WebViewPanelHost> AppendReadings = (block, host) => { };
    }

    /// <summary>
    /// 窗口模式 WebView2 宿主（挂**主窗** HWND）+ CapturePreview 像素桥 + CDP 输入。
    /// 生命周期：主线程 `Start` → 每帧 `Pump`（推进环境/控制器/导航/捕获/握手）→ 关闭 `Shutdown`。
    /// </summary>
    internal sealed class WebViewPanelHost
    {
        // 屏外位置（design D1「如 x=10000」）：子窗保持 visible，只把它挪出父窗客户区。
        private const int OffscreenX = 10000;
        private const int OffscreenY = 10000;

        // 等待上限（spec R1 写死 40 秒）：环境 / 控制器 / 导航各自从这个时钟算；超时写可读错误。
        private static readonly TimeSpan WaitLimit = TimeSpan.FromSeconds(40);

        private readonly WebViewPanelConfig m_Config;

        internal WebViewPanelHost(WebViewPanelConfig config)
        {
            m_Config = config ?? throw new ArgumentNullException(nameof(config));
        }

        internal WebViewPanelConfig Config => m_Config;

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
        /// <summary>控制器已 Close（关停落点可核：editor-imgui-shell 3.1 的「控制器 Close」读数）。</summary>
        internal bool Closed;
        /// <summary>错误：**错误码 + 说明**（spec R1：运行时缺失/控制器创建失败 MUST 显式报错点名原因）。</summary>
        internal string Error = string.Empty;
        /// <summary>当前（或最近一次）导航目标。</summary>
        internal string Target = string.Empty;
        /// <summary>最近一次导航的 HTTP 状态码（0 = 非 HTTP，例如 data: URL）。</summary>
        internal int NavigationHttpStatus;

        // 最近一次 PNG 解码的读数。
        internal string PngSize = "-";
        internal string PageSize = "-";
        internal string PngCenter = "-";
        /// <summary>面板自定义采样点像素（spike 的按钮中心；未配置时为 `-`）。</summary>
        internal string PngSample = "-";

        // 捕获计数（spec R2：capture ok/fail/skip + 最后捕获帧号）。
        internal int CaptureOk;
        internal int CaptureFail;
        internal int CaptureSkip;
        internal int LastCaptureFrame;
        // editor-imgui-shell 3.1 / design D5：捕获任务的**起始帧**与**输入触发的补捕起始帧**。
        // 面板帧号 = 调用方传给 `Pump` 的帧号（资产探针用自己 Tick 计数）。补捕帧号 − 输入帧号 ≤ 1 可核。
        internal int LastCaptureStartFrame;
        internal int InputCaptureStartFrame;
        internal string CaptureError = string.Empty;
        internal int CaptureIntervalTicks = 30;
        // editor-imgui-shell 3.1：点击补捕判据需要「当前有没有在飞的捕获」与「距下一次周期捕获还有几帧」
        //（在飞时 RequestCapture 按既有语义计 skip，补捕帧号就不是这次输入的）。
        internal bool CaptureInFlight => m_CaptureTask != null;
        internal int CaptureCountdown => m_CaptureCountdown;
        // 事件触发捕获的请求帧（-1 = 没有待处理的补捕请求）；PumpCapture 真正发起任务时消费它。
        private int m_RequestedCaptureFrame = -1;

        // ExecuteScriptAsync 页面握手（独立 oracle，spec R3）。
        internal int ScriptFrame;
        internal string ScriptError = string.Empty;
        internal int ScriptIntervalTicks = 30;

        // 输入注入的错误（注入次数由面板自己记）。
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

        /// <summary>错误码组装：面板前缀 + 传输层名字（spike 保持既有 `E_WEBVIEW_*` 逐字不变）。</summary>
        private string Code(string name)
        {
            return m_Config.ErrorPrefix + "_" + name;
        }

        /// <summary>启动环境创建（主线程调用）。失败返回 false 并给错误码+原因。</summary>
        internal bool Start(IntPtr parentHwnd, string dataFolder, out string error)
        {
            error = string.Empty;
            ParentHwnd = parentHwnd;
            if (ParentHwnd == IntPtr.Zero)
            {
                error = Code("PARENT_HWND") + "：主窗 HWND 为空，无法挂窗口模式 WebView2 控制器";
                return false;
            }
            try
            {
                m_StepWatch = Stopwatch.StartNew();
                // 配置里的 URL 就是默认导航目标（探针仍可 `Navigate` 改航/重载；这里保证「配置项真的驱动导航」，
                // 不会出现配了 URL 却要靠调用方另外再调一次才生效）。
                if (!string.IsNullOrEmpty(m_Config.Url))
                {
                    Target = m_Config.Url;
                }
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
                error = Code("ENV_FAILED") + "：WebView2 环境创建调用失败（运行时可能未安装）：" + Describe(ex);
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
                        Fail(Code("ENV_FAILED") + "：WebView2 环境任务为空");
                        return;
                    }
                    if (m_EnvironmentTask.IsFaulted)
                    {
                        Fail(Code("ENV_FAILED") + "：WebView2 环境创建失败（运行时可能未安装）：" +
                             Describe(m_EnvironmentTask.Exception));
                        return;
                    }
                    if (!m_EnvironmentTask.IsCompleted)
                    {
                        if (m_StepWatch.Elapsed > WaitLimit)
                        {
                            Fail(Code("ENV_FAILED") + "：WebView2 环境创建超过 " + WaitLimit.TotalSeconds + " 秒未完成");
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
                        Fail(Code("CONTROLLER_FAILED") + "：WebView2 控制器任务为空");
                        return;
                    }
                    if (m_ControllerTask.IsFaulted)
                    {
                        Fail(Code("CONTROLLER_FAILED") + "：WebView2 控制器创建失败：" +
                             Describe(m_ControllerTask.Exception));
                        return;
                    }
                    if (!m_ControllerTask.IsCompleted)
                    {
                        if (m_StepWatch.Elapsed > WaitLimit)
                        {
                            Fail(Code("CONTROLLER_FAILED") + "：WebView2 控制器创建超过 " +
                                 WaitLimit.TotalSeconds + " 秒未完成");
                        }
                        return;
                    }
                    m_Controller = m_ControllerTask.Result;
                    // 面板尺寸（design D1：本批不做 resize，跟随 ImGui 窗 resize 后置）。
                    m_Controller.Bounds = new System.Drawing.Rectangle(0, 0, m_Config.Width, m_Config.Height);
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
                        Fail(Code("NAV_FAILED") + "：控制器就绪时没有导航目标（调用方没先 Navigate）");
                    }
                    return;
                }
                if (m_Step == 3)
                {
                    if (m_NavigationFinished)
                    {
                        if (!m_NavigationOk)
                        {
                            Fail(Code("NAV_FAILED") + "：导航失败：" + m_NavigationError + "；目标 " + Target);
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
                        Fail(Code("NAV_FAILED") + "：导航超过 " + WaitLimit.TotalSeconds + " 秒未完成；目标 " + Target);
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
                Fail(Code("PUMP_FAILED") + "：宿主状态机异常：" + Describe(ex));
            }
        }

        /// <summary>
        /// 下发（或改航）到新目标。首次调用在控制器就绪之前只是记下目标；之后调用立刻重新导航。
        /// 重新导航 = 新文档（面板的红态重置靠它）。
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

        /// <summary>
        /// 事件触发的一次抓窗（导航完成 / 注入后）。正在抓的那一次还没回来时计一次 skip（不静默合并）。
        /// `requestFrame` 是事件发生时的面板帧号：下一次真正**发起**捕获任务时把它记进
        /// `InputCaptureStartFrame`（editor-imgui-shell 3.1 的「补捕帧号 − 输入帧号 ≤ 1」判据）。
        /// </summary>
        internal void RequestCapture(int requestFrame = -1)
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
            if (requestFrame >= 0)
            {
                m_RequestedCaptureFrame = requestFrame;
            }
        }

        /// <summary>事件触发的一次页面握手（点击注入后立刻重读页面真值）。</summary>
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

        /// <summary>
        /// 面板尺寸跟随 ImGui 内容区（imgui-asset-browser 2.1 / 4.2）：`SceneView` 是**拉伸绘制**，
        /// 纹理尺寸 = 内容区尺寸才是 1:1（否则 480x320 的网页被压进 458x229 会糊、文字叠在一起）。
        /// 只改控制器 Bounds 与屏外子窗尺寸，页面随之重排；下一次 CapturePreview 得到新尺寸 PNG，
        /// 上传时按 PNG 尺寸重建纹理。控制器未就绪时只更新配置（创建时用新尺寸）。
        /// </summary>
        internal void Resize(int width, int height)
        {
            if (width < 1 || height < 1)
            {
                return;
            }
            if (width == m_Config.Width && height == m_Config.Height)
            {
                return;
            }
            m_Config.Width = width;
            m_Config.Height = height;
            if (m_Controller == null)
            {
                return;
            }
            try
            {
                m_Controller.Bounds = new System.Drawing.Rectangle(0, 0, width, height);
                if (ChildHwnd != IntPtr.Zero)
                {
                    SetWindowPos(ChildHwnd, IntPtr.Zero, OffscreenX, OffscreenY, width, height,
                        SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                }
                // 旧尺寸的抓窗作废：下一帧重新抓一张新尺寸的（纹理上传会按新 PNG 尺寸重建）。
                m_CaptureCountdown = 0;
            }
            catch (Exception ex)
            {
                // 尺寸同步失败不致命（继续用旧尺寸显示）；记可读错误，不阻断 Pump。
                InputError = Code("RESIZE_FAILED") + "：控制器尺寸同步失败：" + Describe(ex);
            }
        }

        // ---------------------------------------------------------------------------------------------
        // 捕获：CapturePreviewAsync(PNG) → PngDecoder → 上传外部纹理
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
                    CaptureError = Code("CAPTURE_FAILED") + "：CapturePreviewAsync 任务失败或内容为空";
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
                // 起始帧（3.1）：捕获计数按「完成帧 − 完成帧」算间隔时用它才是发起时刻；
                // 输入触发的补捕额外消费 `m_RequestedCaptureFrame`，写 `InputCaptureStartFrame`。
                LastCaptureStartFrame = frame;
                if (m_RequestedCaptureFrame >= 0)
                {
                    InputCaptureStartFrame = frame;
                    m_RequestedCaptureFrame = -1;
                }
                m_CaptureTask = m_Controller.CoreWebView2.CapturePreviewAsync(
                    CoreWebView2CapturePreviewImageFormat.Png, stream);
            }
            catch (Exception ex)
            {
                ++CaptureFail;
                CaptureError = Code("CAPTURE_FAILED") + "：CapturePreviewAsync 调用失败：" + Describe(ex);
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
                CaptureError = Code("DECODE_FAILED") + "：纯 C# PNG 解码失败：" + Describe(ex);
                return;
            }
            PngSize = decoded.Width + "x" + decoded.Height;
            PngCenter = PixelText(decoded, decoded.Width / 2, decoded.Height / 2);
            // 面板自定义采样（spike 的按钮中心；资产浏览器不配 → PngSample 保持 `-`）。
            m_Config.SampleDecodedPng?.Invoke(this, decoded);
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
                error = Code("UPLOAD_FAILED") + "：解码结果的尺寸/字节数不合法（" + decoded.Width + "x" +
                        decoded.Height + "、" + (decoded.Pixels == null ? 0 : decoded.Pixels.Length) + " 字节）";
                return false;
            }
            ScriptRenderBackend backend = Host.DockingRenderBackend();
            if (backend == null)
            {
                error = Code("UPLOAD_FAILED") + "：渲染后端糖层取不到（CRenderBackend 表未绑定）";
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
                        error = Code("UPLOAD_FAILED") + "：CreateGPUTexture 返回空：" + backend.GetLastError();
                        return false;
                    }
                    m_TextureWidth = decoded.Width;
                    m_TextureHeight = decoded.Height;
                }
                using (GPUGraph upload = GPUGraph.Create())
                {
                    if (upload == null)
                    {
                        error = Code("UPLOAD_FAILED") + "：GPUGraph.Create 返回空：" + backend.GetLastError();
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
                error = Code("UPLOAD_FAILED") + "：上传纹理异常：" + Describe(ex);
                return false;
            }
        }

        // ---------------------------------------------------------------------------------------------
        // 页面握手：ExecuteScriptAsync 跑配置给的脚本（独立 oracle，不靠像素猜，spec R3）
        // ---------------------------------------------------------------------------------------------

        private void PumpScript(int frame)
        {
            if (m_Controller == null || !NavigationDone || m_Step != 4)
            {
                return;
            }
            if (m_Config.HandshakeScript.Length == 0)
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
                    ScriptError = Code("SCRIPT_FAILED") + "：ExecuteScriptAsync 任务失败：" + Describe(task.Exception);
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
                m_ScriptTask = m_Controller.CoreWebView2.ExecuteScriptAsync(m_Config.HandshakeScript);
            }
            catch (Exception ex)
            {
                ScriptError = Code("SCRIPT_FAILED") + "：ExecuteScriptAsync 调用失败：" + Describe(ex);
            }
        }

        private void ApplyHandshake(string json)
        {
            string text = UnwrapJsonString(json);
            if (m_Config.ApplyHandshake == null)
            {
                return;
            }
            if (!m_Config.ApplyHandshake(text, this))
            {
                ScriptError = Code("SCRIPT_FAILED") + "：oracle 解析失败（返回值 " +
                                   (text.Length == 0 ? "（空）" : text) + "）";
            }
        }

        /// <summary>页面尺寸（CSS px）：由面板的 oracle 解析经 `SetPageSize` 回填，换算 CSS↔ImGui 坐标用。</summary>
        internal void SetPageSize(int width, int height)
        {
            PageSize = width + "x" + height;
        }

        /// <summary>`ExecuteScriptAsync` 把结果再 JSON 编码一层（字符串结果变成带引号的串），这里剥一层。</summary>
        internal static string UnwrapJsonString(string json)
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
        // 子窗定位（**只为把 WebView2 摆到屏外**，避免它盖在 ImGui 窗体上；输入走 CDP 不走窗口消息）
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
            bool moved = SetWindowPos(ChildHwnd, IntPtr.Zero, OffscreenX, OffscreenY, m_Config.Width,
                m_Config.Height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            if (!moved)
            {
                InputError = Code("SETPOS_FAILED") + "：SetWindowPos 失败（GetLastError=" +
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
        // **为什么不是 PostMessage**（imgui-webview-spike 的 U1' 实测结论）：把合成 WM_MOUSEMOVE /
        // WM_LBUTTONDOWN / WM_LBUTTONUP PostMessage 到 WebView2 子窗 `Chrome_WidgetWin_0` 后，
        // 坐标已确认落在按钮中心、forward_down/up 都发成功，页面点击计数仍是 0 —— Chromium 的输入
        // 管线走浏览器侧注入（CDP），不读窗口消息队列里的合成消息（SendMessage 同病）。
        // 证据见 `openspec/changes/archive/.../imgui-webview-spike/evidence/3.1-U1-*.txt`。
        //
        // 坐标：CSS px（`ShouldDetectMonitorScaleChanges=false` + `RasterizationScale=1.0` 后
        // CSS 视口 = 物理 480x320，页面里量到的坐标直接可用）。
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
                InputError = Code("INPUT_FAILED") + "：控制器未就绪时收到鼠标注入请求（" + type + "）";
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
                InputError = Code("INPUT_FAILED") + "：CDP " + CdpMethod + " 调用失败：" + Describe(ex);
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
                    InputError = Code("INPUT_FAILED") + "：CDP " + CdpMethod + " 任务失败：" +
                                 Describe(completed.Exception);
                }
                catch (Exception)
                {
                    // 回调用途只是记录失败原因；记录本身再出错不覆盖别的东西。
                }
            }, TaskContinuationOptions.ExecuteSynchronously);
        }

        // ---------------------------------------------------------------------------------------------
        // 读数（传输层通用键；面板配置可以追加自己的键）
        // ---------------------------------------------------------------------------------------------

        /// <summary>把本宿主的通用读数写进读数块（键前缀 = 面板配置；面板再追加自己的键）。</summary>
        internal void WriteReadings(StringBuilder block)
        {
            string p = m_Config.ReadingPrefix;
            Append(block, p + "_controller", ControllerReady ? 1 : 0);
            Append(block, p + "_closed", Closed ? 1 : 0);
            Append(block, p + "_nav", NavigationDone ? 1 : 0);
            Append(block, p + "_url", Target.Length != 0 ? Target : "-");
            Append(block, p + "_host_hwnd", (long)ParentHwnd);
            Append(block, p + "_child_hwnd", (long)ChildHwnd);
            Append(block, p + "_child_class", ChildClass.Length == 0 ? "-" : ChildClass);
            Append(block, p + "_child_candidates", ChildCandidates.Length == 0 ? "-" : ChildCandidates);
            Append(block, p + "_child_rect", ChildRect.Length == 0 ? "-" : ChildRect);
            Append(block, p + "_host_error", Error.Length == 0 ? "-" : Error);
            Append(block, p + "_png_size", PngSize);
            Append(block, p + "_page_size", PageSize);
            Append(block, p + "_png_center", PngCenter);
            Append(block, p + "_" + m_Config.SampleReadingKey, PngSample);
            Append(block, p + "_capture_ok", CaptureOk);
            Append(block, p + "_capture_fail", CaptureFail);
            Append(block, p + "_capture_skip", CaptureSkip);
            Append(block, p + "_capture_frame", LastCaptureFrame);
            Append(block, p + "_capture_start_frame", LastCaptureStartFrame);
            Append(block, p + "_input_capture_start_frame", InputCaptureStartFrame);
            Append(block, p + "_capture_interval", CaptureIntervalTicks);
            Append(block, p + "_capture_inflight", CaptureInFlight ? 1 : 0);
            Append(block, p + "_capture_countdown", CaptureCountdown);
            Append(block, p + "_capture_error", CaptureError.Length == 0 ? "-" : CaptureError);
            Append(block, p + "_script_frame", ScriptFrame);
            Append(block, p + "_script_error", ScriptError.Length == 0 ? "-" : ScriptError);
            Append(block, p + "_input_error", InputError.Length == 0 ? "-" : InputError);
            m_Config.AppendReadings?.Invoke(block, this);
        }

        private static void Append(StringBuilder block, string key, object value)
        {
            block.Append(key).Append('=')
                .Append(Convert.ToString(value, System.Globalization.CultureInfo.InvariantCulture))
                .Append('\n');
        }

        /// <summary>取一点像素的可读文本（越界返回 `-`）。</summary>
        internal static string PixelText(DecodedPng png, int x, int y)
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

        // ---------------------------------------------------------------------------------------------
        // 关闭 / 释放
        // ---------------------------------------------------------------------------------------------

        /// <summary>关闭控制器（必须在创建它的主线程调用）。读数据目录的残留情况（design D1 的 UDF 残留检查）。</summary>
        internal string Shutdown(string dataFolder)
        {
            string cleanup = "-";
            Closed = true;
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
                cleanup = Code("CLOSE_FAILED") + "：" + Describe(ex);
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
        /// 尽力删除面板专用的 WebView2 数据目录；返回可读结果（removed / partial:剩余文件数 / 失败原因）。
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
            NavigationHttpStatus = args.HttpStatusCode;
            // imgui-asset-browser 1.2 / design D2：**4xx/5xx 一律当失败**（对齐既有壳对 4xx 失败的口径，
            // 并修「503 错误页被当成功」——WebView2 对 503 错误页本身会回 IsSuccess=true，只判 IsSuccess
            // 会把它当成功继续，红①「无服务/错误页」就判不出来）。data: URL 的 HttpStatusCode=0，不受影响。
            bool httpFailure = args.HttpStatusCode >= 400 && args.HttpStatusCode <= 599;
            m_NavigationOk = args.IsSuccess && !httpFailure;
            if (!m_NavigationOk)
            {
                m_NavigationError = args.WebErrorStatus + "（HttpStatus=" + args.HttpStatusCode + "）";
                if (httpFailure)
                {
                    m_NavigationError += "：HTTP " + args.HttpStatusCode + " 视为导航失败（4xx/5xx 一律失败）";
                }
            }
        }

        private void Fail(string reason)
        {
            if (Error.Length == 0)
            {
                Error = reason;
            }
        }

        internal static string Describe(Exception exception)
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
