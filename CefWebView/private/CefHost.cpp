#include "CefHost.h"

#include "CefPanel.h"

#include <include/cef_command_line.h>
#include <include/cef_version.h>

#include <objbase.h>

#include <cstdio>

namespace cef_webview
{
	namespace
	{
		std::string VersionText()
		{
			return std::to_string(CEF_VERSION_MAJOR) + "." + std::to_string(CEF_VERSION_MINOR) + "." +
			       std::to_string(CEF_VERSION_PATCH);
		}

		CefString ToCefString(std::string const& text)
		{
			return CefString(text);
		}
	}  // namespace

	CefHost::CefHost(CefPanel& panel) : panel_(panel) {}

	CefHost::~CefHost()
	{
		Log("~CefHostï¼šinitialized=%d browser=%dï¼ˆéžç©ºæ—¶æ‰éœ€è¦æ”¾å¼•ç”¨ï¼‰", initialized_ ? 1 : 0,
		    browser_ != nullptr ? 1 : 0);
		// èµ°åˆ°è¿™é‡Œè¿˜å¸¦æ´»å¼•ç”¨ = è°ƒç”¨æ–¹æ²¡èµ° Shutdown()ï¼ˆæ­¤æ—¶ CEF ä¸Šä¸‹æ–‡ä»æœ‰æ•ˆï¼ŒRelease æ˜¯å®‰å…¨çš„ï¼‰ã€‚
		// Shutdown() å·²ç»åœ¨ CefShutdown **ä¹‹å‰**æŠŠå®ƒç½®ç©ºï¼›ç»ä¸èƒ½åœ¨å·² CefShutdown ä¹‹åŽç¢°è¿™ä¸ªå¼•ç”¨ â€”â€”
		// libcef çš„å¯¹è±¡å·²é”€æ¯ï¼ŒRelease æ˜¯ use-after-freeï¼ˆå®žæµ‹å´©æºƒï¼šcrash_20261202_172346.dmpï¼Œ
		// æ ˆ = CefPanel::~CefPanel â†’ ShutdownCef â†’ ~CefHost â†’ scoped_refptr<CefBrowser>::Releaseï¼‰ã€‚
		if (initialized_)
		{
			browser_ = nullptr;
		}
	}

	bool CefHost::Initialize(std::string& error)
	{
		if (initialized_)
		{
			return true;
		}
		const std::wstring cefDir = GetBinCefDir();
		const std::wstring resourcesDir = cefDir;
		const std::wstring localesDir = JoinPath(cefDir, L"locales");
		const std::wstring cacheDir = JoinPath(cefDir, L"cache");
		const std::wstring logFile = JoinPath(cefDir, L"cef.log");
		if (!EnsureDirectory(cacheDir))
		{
			error = "E_CEF_CACHE_DIRï¼šæ— æ³•åˆ›å»º CEF ç¼“å­˜ç›®å½•ï¼š" + WideToUtf8(cacheDir);
			return false;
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

		// CEF 158 çš„ resource bundle å®žé™…æŒ‰æ¨¡å—ç›®å½•ï¼ˆlibcef.dll æ‰€åœ¨ç›®å½•ï¼‰æ‰¾ *.pakï¼›stage è„šæœ¬
		// å·²æŠŠ pak ä¸Ž icudtl.dat æ”¾åˆ° bin/cef æ ¹ï¼ˆè§ stage-cef-runtime.ps1ï¼‰ã€‚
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

		Log("ç‰ˆæœ¬=%sï¼ˆCEF_VERSION_MAJOR/MINOR/PATCHï¼‰", VersionText().c_str());
		Log("resources_dir_path=%s", resourcesText.c_str());
		Log("locales_dir_path=%s", localesText.c_str());
		Log("root_cache_path=%s", cacheText.c_str());
		Log("cef.log=%s", logText.c_str());
		Log("windowless_rendering_enabled=1 shared_texture_enabled=1 windowless_frame_rate=%d", kWindowlessFrameRate);

		// spec MUSTï¼šCEF åˆå§‹åŒ–å‰ä¸»çº¿ç¨‹æ˜¯ STAï¼ˆå­è¿›ç¨‹å·²åœ¨ CefExecuteProcess é‡Œè¿”å›žï¼Œä¸ç¢° COMï¼‰ã€‚
		const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE && comResult != S_FALSE)
		{
			error = "E_CEF_COMï¼šCoInitializeEx(STA) å¤±è´¥ï¼ŒHRESULT=0x" + std::to_string(static_cast<unsigned>(comResult));
			return false;
		}
		Log("CoInitializeEx(STA)=0x%08Xï¼ˆRPC_E_CHANGED_MODE è¡¨ç¤ºå¥—é—´å·²è¢«åˆ«å¤„è®¾æˆ MTAï¼Œç»§ç»­å¹¶è®°å½•ï¼‰",
		    static_cast<unsigned>(comResult));

		CefRefPtr<CefApp> app(static_cast<CefApp*>(this));
		if (!CefInitialize(mainArgs, settings, app.get(), nullptr))
		{
			error = "E_CEF_INITï¼šCefInitialize å¤±è´¥ï¼Œé€€å‡ºç =" + std::to_string(CefGetExitCode());
			return false;
		}
		initialized_ = true;
		Log("CefInitialize æˆåŠŸï¼ˆcontext_initialized=%dï¼‰", contextInitialized_ ? 1 : 0);
		return true;
	}

