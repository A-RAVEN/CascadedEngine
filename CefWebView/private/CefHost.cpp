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
		Log("~CefHost：initialized=%d browser=%d（非空时才需要放引用）", initialized_ ? 1 : 0,
		    browser_ != nullptr ? 1 : 0);
		// 走到这里还带活引用 = 调用方没走 Shutdown()（此时 CEF 上下文仍有效，Release 是安全的）。
		// Shutdown() 已经在 CefShutdown **之前**把它置空；绝不能在已 CefShutdown 之后碰这个引用 ——
		// libcef 的对象已销毁，Release 是 use-after-free（实测崩溃：crash_20261202_172346.dmp，
		// 栈 = CefPanel::~CefPanel → ShutdownCef → ~CefHost → scoped_refptr<CefBrowser>::Release）。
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
		std::wstring cacheDir;
		std::wstring logFile;
		const std::string envCache = EnvText("CASCADED_CEF_CACHE_DIR");
		const std::string envTmp = EnvText("CASCADED_TMP_DIR");
		if (!envCache.empty())
		{
			cacheDir = Utf8ToWide(envCache);
			logFile = JoinPath(cacheDir, L"cef.log");
		}
		else if (!envTmp.empty())
		{
			cacheDir = JoinPath(Utf8ToWide(envTmp), L"cef-cache");
			logFile = JoinPath(cacheDir, L"cef.log");
		}
		else
		{
			cacheDir = JoinPath(cefDir, L"cache");
			logFile = JoinPath(cefDir, L"cef.log");
		}
		if (!EnsureDirectory(cacheDir))
		{
			error = "E_CEF_CACHE_DIR：无法创建 CEF 缓存目录：" + WideToUtf8(cacheDir);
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

		// CEF 158 的 resource bundle 实际按模块目录（libcef.dll 所在目录）找 *.pak；stage 脚本
		// 已把 pak 与 icudtl.dat 放到 bin/cef 根（见 stage-cef-runtime.ps1）。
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

		Log("版本=%s（CEF_VERSION_MAJOR/MINOR/PATCH）", VersionText().c_str());
		Log("resources_dir_path=%s", resourcesText.c_str());
		Log("locales_dir_path=%s", localesText.c_str());
		Log("root_cache_path=%s", cacheText.c_str());
		Log("cef.log=%s", logText.c_str());
		Log("windowless_rendering_enabled=1 shared_texture_enabled=1 windowless_frame_rate=%d", kWindowlessFrameRate);

		// spec MUST：CEF 初始化前主线程是 STA（子进程已在 CefExecuteProcess 里返回，不碰 COM）。
		const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		ownsCom_ = SUCCEEDED(comResult);
		if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
		{
			error = "E_CEF_COM：CoInitializeEx(STA) 失败，HRESULT=0x" + std::to_string(static_cast<unsigned>(comResult));
			return false;
		}
		Log("CoInitializeEx(STA)=0x%08X（RPC_E_CHANGED_MODE 表示套间已被别处设成 MTA，继续并记录）",
		    static_cast<unsigned>(comResult));

		CefRefPtr<CefApp> app(static_cast<CefApp*>(this));
		if (!CefInitialize(mainArgs, settings, app.get(), nullptr))
		{
			if (ownsCom_) { CoUninitialize(); ownsCom_ = false; }
			error = "E_CEF_INIT：CefInitialize 失败，退出码=" + std::to_string(CefGetExitCode());
			return false;
		}
		initialized_ = true;
		Log("CefInitialize 成功（context_initialized=%d）", contextInitialized_ ? 1 : 0);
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
		// oracle 走 CDP（design D4）：CEF 开远程调试端口，C# 迷你客户端连它。
		if (EnvText("CASCADED_EDITOR_FRAME_DIAGNOSTICS") == "1" || !EnvText(kCdpPortVariable).empty())
		{
			if (!command_line->HasSwitch("remote-debugging-port"))
			{
				const int port = EnvInt(kCdpPortVariable, kDefaultCdpPort);
				command_line->AppendSwitchWithValue("remote-debugging-port", ToCefString(std::to_string(port)));
			}
			if (!command_line->HasSwitch("remote-allow-origins"))
			{
				command_line->AppendSwitchWithValue("remote-allow-origins", ToCefString("*"));
			}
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
			Log("命令行进程类型=%s gpu-vendor-id=%s gpu-device-id=%s remote-debugging-port=%s",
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
			error = "E_CEF_NOT_INITIALIZED：创建浏览器前 CEF 尚未初始化";
			return false;
		}
		if (browser_ != nullptr)
		{
			error = "E_CEF_BROWSER_EXISTS：已经有浏览器实例（v1 只允许一个 CEF 面板）";
			return false;
		}
		loaded_ = false;
		closed_ = false;

		CefWindowInfo windowInfo;
		windowInfo.SetAsWindowless(0);
		windowInfo.windowless_rendering_enabled = true;
		windowInfo.shared_texture_enabled = 1;

		CefBrowserSettings browserSettings;
		// spec MUST：显式 60（CEF 默认 30）。
		browserSettings.windowless_frame_rate = kWindowlessFrameRate;
		browserSettings.background_color = CefColorSetARGB(255, 0, 0, 255);

		CefRefPtr<CefClient> client(this);
		closing_ = false;
		closeSent_ = false;
		creating_ = true;
		const bool created = CefBrowserHost::CreateBrowser(windowInfo, client, CefString(url), browserSettings,
		                                                   nullptr, nullptr);
		if (!created)
		{
			creating_ = false;
			error = "E_CEF_CREATE_BROWSER：CefBrowserHost::CreateBrowser 返回 false";
			return false;
		}
		Log("CreateBrowser 已提交：url=%s shared_texture=1 windowless_frame_rate=%d", WideToUtf8(url).c_str(),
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
		creating_ = false;
		browser_ = browser;
		// Let Chromium finish the creation stack before initiating a close.
		if (closing_) return;
		closed_ = false;
		Log("OnAfterCreated browser_id=%d", browser != nullptr ? browser->GetIdentifier() : -1);
		if (browser_ != nullptr)
		{
			CefRefPtr<CefBrowserHost> host = browser_->GetHost();
			if (host != nullptr)
			{
				// OSR 浏览器创建后默认按 hidden 处理；不显式 WasHidden(false) 时页面脚本/合成
				// 可能只提交导航底色（spike 实测）。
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
		// 返回 false：允许关闭；真正完成在 OnBeforeClose。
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
			Log("主框架 OnLoadEnd http_status=%d", httpStatusCode);
			panel_.OnHostLoadEnd(httpStatusCode);
			if (browser_ != nullptr && browser_->GetHost() != nullptr)
			{
				// 静态页加载完成后可能没有新的 rAF 帧；主动请求一次重绘。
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
			if (browser_ && !closeSent_)
			{
				closeSent_ = true;
				auto host = browser_->GetHost();
				host->CloseBrowser(true);
				if (closed_) break;
			}
			CefDoMessageLoopWork();
			Sleep(1);
		}
		return closed_;
	}

	void CefHost::CloseBrowser(uint32_t timeoutMilliseconds)
	{
		if (closed_ || (!creating_ && !browser_)) return;
		closing_ = true;
		// An outstanding asynchronous create must reach OnBeforeClose too.
		if (!PumpUntilClosed(timeoutMilliseconds))
		{
			Log("警告：CloseBrowser 后 %u ms 内没有收到 OnBeforeClose", timeoutMilliseconds);
		}
	}

	void CefHost::Shutdown()
	{
		Log("CefHost::Shutdown 入口：initialized=%d shutdown=%d browser=%d closed=%d", initialized_ ? 1 : 0,
		    shutdown_ ? 1 : 0, browser_ != nullptr ? 1 : 0, closed_ ? 1 : 0);
		if (shutdown_ || !initialized_)
		{
			return;
		}
		if (creating_ || browser_)
		{
			CloseBrowser();
			if (!closed_)
			{
				Log("E_CEF_CLOSE_TIMEOUT: cannot shut down while a browser remains live");
				return;
			}
		}
		shutdown_ = true;
		Log("CefShutdown 调用前：浏览器引用已放掉（initialized=%d）", initialized_ ? 1 : 0);
		CefShutdown();
		initialized_ = false;
		if (ownsCom_) { CoUninitialize(); ownsCom_ = false; }
		Log("CefShutdown 完成");
	}
}  // namespace cef_webview

