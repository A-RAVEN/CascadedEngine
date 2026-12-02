#pragma once
// CEF 浏览器进程宿主：windowless + shared_texture、帧回调转发、生命周期事件（cef-accelerated-osr-spike 1.1/2.1）。

#include "probe_common.h"

#include <include/cef_app.h>
#include <include/cef_browser.h>
#include <include/cef_browser_process_handler.h>
#include <include/cef_client.h>
#include <include/cef_display_handler.h>
#include <include/cef_life_span_handler.h>
#include <include/cef_load_handler.h>
#include <include/cef_render_handler.h>
#include <include/cef_request_handler.h>

#include <string>

namespace cef_spike {

class FrameConsumer;

class CefHost final : public CefApp,
                      public CefBrowserProcessHandler,
                      public CefClient,
                      public CefRenderHandler,
                      public CefLifeSpanHandler,
                      public CefLoadHandler,
                      public CefRequestHandler,
                      public CefDisplayHandler {
public:
    CefHost(const Config& config, FrameConsumer& consumer);

    bool Initialize(std::string& error);
    bool CreateBrowser(const std::wstring& url, std::string& error);
    void Pump(uint32_t milliseconds);
    bool PumpUntilLoaded(uint32_t timeoutMilliseconds);
    bool PumpUntilClosed(uint32_t timeoutMilliseconds);
    void CloseBrowser(uint32_t timeoutMilliseconds = 5000);
    void Shutdown();

    bool loaded() const { return loaded_; }
    bool context_initialized() const { return contextInitialized_; }
    bool closed() const { return closed_; }
    bool browser_created() const { return browser_ != nullptr; }
    uint32_t render_termination_count() const { return renderTerminationCount_; }
    CefRefPtr<CefBrowser> browser() const { return browser_; }
    void MarkNavigationStarted() { loaded_ = false; }

    // CefApp
    void OnBeforeCommandLineProcessing(const CefString& process_type,
                                       CefRefPtr<CefCommandLine> command_line) override;
    CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override;

    // CefBrowserProcessHandler
    void OnContextInitialized() override;
    void OnBeforeChildProcessLaunch(CefRefPtr<CefCommandLine> command_line) override;

    // CefClient
    CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }

    // CefRenderHandler
    void GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect) override;
    bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& screenInfo) override;
    void OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects,
                 const void* buffer, int width, int height) override;
    void OnAcceleratedPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects,
                            const CefAcceleratedPaintInfo& info) override;

    // CefLifeSpanHandler
    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
    bool DoClose(CefRefPtr<CefBrowser> browser) override;
    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

    // CefLoadHandler
    void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int httpStatusCode) override;
    void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode errorCode,
                     const CefString& errorText, const CefString& failedUrl) override;

    // CefDisplayHandler
    bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level, const CefString& message,
                          const CefString& source, int line) override;

    // CefRequestHandler
    void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int errorCode,
                                   const CefString& errorString) override;

private:
    void AppendGpuSwitches(CefRefPtr<CefCommandLine> command_line) const;

    Config config_;
    FrameConsumer& consumer_;
    CefRefPtr<CefBrowser> browser_;
    bool initialized_ = false;
    bool contextInitialized_ = false;
    bool loaded_ = false;
    bool closed_ = false;
    bool shutdown_ = false;
    uint32_t renderTerminationCount_ = 0;

    IMPLEMENT_REFCOUNTING(CefHost);
    DISALLOW_COPY_AND_ASSIGN(CefHost);
};

}  // namespace cef_spike
