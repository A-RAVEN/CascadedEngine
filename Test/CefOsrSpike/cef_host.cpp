#include "cef_host.h"

#include "frame_consumer.h"

#include <include/cef_command_line.h>
#include <include/cef_version.h>

#include <cstdio>

namespace cef_spike {

namespace {

CefString ToCefString(const std::wstring& text) {
    return CefString(text);
}

CefString ToCefString(const std::string& text) {
    return CefString(text);
}

}  // namespace

CefHost::CefHost(const Config& config, FrameConsumer& consumer) : config_(config), consumer_(consumer) {}

bool CefHost::Initialize(std::string& error) {
    if (initialized_) {
        return true;
    }

    CefMainArgs mainArgs(GetModuleHandleW(nullptr));
    CefSettings settings;
    settings.no_sandbox = true;
    settings.windowless_rendering_enabled = true;
    settings.multi_threaded_message_loop = false;
    settings.external_message_pump = false;
    settings.command_line_args_disabled = false;
    settings.persist_session_cookies = false;
    settings.log_severity = LOGSEVERITY_INFO;
    settings.background_color = CefColorSetARGB(255, 0, 0, 255);

    // CEF 158 的 resource bundle 实际按模块目录（libcef.dll 所在目录）找 *.pak；把
    // resources_dir_path 指到根目录，stage 脚本也把 pak 复制到根（见 stage-cef-runtime.ps1）。
    const std::wstring resourcesDir = config_.cefRoot;
    const std::wstring localesDir = JoinPath(config_.cefRoot, L"locales");
    const std::wstring cacheDir = JoinPath(config_.cefRoot, L"cache");
    const std::wstring logFile = JoinPath(config_.cefRoot, L"cef.log");
    // CefString::FromString(std::string) 默认不拷贝，指针指向传入缓冲区；这里用局部 std::string
    // 保活到 CefInitialize 返回（CEF 内部会复制 settings 里的字符串）。
    const std::string resourcesText = WideToUtf8(resourcesDir);
    const std::string localesText = WideToUtf8(localesDir);
    const std::string cacheText = WideToUtf8(cacheDir);
    const std::string logText = WideToUtf8(logFile);
    CefString(&settings.resources_dir_path).FromString(resourcesText);
    CefString(&settings.locales_dir_path).FromString(localesText);
    CefString(&settings.root_cache_path).FromString(cacheText);
    CefString(&settings.log_file).FromString(logText);
    CefString(&settings.locale).FromString("zh-CN");
    CefString(&settings.accept_language_list).FromString("zh-CN,zh,en-US,en");

    if (!EnsureDirectory(cacheDir)) {
        error = "无法创建 CEF 首启缓存目录：" + WideToUtf8(cacheDir);
        return false;
    }
    Log("[CEF] 版本=%d.%d.%d（CEF_VERSION_MAJOR/MINOR/PATCH）", CEF_VERSION_MAJOR, CEF_VERSION_MINOR,
        CEF_VERSION_PATCH);
    Log("[CEF] resources_dir_path=%s", WideToUtf8(resourcesDir).c_str());
    Log("[CEF] locales_dir_path=%s", WideToUtf8(localesDir).c_str());
    Log("[CEF] 首启缓存目录 root_cache_path=%s", WideToUtf8(cacheDir).c_str());
    Log("[CEF] cef.log=%s", WideToUtf8(logFile).c_str());
    Log("[CEF] windowless_rendering_enabled=1 shared_texture_enabled=%d windowless_frame_rate=%d",
        config_.gate == Gate::NoSharedTexture ? 0 : 1, kWindowlessFrameRate);

    CefRefPtr<CefApp> app(static_cast<CefApp*>(this));
    if (!CefInitialize(mainArgs, settings, app.get(), nullptr)) {
        error = "CefInitialize 失败，退出码=" + std::to_string(CefGetExitCode());
        return false;
    }
    initialized_ = true;
    Log("[CEF] CefInitialize 成功（context_initialized=%d）", contextInitialized_ ? 1 : 0);
    return true;
}

void CefHost::AppendGpuSwitches(CefRefPtr<CefCommandLine> command_line) const {
    if (command_line == nullptr) {
        return;
    }
    if (config_.gpuIdsSet) {
        const std::string vendor = std::to_string(config_.gpuVendorId);
        const std::string device = std::to_string(config_.gpuDeviceId);
        if (!command_line->HasSwitch("gpu-vendor-id")) {
            command_line->AppendSwitchWithValue("gpu-vendor-id", ToCefString(vendor));
        }
        if (!command_line->HasSwitch("gpu-device-id")) {
            command_line->AppendSwitchWithValue("gpu-device-id", ToCefString(device));
        }
    }
    if (!command_line->HasSwitch("force-color-profile")) {
        command_line->AppendSwitchWithValue("force-color-profile", ToCefString("srgb"));
    }
    if (!command_line->HasSwitch("lang")) {
        command_line->AppendSwitchWithValue("lang", ToCefString("zh-CN"));
    }
    if (!command_line->HasSwitch("force-device-scale-factor")) {
        command_line->AppendSwitchWithValue("force-device-scale-factor", ToCefString("1"));
    }
}

void CefHost::OnBeforeCommandLineProcessing(const CefString& process_type,
                                            CefRefPtr<CefCommandLine> command_line) {
    AppendGpuSwitches(command_line);
    if (command_line != nullptr) {
        Log("[CEF] 命令行进程类型=%s gpu-vendor-id=%s gpu-device-id=%s", process_type.ToString().c_str(),
            command_line->GetSwitchValue("gpu-vendor-id").ToString().c_str(),
            command_line->GetSwitchValue("gpu-device-id").ToString().c_str());
    }
}

void CefHost::OnBeforeChildProcessLaunch(CefRefPtr<CefCommandLine> command_line) {
    AppendGpuSwitches(command_line);
    if (command_line && command_line->GetSwitchValue("type").ToString() == "gpu-process") {
        // GPU launches arrive on the CEF IO thread. Do not retain the callback object.
        consumer_.RecordGpuLaunch(command_line->GetSwitchValue("gpu-vendor-id").ToString(),
                                  command_line->GetSwitchValue("gpu-device-id").ToString());
    }
}

CefRefPtr<CefBrowserProcessHandler> CefHost::GetBrowserProcessHandler() {
    return this;
}

void CefHost::OnContextInitialized() {
    contextInitialized_ = true;
    Log("[CEF] OnContextInitialized");
}

bool CefHost::CreateBrowser(const std::wstring& url, std::string& error) {
    if (!initialized_) {
        error = "创建浏览器前 CEF 尚未初始化";
        return false;
    }
    if (browser_ != nullptr) {
        error = "已经有浏览器实例，不能重复创建";
        return false;
    }
    loaded_ = false;
    closed_ = false;

    CefWindowInfo windowInfo;
    windowInfo.SetAsWindowless(0);
    windowInfo.windowless_rendering_enabled = true;
    windowInfo.shared_texture_enabled = config_.gate == Gate::NoSharedTexture ? 0 : 1;
    // 尺寸由 CefRenderHandler::GetViewRect 返回（1280×720）；windowless 下不依赖 windowInfo.bounds。

    CefBrowserSettings browserSettings;
    browserSettings.windowless_frame_rate = kWindowlessFrameRate;
    browserSettings.background_color = CefColorSetARGB(255, 0, 0, 255);

    CefRefPtr<CefClient> client(this);
    const bool created = CefBrowserHost::CreateBrowser(windowInfo, client, ToCefString(url), browserSettings, nullptr,
                                                       nullptr);
    if (!created) {
        error = "CefBrowserHost::CreateBrowser 返回 false";
        return false;
    }
    Log("[CEF] CreateBrowser 已提交：url=%s shared_texture=%d", WideToUtf8(url).c_str(),
        windowInfo.shared_texture_enabled);
    return true;
}

void CefHost::GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect) {
    rect = CefRect(0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight));
}