	void CefHost::AppendGpuSwitches(CefRefPtr<CefCommandLine> command_line) const
	{
		if (command_line == nullptr)
		{
			return;
		}
		uint32_t vendorId = 0;
		uint32_t deviceId = 0;
		if (panel_.GetAdapterIds(&vendorId, &deviceId))
		{
			if (!command_line->HasSwitch("gpu-vendor-id"))
			{
				command_line->AppendSwitchWithValue("gpu-vendor-id", ToCefString(std::to_string(vendorId)));
			}
			if (!command_line->HasSwitch("gpu-device-id"))
			{
				command_line->AppendSwitchWithValue("gpu-device-id", ToCefString(std::to_string(deviceId)));
			}
		}
		// oracle èµ° CDPï¼ˆdesign D4ï¼‰ï¼šCEF å¼€è¿œç¨‹è°ƒè¯•ç«¯å£ï¼ŒC# è¿·ä½ å®¢æˆ·ç«¯è¿žå®ƒã€‚
		if (!command_line->HasSwitch("remote-debugging-port"))
		{
			const int port = EnvInt(kCdpPortVariable, kDefaultCdpPort);
			command_line->AppendSwitchWithValue("remote-debugging-port", ToCefString(std::to_string(port)));
		}
		if (!command_line->HasSwitch("remote-allow-origins"))
		{
			command_line->AppendSwitchWithValue("remote-allow-origins", ToCefString("*"));
		}
		if (!command_line->HasSwitch("force-color-profile"))
		{
			command_line->AppendSwitchWithValue("force-color-profile", ToCefString("srgb"));
		}
		if (!command_line->HasSwitch("lang"))
		{
			command_line->AppendSwitchWithValue("lang", ToCefString("zh-CN"));
		}
		if (!command_line->HasSwitch("force-device-scale-factor"))
		{
			command_line->AppendSwitchWithValue("force-device-scale-factor", ToCefString("1"));
		}
		if (!command_line->HasSwitch("disable-gpu-vsync"))
		{
			command_line->AppendSwitch("disable-gpu-vsync");
		}
	}

	void CefHost::OnBeforeCommandLineProcessing(CefString const& process_type,
	                                            CefRefPtr<CefCommandLine> command_line)
	{
		AppendGpuSwitches(command_line);
		if (command_line != nullptr)
		{
			Log("å‘½ä»¤è¡Œè¿›ç¨‹ç±»åž‹=%s gpu-vendor-id=%s gpu-device-id=%s remote-debugging-port=%s",
			    process_type.ToString().c_str(), command_line->GetSwitchValue("gpu-vendor-id").ToString().c_str(),
			    command_line->GetSwitchValue("gpu-device-id").ToString().c_str(),
			    command_line->GetSwitchValue("remote-debugging-port").ToString().c_str());
		}
	}

