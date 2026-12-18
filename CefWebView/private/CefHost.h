#pragma once
// CEF 浏览器进程宿主（从 cef-accelerated-osr-spike 的 Test/CefOsrSpike/cef_host.* 提炼）。
//
// 与探针的差别（产品化）：
//   * 资源/缓存/日志路径落在产品 bin/cef（探针落在 out/cef-spike 根）；
//   * 视图尺寸跟随面板内容区（`SetViewSize` → `GetViewRect` 返回当前值 + `WasResized()`；
//     不再写死 1280×720 —— 用户 2026-12-02：「CEF视图固定尺寸这个规格从一开始就不该存在」）；
//   * 打开 `--remote-debugging-port`（oracle 走 CDP，design D4；端口见 CefCommon 的 kDefaultCdpPort）；
//   * 事件转发到 CefPanel（帧 → FrameConsumer；加载/console → 回调队列），不再直接读像素；
//   * 不自己泵消息循环（`CefDoMessageLoopWork` 由 ICefPanel::Pump 每帧调，spec MUST）。
#include "CefCommon.h"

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

namespace cef_webview
{
	class CefPanel;

	// spec MUST：windowless_frame_rate 显式 60（CEF 默认 30）。出处：spike design D5 + 修订记录 1。
	inline constexpr int kWindowlessFrameRate = 60;

	class CefHost final : public CefApp,
	                      public CefBrowserProcessHandler,
	                      public CefClient,
	                      public CefRenderHandler,
	                      public CefLifeSpanHandler,
	                      public CefLoadHandler,
	                      public CefRequestHandler,
	                      public CefDisplayHandler
	{
	public:
		explicit CefHost(CefPanel& panel);
		~CefHost();

		bool Initialize(std::string& error);
		bool CreateBrowser(std::wstring const& url, std::string& error);
		void CloseBrowser(uint32_t timeoutMilliseconds = 5000);
		void Shutdown();
		bool PumpUntilClosed(uint32_t timeoutMilliseconds);

		/// 面板内容区尺寸（物理像素）→ 视图尺寸；变尺寸时 `WasResized()` + `Invalidate(PET_VIEW)`。
		void SetViewSize(int32_t width, int32_t height);
		int32_t view_width() const { return viewWidth_; }
		int32_t view_height() const { return viewHeight_; }

		bool context_initialized() const { return contextInitialized_; }
		bool loaded() const { return loaded_; }
		void MarkNavigationStarted() { loaded_ = false; }
		bool closed() const { return closed_; }
		bool browser_created() const { return browser_ != nullptr; }
		bool initialized() const { return initialized_; }
		bool shutdown_requested() const { return shutdown_; }
		uint32_t render_termination_count() const { return renderTerminationCount_; }
		CefRefPtr<CefBrowser> browser() const { return browser_; }

		// CefApp
		void OnBeforeCommandLineProcessing(CefString const& process_type,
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
		void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, CefRange const&, RectList const&) override;
		void OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, RectList const& dirtyRects,
		             void const* buffer, int width, int height) override;
		void OnAcceleratedPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, RectList const& dirtyRects,
		                        CefAcceleratedPaintInfo const& info) override;

		// CefLifeSpanHandler
		void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
		bool DoClose(CefRefPtr<CefBrowser> browser) override;
		void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;

		// CefLoadHandler
		void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int httpStatusCode) override;
		void OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode errorCode,
		                 CefString const& errorText, CefString const& failedUrl) override;

		// CefDisplayHandler
		bool OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level, CefString const& message,
		                      CefString const& source, int line) override;

		// CefRequestHandler
		void OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int errorCode,
		                               CefString const& errorString) override;

	private:
		void AppendGpuSwitches(CefRefPtr<CefCommandLine> command_line) const;

		CefPanel& panel_;
		CefRefPtr<CefBrowser> browser_;
		bool ownsCom_ = false;
		bool creating_ = false;
		bool closing_ = false;
		bool closeSent_ = false;
		bool initialized_ = false;
		bool contextInitialized_ = false;
		bool loaded_ = false;
		bool closed_ = false;
		bool shutdown_ = false;
		uint32_t renderTerminationCount_ = 0;
		// 当前视图尺寸（物理像素）。初值 1×1 只表示“还没被 CefPanel::Create / Resize 设过”；
		// 真正的值在建浏览器前由 SetViewSize 写入（GetViewRect 用它回答 CEF）。
		int32_t viewWidth_ = 1;
		int32_t viewHeight_ = 1;

		IMPLEMENT_REFCOUNTING(CefHost);
		DISALLOW_COPY_AND_ASSIGN(CefHost);
	};
}  // namespace cef_webview