bool CefHost::GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& screenInfo) {
    screenInfo.device_scale_factor = 1.0f;
    return true;
}

void CefHost::OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects,
                      const void* buffer, int width, int height) {
    if (type != PET_VIEW) {
        return;
    }
    consumer_.OnPaint(buffer, width, height);
}

void CefHost::OnAcceleratedPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects,
                                 const CefAcceleratedPaintInfo& info) {
    if (type != PET_VIEW) {
        return;
    }
    consumer_.OnAcceleratedPaint(static_cast<int>(info.format), info.shared_texture_handle,
                                 static_cast<uint32_t>(info.extra.coded_size.width),
                                 static_cast<uint32_t>(info.extra.coded_size.height));
    if (auto ticket = consumer_.TakeAck(); ticket && !consumer_.done()) {
        Log("ACK ticket=%u", *ticket);
        browser->GetMainFrame()->ExecuteJavaScript("window.spikeAck(" + std::to_string(*ticket) + ")", "", 0);
    }
}

void CefHost::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
    browser_ = browser;
    closed_ = false;
    Log("[CEF] OnAfterCreated browser_id=%d", browser != nullptr ? browser->GetIdentifier() : -1);
    if (browser_ != nullptr) {
        CefRefPtr<CefBrowserHost> host = browser_->GetHost();
        if (host != nullptr) {
            // OSR 浏览器创建后默认按 hidden 处理；不显式 WasHidden(false) 时页面脚本/合成
            // 可能只提交导航底色，采样点永远读到底色。cefclient 的 OSR 窗口在 show 时也是
            // 先调 WasHidden(false) 再 WasResized/Invalidate。
            host->WasHidden(false);
            host->SetWindowlessFrameRate(kWindowlessFrameRate);
            host->WasResized();
            host->SetFocus(true);
            host->Invalidate(PET_VIEW);
        }
    }
}