	void CefHost::OnBeforeChildProcessLaunch(CefRefPtr<CefCommandLine> command_line)
	{
		AppendGpuSwitches(command_line);
	}

	CefRefPtr<CefBrowserProcessHandler> CefHost::GetBrowserProcessHandler()
	{
		return this;
	}

	void CefHost::OnContextInitialized()
	{
		contextInitialized_ = true;
		Log("OnContextInitialized");
	}

	bool CefHost::CreateBrowser(std::wstring const& url, std::string& error)
	{
		if (!initialized_)
		{
			error = "E_CEF_NOT_INITIALIZEDï¼šåˆ›å»ºæµè§ˆå™¨å‰ CEF å°šæœªåˆå§‹åŒ–";
			return false;
		}
		if (browser_ != nullptr)
		{
			error = "E_CEF_BROWSER_EXISTSï¼šå·²ç»æœ‰æµè§ˆå™¨å®žä¾‹ï¼ˆv1 åªå…è®¸ä¸€ä¸ª CEF é¢æ¿ï¼‰";
			return false;
		}
		loaded_ = false;
		closed_ = false;

		CefWindowInfo windowInfo;
		windowInfo.SetAsWindowless(0);
		windowInfo.windowless_rendering_enabled = true;
		windowInfo.shared_texture_enabled = 1;

		CefBrowserSettings browserSettings;
		// spec MUSTï¼šæ˜¾å¼ 60ï¼ˆCEF é»˜è®¤ 30ï¼‰ã€‚
		browserSettings.windowless_frame_rate = kWindowlessFrameRate;
		browserSettings.background_color = CefColorSetARGB(255, 0, 0, 255);

		CefRefPtr<CefClient> client(this);
		const bool created = CefBrowserHost::CreateBrowser(windowInfo, client, CefString(url), browserSettings,
		                                                   nullptr, nullptr);
		if (!created)
		{
			error = "E_CEF_CREATE_BROWSERï¼šCefBrowserHost::CreateBrowser è¿”å›ž false";
			return false;
		}
		Log("CreateBrowser å·²æäº¤ï¼šurl=%s shared_texture=1 windowless_frame_rate=%d", WideToUtf8(url).c_str(),
		    kWindowlessFrameRate);
		return true;
	}