bool CefHost::DoClose(CefRefPtr<CefBrowser> browser) {
    // 返回 false：允许关闭；真正完成在 OnBeforeClose。
    return false;
}

void CefHost::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
    Log("[CEF] OnBeforeClose browser_id=%d", browser != nullptr ? browser->GetIdentifier() : -1);
    browser_ = nullptr;
    closed_ = true;
}

void CefHost::OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int httpStatusCode) {
    if (frame != nullptr && frame->IsMain()) {
        loaded_ = true;
        Log("[CEF] 主框架 OnLoadEnd http_status=%d", httpStatusCode);
        consumer_.OnPageLoaded();
        if (browser_ != nullptr && browser_->GetHost() != nullptr) {
            // 静态页加载完成后可能没有新的 rAF 帧；主动请求一次重绘，保证 6.2 能拿到加载后的静态帧。
            browser_->GetHost()->Invalidate(PET_VIEW);
        }
    }
}

void CefHost::OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode errorCode,
                          const CefString& errorText, const CefString& failedUrl) {
    Log("[CEF] OnLoadError code=%d text=%s url=%s", static_cast<int>(errorCode), errorText.ToString().c_str(),
        failedUrl.ToString().c_str());
}

bool CefHost::OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level, const CefString& message,
                               const CefString& source, int line) {
    const auto text = message.ToString();
    if (text.rfind("OSR ", 0) == 0 && config_.TracePage()) {
        Log("%s", text.c_str());
        consumer_.Message(text);
        if (config_.controlled && text.rfind("OSR ready ", 0) == 0)
            browser->GetHost()->Invalidate(PET_VIEW);
        return true;
    }
    Log("[CEF] console level=%d %s（%s:%d）", static_cast<int>(level), message.ToString().c_str(),
        source.ToString().c_str(), line);
    return false;
}

void CefHost::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int errorCode,
                                        const CefString& errorString) {
    ++renderTerminationCount_;
    Log("[CEF] OnRenderProcessTerminated status=%d error_code=%d error=%s", static_cast<int>(status), errorCode,
        errorString.ToString().c_str());
}
void CefHost::Pump(uint32_t milliseconds) {
    const double deadline = NowMilliseconds() + static_cast<double>(milliseconds);
    do {
        CefDoMessageLoopWork();
        Sleep(1);
    } while (NowMilliseconds() < deadline);
}

bool CefHost::PumpUntilLoaded(uint32_t timeoutMilliseconds) {
    const double deadline = NowMilliseconds() + static_cast<double>(timeoutMilliseconds);
    while (!loaded_ && NowMilliseconds() < deadline) {
        CefDoMessageLoopWork();
        Sleep(1);
    }
    return loaded_;
}

bool CefHost::PumpUntilClosed(uint32_t timeoutMilliseconds) {
    const double deadline = NowMilliseconds() + static_cast<double>(timeoutMilliseconds);
    while (!closed_ && NowMilliseconds() < deadline) {
        CefDoMessageLoopWork();
        Sleep(1);
    }
    return closed_;
}

void CefHost::CloseBrowser(uint32_t timeoutMilliseconds) {
    if (browser_ == nullptr) {
        return;
    }
    browser_->GetHost()->CloseBrowser(true);
    if (!PumpUntilClosed(timeoutMilliseconds)) {
        Log("[CEF] 警告：CloseBrowser 后 %u ms 内没有收到 OnBeforeClose", timeoutMilliseconds);
    }
}

void CefHost::Shutdown() {
    if (shutdown_ || !initialized_) {
        return;
    }
    if (browser_ != nullptr) {
        CloseBrowser();
    }
    shutdown_ = true;
    CefShutdown();
    initialized_ = false;
    Log("[CEF] CefShutdown 完成");
}

}  // namespace cef_spike