	void CefHost::GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect)
	{
		// CEF 用这个矩形决定 OSR 视图与纹理尺寸（cef-realtime-web-panel 3.3）：必须是**当前**
		// 面板内容区尺寸，由 CefPanel::Resize → SetViewSize 在每帧 Draw 后更新。
		(void)browser;
		rect = CefRect(0, 0, viewWidth_ > 0 ? viewWidth_ : 1, viewHeight_ > 0 ? viewHeight_ : 1);
	}

	void CefHost::SetViewSize(int32_t width, int32_t height)
	{
		if (width <= 0 || height <= 0)
		{
			return;
		}
		if (width == viewWidth_ && height == viewHeight_)
		{
			return;
		}
		viewWidth_ = width;
		viewHeight_ = height;
		if (browser_ == nullptr)
		{
			// 建浏览器之前只记尺寸：CreateBrowser 之后 CEF 第一次 GetViewRect 就读到它。
			return;
		}
		if (CefRefPtr<CefBrowserHost> host = browser_->GetHost())
		{
			// WasResized 让 CEF 重新问 GetViewRect 并按新尺寸重排/重绘；Invalidate 立即要一帧，
			// 否则静态页可能等到下一次内容变化才出帧（面板会停在旧尺寸纹理上）。
			host->WasResized();
			host->Invalidate(PET_VIEW);
		}
		Log("视图尺寸改为 %dx%d（WasResized 已发）", width, height);
	}

	bool CefHost::GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& screenInfo)
	{
		screenInfo.device_scale_factor = 1.0f;
		return true;
	}

	void CefHost::OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, CefRange const& selection,
		RectList const& bounds)
	{
		if (!bounds.empty())
		{
			size_t index = std::min<size_t>(selection.to, bounds.size() - 1);
			panel_.UpdateCandidate(bounds[index]);
		}
	}

	void CefHost::OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, RectList const& dirtyRects,
	                      void const* buffer, int width, int height)
	{
		if (type != PET_VIEW)
		{
			return;
		}
		panel_.OnHostCpuPaint(buffer, width, height);
	}

	void CefHost::OnAcceleratedPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, RectList const& dirtyRects,
	                                 CefAcceleratedPaintInfo const& info)
	{
		if (type != PET_VIEW)
		{
			return;
		}
		panel_.OnHostAcceleratedPaint(static_cast<int>(info.format), info.shared_texture_handle,
		                              static_cast<uint32_t>(info.extra.coded_size.width),
		                              static_cast<uint32_t>(info.extra.coded_size.height));
	}

	void CefHost::OnAfterCreated(CefRefPtr<CefBrowser> browser)
	{
		browser_ = browser;
		closed_ = false;
		Log("OnAfterCreated browser_id=%d", browser != nullptr ? browser->GetIdentifier() : -1);
		if (browser_ != nullptr)
		{
			CefRefPtr<CefBrowserHost> host = browser_->GetHost();
			if (host != nullptr)
			{
				// OSR æµè§ˆå™¨åˆ›å»ºåŽé»˜è®¤æŒ‰ hidden å¤„ç†ï¼›ä¸æ˜¾å¼ WasHidden(false) æ—¶é¡µé¢è„šæœ¬/åˆæˆ
				// å¯èƒ½åªæäº¤å¯¼èˆªåº•è‰²ï¼ˆspike å®žæµ‹ï¼‰ã€‚
				host->WasHidden(false);
				host->SetWindowlessFrameRate(kWindowlessFrameRate);
				host->WasResized();
				host->SetFocus(false);
				host->Invalidate(PET_VIEW);
			}
		}
	}

	bool CefHost::DoClose(CefRefPtr<CefBrowser> browser)
	{
		// è¿”å›ž falseï¼šå…è®¸å…³é—­ï¼›çœŸæ­£å®Œæˆåœ¨ OnBeforeCloseã€‚
		return false;
	}

	void CefHost::OnBeforeClose(CefRefPtr<CefBrowser> browser)
	{
		Log("OnBeforeClose browser_id=%d", browser != nullptr ? browser->GetIdentifier() : -1);
		browser_ = nullptr;
		closed_ = true;
	}

	void CefHost::OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int httpStatusCode)
	{
		if (frame != nullptr && frame->IsMain())
		{
			loaded_ = true;
			Log("ä¸»æ¡†æž¶ OnLoadEnd http_status=%d", httpStatusCode);
			panel_.OnHostLoadEnd(httpStatusCode);
			if (browser_ != nullptr && browser_->GetHost() != nullptr)
			{
				// é™æ€é¡µåŠ è½½å®ŒæˆåŽå¯èƒ½æ²¡æœ‰æ–°çš„ rAF å¸§ï¼›ä¸»åŠ¨è¯·æ±‚ä¸€æ¬¡é‡ç»˜ã€‚
				browser_->GetHost()->Invalidate(PET_VIEW);
			}
		}
	}

	void CefHost::OnLoadError(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, ErrorCode errorCode,
	                          CefString const& errorText, CefString const& failedUrl)
	{
		Log("OnLoadError code=%d text=%s url=%s", static_cast<int>(errorCode), errorText.ToString().c_str(),
		    failedUrl.ToString().c_str());
		panel_.OnHostLoadError(static_cast<int>(errorCode), errorText.ToString());
	}

	bool CefHost::OnConsoleMessage(CefRefPtr<CefBrowser> browser, cef_log_severity_t level, CefString const& message,
	                               CefString const& source, int line)
	{
		(void)browser;
		(void)level;
		(void)source;
		(void)line;
		panel_.OnHostConsoleMessage(message.ToString());
		return false;
	}

	void CefHost::OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus status, int errorCode,
	                                        CefString const& errorString)
	{
		++renderTerminationCount_;
		Log("OnRenderProcessTerminated status=%d error_code=%d error=%s", static_cast<int>(status), errorCode,
		    errorString.ToString().c_str());
		panel_.OnHostRenderTerminated(static_cast<int>(status), errorCode, errorString.ToString());
	}

	bool CefHost::PumpUntilClosed(uint32_t timeoutMilliseconds)
	{
		const ULONGLONG deadline = GetTickCount64() + timeoutMilliseconds;
		while (!closed_ && GetTickCount64() < deadline)
		{
			CefDoMessageLoopWork();
			Sleep(1);
		}
		return closed_;
	}

	void CefHost::CloseBrowser(uint32_t timeoutMilliseconds)
	{
		if (browser_ == nullptr)
		{
			closed_ = true;
			return;
		}
		browser_->GetHost()->CloseBrowser(true);
		if (!PumpUntilClosed(timeoutMilliseconds))
		{
			Log("è­¦å‘Šï¼šCloseBrowser åŽ %u ms å†…æ²¡æœ‰æ”¶åˆ° OnBeforeClose", timeoutMilliseconds);
		}
	}

	void CefHost::Shutdown()
	{
		Log("CefHost::Shutdown å…¥å£ï¼šinitialized=%d shutdown=%d browser=%d closed=%d", initialized_ ? 1 : 0,
		    shutdown_ ? 1 : 0, browser_ != nullptr ? 1 : 0, closed_ ? 1 : 0);
		if (shutdown_ || !initialized_)
		{
			return;
		}
		if (browser_ == nullptr && !closed_)
		{
			// æµè§ˆå™¨åˆ›å»ºå·²æäº¤ä½† OnAfterCreated è¿˜æ²¡åˆ°ï¼ˆå…¸åž‹ï¼šæµ‹è¯•åœ¨é¦–å¸§ä¹‹å‰å°±å¤±è´¥æ”¶å°¾ï¼‰ï¼š
			// ç›´æŽ¥ CefShutdown ä¼šåœ¨ libcef é‡Œè§¦å‘ "context not valid" DCHECKã€‚å…ˆæ³µä¸€å°æ®µç­‰å®ƒè½åœ°ã€‚
			const ULONGLONG deadline = GetTickCount64() + 2000;
			while (browser_ == nullptr && !closed_ && GetTickCount64() < deadline)
			{
				CefDoMessageLoopWork();
				Sleep(1);
			}
		}
		if (browser_ != nullptr)
		{
			CloseBrowser();
		}
		// CefShutdown ä¹‹å‰å¿…é¡»æ”¾æŽ‰æµè§ˆå™¨å¼ºå¼•ç”¨ï¼šCefShutdown ä¼šé”€æ¯åº•å±‚ CefBrowser å¯¹è±¡ï¼Œ
		// ä¹‹åŽå† Releaseï¼ˆä¾‹å¦‚ ~CefHost é‡Œçš„æˆå‘˜æžæž„ï¼‰å°±æ˜¯ use-after-freeï¼ˆå®žæµ‹å´©æºƒï¼Œ
		// è§ crash_20261202_172346.dmp çš„è°ƒç”¨æ ˆï¼‰ã€‚CloseBrowser è¶…æ—¶æ²¡ç­‰åˆ° OnBeforeClose æ—¶
		// browser_ ä»éžç©ºï¼Œè¿™é‡Œå¿…é¡»æ˜¾å¼ç½®ç©ºã€‚
		browser_ = nullptr;
		shutdown_ = true;
		Log("CefShutdown è°ƒç”¨å‰ï¼šæµè§ˆå™¨å¼•ç”¨å·²æ”¾æŽ‰ï¼ˆinitialized=%dï¼‰", initialized_ ? 1 : 0);
		CefShutdown();
		initialized_ = false;
		Log("CefShutdown å®Œæˆ");
	}
}  // namespace cef_webview

