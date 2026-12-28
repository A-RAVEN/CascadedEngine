#include "CefPanel.h"
#include <CRenderBackend.h>
#include <ThreadManager.h>

#include <BindingRegistry.Bindings.h>
#include <ScriptHost/IScriptHost.h>

#include <include/cef_browser.h>
#include <include/cef_version.h>

#include <cstdio>
#include <algorithm>
#include <imm.h>
#include <tlhelp32.h>

namespace cef_webview
{
	namespace
	{
		constexpr int kEventFrameReady = 1;
		constexpr int kEventLoadEnd = 2;
		constexpr int kEventConsole = 3;

		std::string VersionText()
		{
			return std::to_string(CEF_VERSION_MAJOR) + "." + std::to_string(CEF_VERSION_MINOR) + "." +
			       std::to_string(CEF_VERSION_PATCH);
		}

		// 模块级活动面板指针：给导出的生命周期测量入口用（4.4；CEF 关闭必须能被显式触发，
		// 否则「CefShutdown 后取点」只能落在进程退出路径上、测不到句柄）。
		CefPanel* g_activePanel = nullptr;

		// CEF 子进程数（spike 探针同一口径：同 exe 名的**直接子进程**）：
		// CEF 的 renderer/gpu/utility 都由浏览器进程（本进程）拉起，父 PID 就是我们。
		int CountCefChildProcesses()
		{
			wchar_t exePath[MAX_PATH] = {};
			::GetModuleFileNameW(nullptr, exePath, MAX_PATH);
			wchar_t const* exeName = ::wcsrchr(exePath, L'\\');
			exeName = exeName != nullptr ? exeName + 1 : exePath;
			HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
			if (snapshot == INVALID_HANDLE_VALUE)
			{
				return -1;
			}
			int count = 0;
			DWORD const selfPid = ::GetCurrentProcessId();
			PROCESSENTRY32W entry{};
			entry.dwSize = sizeof(entry);
			if (::Process32FirstW(snapshot, &entry))
			{
				do
				{
					if (entry.th32ParentProcessID == selfPid && ::_wcsicmp(entry.szExeFile, exeName) == 0)
					{
						++count;
					}
				} while (::Process32NextW(snapshot, &entry));
			}
			::CloseHandle(snapshot);
			return count;
		}
	}  // namespace

	CefPanel::~CefPanel()
	{
		// 先撤销接口实例登记，再挂 CefShutdown（生命周期挂在引擎 Shutdown 上，见 design D1）。
		//
		// 顺序依赖（实测缺陷，2026-12-02）：模块管理器按注册序**逆序**销毁实例
		// （CaModuleManager.cpp 的析构循环），CefWebView 晚于 CSharpHost 注册 ⇒ 本对象先被释放，
		// 而托管侧的关停（CSharpHost 析构 → Host.Shutdown → EditorService → ImGuiEditorShell →
		// CefPanelHost.Shutdown）在其后才跑。不撤销登记时 IsPanelInstanceAlive 仍读到这个已释放
		// 的指针（登记表里存的是裸指针），于是再调 ICefPanel::Destroy 直接 AV：用例判红后的
		// 关停路径以 0xC0000005 退出（三态门控里 no-cef-init / no-vulkan-ext 实测；绿态因为在
		// 用例内就关停过壳体，走不到这条路径）。撤销后 GetInterfaceApi 回 0，
		// C# 侧按「模块已先释放」跳过 Destroy 并写 cef_browser_closed=module-unloaded。
		UnregisterFromScriptHost();
		// The host holds a reference to this panel. Unloading the callback code while
		// OnBeforeClose is outstanding would leave a dangling browser client.
		if (!ShutdownCef())
		{
			Log("E_CEF_CLOSE_TIMEOUT: cannot unload a live browser client");
			std::terminate();
		}
		if (g_activePanel == this)
		{
			g_activePanel = nullptr;
		}
	}

	void CefPanel::SetError(std::string const& error)
	{
		std::lock_guard<std::mutex> guard(mutex_);
		error_ = error;
	}

	castl::string CefPanel::LastError()
	{
		std::lock_guard<std::mutex> guard(mutex_);
		return castl::string((firstFrameError_.empty() ? error_ : firstFrameError_).c_str());
	}

	castl::string CefPanel::CefVersion()
	{
		return castl::string(VersionText().c_str());
	}

	castl::string CefPanel::LastConsoleMessage()
	{
		std::lock_guard<std::mutex> guard(mutex_);
		return castl::string(lastConsoleMessage_.c_str());
	}

	bool CefPanel::HasExternalMemorySupport()
	{
		return consumer_.capabilities().supported;
	}

	void CefPanel::RegisterWithScriptHost()
	{
		if (registered_ || moduleManager_ == nullptr)
		{
			return;
		}
		auto* scriptHost = moduleManager_->GetInstance<cs_script::IScriptHost>();
		if (scriptHost == nullptr)
		{
			return;
		}
		scriptHost->SetInterfaceInstance(kBindingInterfaceIdcef_webview__ICefPanel, nullptr, this);
		moduleManager_->AddInstance<cawindow::IEmbeddedViewInput>(CANAME("EditorPanel"), this);
		registered_ = true;
		g_activePanel = this;
		Log("ICefPanel 已登记成默认实例（编号 %u）", kBindingInterfaceIdcef_webview__ICefPanel);
	}

	void CefPanel::UnregisterFromScriptHost()
	{
		if (registered_ && moduleManager_)
			moduleManager_->RemoveInstance<cawindow::IEmbeddedViewInput>(CANAME("EditorPanel"));
		if (!registered_ || moduleManager_ == nullptr)
		{
			return;
		}
		auto* scriptHost = moduleManager_->GetInstance<cs_script::IScriptHost>();
		if (scriptHost == nullptr)
		{
			return;
		}
		// 登记表存的是裸指针，对象即将析构 ⇒ 必须清掉（GetInterfaceApi 对「要求默认实例」
		// 的接口读不到实例时回 0，托管侧据此跳过 Destroy）。
		scriptHost->SetInterfaceInstance(kBindingInterfaceIdcef_webview__ICefPanel, nullptr, nullptr);
		registered_ = false;
		Log("ICefPanel 默认实例登记已撤销（模块释放）");
	}

	bool CefPanel::ResolveRenderer(std::string& error)
	{
		if (!moduleManager_)
		{
			error = "E_CEF_NO_MODULE_MANAGER";
			return false;
		}
		auto* backend = moduleManager_->GetInstance<graphics_backend::CRenderBackend>();
		auto* threads = moduleManager_->GetInstance<thread_management::CThreadManager>();
		if (!backend || !threads || !consumer_.Initialize(backend, threads->NewScheduler()))
		{
			error = "E_CEF_NO_RENDERER: render backend or scheduler unavailable";
			return false;
		}
		adapterVendorId_ = consumer_.capabilities().vendorId;
		adapterDeviceId_ = consumer_.capabilities().deviceId;
		return true;
	}

	bool CefPanel::Create(int32_t width, int32_t height, castl::string const& url)
	{
		if (host_ != nullptr)
		{
			SetError("E_CEF_ALREADY_CREATED：本进程只允许一个 CEF 面板（v1）");
			return false;
		}
		RegisterWithScriptHost();
		if (EnvText(kGateVariable) == "no-cef-init")
		{
			SetError("E_CEF_GATE_NO_INIT：门控 CASCADED_CEF_GATE=no-cef-init 断开了 CEF 初始化（红态构造）");
			Log("Create 被门控 no-cef-init 拒绝（面板必须显示显式错误态）");
			return false;
		}
		if (width <= 0 || height <= 0)
		{
			SetError("E_CEF_BAD_SIZE：面板尺寸必须为正（" + std::to_string(width) + "x" + std::to_string(height) + "）");
			return false;
		}
		viewWidth_ = width;
		viewHeight_ = height;

		std::string renderError;
		if (!ResolveRenderer(renderError))
		{
			SetError(renderError);
			return false;
		}
		if (!HasExternalMemorySupport())
		{
			SetError("E_CEF_NO_EXTERNAL_MEMORY：后端不支持外部内存导入，CEF 实时纹理不可用（Vulkan 缺 "
			         "VK_KHR_external_memory_win32）");
			return false;
		}

		std::string prepareError;
		if (!PrepareCefDllSearch(prepareError))
		{
			SetError(prepareError);
			return false;
		}
		host_ = new CefHost(*this);
		// 建浏览器前先把视图尺寸写进宿主（GetViewRect 第一次被问就要答对，否则 CEF 按 1×1 建视图）。
		host_->SetViewSize(viewWidth_, viewHeight_);
		std::string initError;
		if (!host_->Initialize(initError))
		{
			SetError(initError);
			host_ = nullptr;
			return false;
		}
		std::string browserError;
		if (!host_->CreateBrowser(Utf8ToWide(std::string(url.c_str())), browserError))
		{
			SetError(browserError);
			host_->Shutdown();
			host_ = nullptr;
			return false;
		}
		destroyed_ = false;
		if (EnvText("CASCADED_CEF_VERIFY_COPY") == "1" && EnvText(kGateVariable) == "close-pending")
		{
			Destroy();
			if (browserClosed_) SetError("E_CEF_EARLY_CLOSE: confirmed OnBeforeClose");
			return false;
		}
		loaded_ = false;
		loadEnded_ = false;
		browserClosed_ = false;
		lastHttpStatus_ = -1;
		Log("面板已创建：尺寸 %dx%d、url=%s、windowless_frame_rate=%d", viewWidth_, viewHeight_, url.c_str(),
		    kWindowlessFrameRate);
		return true;
	}

	void CefPanel::Resize(int32_t width, int32_t height)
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
		// 浏览器没建起来时只改“初始尺寸”（Create 会把它交给 CefHost::SetViewSize）。
		if (host_ != nullptr && !destroyed_)
		{
			host_->SetViewSize(width, height);
		}
		Log("面板视图尺寸跟随内容区：%dx%d", width, height);
	}

	void CefPanel::Pump()
	{
		if (host_ == nullptr || destroyed_)
		{
			return;
		}
		// spec MUST：CefDoMessageLoopWork 并入引擎主循环每帧调用（C# OnFrame → 本方法）。
		CefDoMessageLoopWork();
		DispatchEvents();
	}

	castl::shared_ptr<graphics_backend::GPUTexture> CefPanel::LatestTexture()
	{
		return texture_;
	}

	void CefPanel::SetCallback(uint64_t callbackHandle)
	{
		callbackHandle_ = callbackHandle;
		Log("事件回调句柄=%llu", static_cast<unsigned long long>(callbackHandle));
	}

	ICefPanelCallback* CefPanel::ResolveCallback() const
	{
		if (callbackHandle_ == 0 || moduleManager_ == nullptr)
		{
			return nullptr;
		}
		auto* scriptHost = moduleManager_->GetInstance<cs_script::IScriptHost>();
		if (scriptHost == nullptr)
		{
			return nullptr;
		}
		void* implementation = scriptHost->ResolveReverseInterface(
			kBindingInterfaceIdcef_webview__ICefPanelCallback, callbackHandle_);
		return static_cast<ICefPanelCallback*>(implementation);
	}

	void CefPanel::DispatchEvents()
	{
		std::vector<Event> pending;
		{
			std::lock_guard<std::mutex> guard(mutex_);
			if (events_.empty())
			{
				return;
			}
			pending.swap(events_);
		}
		ICefPanelCallback* callback = ResolveCallback();
		if (callback == nullptr)
		{
			// 没有回调时事件直接丢弃：帧计数/读数仍可从 ICefPanel 轮询（测试路径不依赖回调）。
			return;
		}
		for (Event const& event : pending)
		{
			try
			{
				switch (event.type)
				{
				case kEventFrameReady:
					callback->OnFrameReady(event.value);
					break;
				case kEventLoadEnd:
					callback->OnLoadEnd(event.value);
					break;
				case kEventConsole:
					callback->OnConsoleMessage();
					break;
				default:
					break;
				}
			}
			catch (...)
			{
				// 反向调用穿出异常会打断帧循环；生成的反向桥已捕获用户委托异常（1003），这里只兜底。
				Log("回调分派异常（事件类型 %d），已丢弃", event.type);
			}
		}
	}

	void CefPanel::Destroy()
	{
		if (host_ == nullptr || destroyed_)
		{
			return;
		}
		SetInputFocus(nullptr);
		host_->CloseBrowser();
		browserClosed_ = host_->closed();
		if (!browserClosed_) SetError("E_CEF_CLOSE_TIMEOUT: OnBeforeClose not received");
		destroyed_ = browserClosed_;
		Log("面板已关闭（browser_closed=%d）", browserClosed_ ? 1 : 0);
	}

	void CefPanel::Navigate(castl::string const& url)
	{
		if (host_ == nullptr || host_->browser() == nullptr || url.empty())
		{
			return;
		}
		CefRefPtr<CefFrame> frame = host_->browser()->GetMainFrame();
		if (frame == nullptr)
		{
			Log("Navigate：主框架为空，忽略 url=%s", url.c_str());
			return;
		}
		loaded_ = false;
		loadEnded_ = false;
		lastHttpStatus_ = -1;
		host_->MarkNavigationStarted();
		frame->LoadURL(CefString(std::string(url.c_str())));
		Log("Navigate：%s", url.c_str());
	}

	bool CefPanel::ShutdownCef()
	{
		if (host_ == nullptr)
		{
			return true;
		}
		Log("ShutdownCef 入口：initialized=%d shutdown=%d browser=%d closed=%d", host_->initialized() ? 1 : 0,
		    host_->shutdown_requested() ? 1 : 0, host_->browser_created() ? 1 : 0, host_->closed() ? 1 : 0);
		host_->Shutdown();
		if (host_->initialized())
		{
			SetError("E_CEF_CLOSE_TIMEOUT: OnBeforeClose not received");
			return false;
		}
		Log("ShutdownCef：Shutdown 返回后 initialized=%d browser=%d", host_->initialized() ? 1 : 0,
		    host_->browser_created() ? 1 : 0);
		browserClosed_ = host_->closed();
		host_ = nullptr;
		consumer_.Release();
		texture_.reset();
		Log("CefWebView 进程级关闭完成");
		return true;
	}

	void CefPanel::SetViewVisible(bool visible)
	{
		if (visible_ == visible || destroyed_ || !host_ || !host_->browser()) return;
		auto browser = host_->browser()->GetHost();
		visible_ = visible;
		browser->WasHidden(!visible);
		Log("CEF view visible=%d", visible ? 1 : 0);
		if (visible) browser->Invalidate(PET_VIEW);
	}

	void CefPanel::SetInputFocus(void* hwnd)
	{
		if (inputWindow_ == hwnd) return;
		auto browser = host_ ? host_->browser() : nullptr;
		if (inputWindow_ && mouseFlags_ && browser) browser->GetHost()->SendCaptureLostEvent();
		if (inputWindow_ && composing_)
		{
			if (browser) browser->GetHost()->ImeCancelComposition();
			if (HIMC imc = ImmGetContext(inputWindow_))
			{
				ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
				ImmReleaseContext(inputWindow_, imc);
			}
		}
		composing_ = false;
		mouseFlags_ = 0;
		inputWindow_ = static_cast<HWND>(hwnd);
		if (browser) browser->GetHost()->SetFocus(hwnd != nullptr);
	}

	void CefPanel::SetInputBounds(float x, float y, float width, float height)
	{
		inputX_ = x; inputY_ = y;
		inputWidth_ = width; inputHeight_ = height;
	}

	void CefPanel::UpdateCandidate(CefRect const& caret)
	{
		if (!inputWindow_ || !IsWindow(inputWindow_)) return;
		HIMC context = ImmGetContext(inputWindow_);
		if (!context) return;
		CANDIDATEFORM form{};
		form.dwStyle = CFS_EXCLUDE;
		LONG x = LONG(inputX_ + caret.x * inputWidth_ / viewWidth_);
		LONG y = LONG(inputY_ + caret.y * inputHeight_ / viewHeight_);
		LONG bottom = LONG(inputY_ + (caret.y + caret.height) * inputHeight_ / viewHeight_);
		form.ptCurrentPos = {x, bottom};
		form.rcArea = {x, y, x + 1, bottom};
		ImmSetCandidateWindow(context, &form);
		ImmReleaseContext(inputWindow_, context);
	}

	void CefPanel::SendWindowInput(cawindow::WindowEvent const& e)
	{
		using cawindow::InputKind;
		auto browser = host_ ? host_->browser() : nullptr;
		if (!browser || inputWidth_ <= 0 || inputHeight_ <= 0) return;
		auto host = browser->GetHost();
		uint32_t mods = (e.mods & 1 ? EVENTFLAG_SHIFT_DOWN : 0) |
			(e.mods & 2 ? EVENTFLAG_CONTROL_DOWN : 0) | (e.mods & 4 ? EVENTFLAG_ALT_DOWN : 0) |
			(e.mods & 8 ? EVENTFLAG_COMMAND_DOWN : 0);
		CefMouseEvent pointer{};
		pointer.x = int((e.x - inputX_) * viewWidth_ / inputWidth_);
		pointer.y = int((e.y - inputY_) * viewHeight_ / inputHeight_);
		pointer.modifiers = mods | mouseFlags_;
		CefKeyEvent key{};
		key.modifiers = mods;
		switch (e.kind)
		{
		case InputKind::Move: host->SendMouseMoveEvent(pointer, false); break;
		case InputKind::Enter: if (!e.action) host->SendMouseMoveEvent(pointer, true); break;
		case InputKind::Button:
		{
			if (e.key < 0 || e.key > 2) break;
			static constexpr uint32_t flags[] = {EVENTFLAG_LEFT_MOUSE_BUTTON, EVENTFLAG_RIGHT_MOUSE_BUTTON, EVENTFLAG_MIDDLE_MOUSE_BUTTON};
			static constexpr cef_mouse_button_type_t buttons[] = {MBT_LEFT, MBT_RIGHT, MBT_MIDDLE};
			bool const down = e.action != 0;
			if (down) mouseFlags_ |= flags[e.key]; else mouseFlags_ &= ~flags[e.key];
			pointer.modifiers = mods | mouseFlags_;
			int const clickCount = ResolveMouseClickCount(e.key, pointer.x, pointer.y, down);
			host->SendMouseClickEvent(pointer, buttons[e.key], !down, clickCount);
			break;
		}
		case InputKind::Wheel:
			host->SendMouseWheelEvent(pointer, int(e.dx * WHEEL_DELTA), int(e.dy * WHEEL_DELTA));
			break;
		case InputKind::Key:
		{
			UINT scan = e.scan & 0xff;
			if (e.scan & 0x100) scan |= 0xe000;
			key.windows_key_code = MapVirtualKeyExW(scan, MAPVK_VSC_TO_VK_EX, GetKeyboardLayout(0));
			key.native_key_code = int(1u | (unsigned(e.scan & 0x1ff) << 16) |
				(e.action == 0 ? 0xc0000000u : e.action == 2 ? 0x40000000u : 0u));
			key.type = e.action ? KEYEVENT_RAWKEYDOWN : KEYEVENT_KEYUP;
			host->SendKeyEvent(key);
			break;
		}
		case InputKind::Character:
		{
			auto send = [&](int unit) {
				key.type = KEYEVENT_CHAR; key.windows_key_code = unit;
				key.character = key.unmodified_character = static_cast<char16_t>(unit);
				host->SendKeyEvent(key);
			};
			if (e.key <= 0xffff) send(e.key);
			else { int cp = e.key - 0x10000; send(0xd800 + (cp >> 10)); send(0xdc00 + (cp & 1023)); }
			break;
		}
		case InputKind::Compose:
		{
			composing_ = true;
			std::vector<CefCompositionUnderline> underlines;
			if (!e.text.empty())
			{
				CefCompositionUnderline line{};
				line.range = CefRange(0, static_cast<uint32_t>(e.text.size()));
				line.color = 0xff303030;
				underlines.push_back(line);
			}
			int caret = std::clamp(e.caret, 0, static_cast<int>(e.text.size()));
			CefRange selection(caret, caret);
			if (e.selectionBegin >= 0 && e.selectionEnd >= e.selectionBegin && size_t(e.selectionEnd) <= e.text.size())
				selection = CefRange(e.selectionBegin, e.selectionEnd);
			host->ImeSetComposition(CefString(e.text), underlines, CefRange::InvalidRange(), selection);
			break;
		}
		case InputKind::Commit:
			host->ImeCommitText(CefString(e.text), CefRange::InvalidRange(), 0);
			composing_ = false;
			break;
		case InputKind::Cancel:
			if (composing_) host->ImeCancelComposition();
			composing_ = false;
			break;
		default: break;
		}
	}

	int CefPanel::ResolveMouseClickCount(int button, int x, int y, bool down)
	{
		if (!down)
		{
			return lastClickCount_ > 0 ? lastClickCount_ : 1;
		}
		uint64_t const now = GetTickCount64();
		uint64_t const maxTime = static_cast<uint64_t>(GetDoubleClickTime());
		int const maxDx = std::max(4, GetSystemMetrics(SM_CXDOUBLECLK) / 2);
		int const maxDy = std::max(4, GetSystemMetrics(SM_CYDOUBLECLK) / 2);
		bool const withinTime = lastClickTimeMs_ != 0 && (now - lastClickTimeMs_) <= maxTime;
		bool const withinDist = std::abs(x - lastClickX_) <= maxDx && std::abs(y - lastClickY_) <= maxDy;
		if (button == lastClickButton_ && withinTime && withinDist)
		{
			lastClickCount_ = (lastClickCount_ % 3) + 1;
		}
		else
		{
			lastClickCount_ = 1;
		}
		lastClickButton_ = button;
		lastClickX_ = x;
		lastClickY_ = y;
		lastClickTimeMs_ = now;
		return lastClickCount_;
	}

	void CefPanel::SendMouseMove(float x, float y)
	{
		if (host_ == nullptr || host_->browser() == nullptr)
		{
			return;
		}
		CefMouseEvent event{};
		event.x = static_cast<int>(x);
		event.y = static_cast<int>(y);
		event.modifiers = 0;
		host_->browser()->GetHost()->SendMouseMoveEvent(event, false);
	}

	void CefPanel::SendMouseClick(float x, float y, int32_t button, bool down)
	{
		if (host_ == nullptr || host_->browser() == nullptr)
		{
			return;
		}
		CefMouseEvent event{};
		event.x = static_cast<int>(x);
		event.y = static_cast<int>(y);
		event.modifiers = 0;
		cef_mouse_button_type_t buttonType = MBT_LEFT;
		if (button == 1)
		{
			buttonType = MBT_RIGHT;
		}
		else if (button == 2)
		{
			buttonType = MBT_MIDDLE;
		}
		int const clickCount = ResolveMouseClickCount(button, event.x, event.y, down);
		host_->browser()->GetHost()->SendMouseClickEvent(event, buttonType, !down, clickCount);
	}

	void CefPanel::SendMouseWheel(float x, float y, int32_t deltaY)
	{
		if (host_ == nullptr || host_->browser() == nullptr)
		{
			return;
		}
		CefMouseEvent event{};
		event.x = static_cast<int>(x);
		event.y = static_cast<int>(y);
		event.modifiers = 0;
		host_->browser()->GetHost()->SendMouseWheelEvent(event, 0, deltaY);
	}

	bool CefPanel::GetAdapterIds(uint32_t* vendorId, uint32_t* deviceId)
	{
		if (vendorId) *vendorId = adapterVendorId_;
		if (deviceId) *deviceId = adapterDeviceId_;
		return adapterVendorId_ != 0;
	}

	void CefPanel::OnHostAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth,
	                                      uint32_t codedHeight)
	{
		std::string error;
		bool copied = false;
		try
		{
			auto* recorder = moduleManager_->GetInstance<ICefFrameRecorder>(CANAME("FrameRecorder"));
			copied = consumer_.OnAcceleratedPaint(cefFormat, sharedHandle, codedWidth, codedHeight, recorder, error);
		}
		catch (std::exception const& ex)
		{
			error = std::string("E_CEF_TRANSFER: ") + ex.what();
		}
		if (!copied)
		{
			{
				std::lock_guard<std::mutex> guard(mutex_);
				error = "callback #" + std::to_string(consumer_.callback_count()) + ": " + error;
				if (firstFrameError_.empty()) firstFrameError_ = error;
			}
			// 任一帧失败必须报原始错误码 + 帧号（spec）；这里带帧号。
			Log("帧失败（回调 #%d）：%s", consumer_.callback_count(), error.c_str());
			return;
		}
		{
			std::lock_guard<std::mutex> guard(mutex_);
			texture_ = consumer_.target();
			publishedDescriptor_ = consumer_.descriptor();
			events_.push_back(Event{kEventFrameReady, ++publishedFrames_, std::string()});
		}
	}

	void CefPanel::OnHostCpuPaint(void const* buffer, int width, int height)
	{
		(void)buffer;
		(void)width;
		(void)height;
		consumer_.OnCpuPaint();
		if (consumer_.cpu_paint_count() == 1)
		{
			Log("收到 CPU OnPaint 回调（共享纹理通路异常时的兜底路径；正常应为 0）");
		}
	}

	void CefPanel::OnHostLoadEnd(int httpStatus)
	{
		loadEnded_ = true;
		loaded_ = true;
		lastHttpStatus_ = httpStatus;
		std::lock_guard<std::mutex> guard(mutex_);
		events_.push_back(Event{kEventLoadEnd, httpStatus, std::string()});
	}

	void CefPanel::OnHostLoadError(int errorCode, std::string const& errorText)
	{
		SetError("E_CEF_LOAD：加载失败 code=" + std::to_string(errorCode) + " text=" + errorText);
	}

	void CefPanel::OnHostConsoleMessage(std::string const& message)
	{
		std::lock_guard<std::mutex> guard(mutex_);
		lastConsoleMessage_ = message;
		events_.push_back(Event{kEventConsole, 0, message});
	}

	void CefPanel::OnHostRenderTerminated(int status, int errorCode, std::string const& errorText)
	{
		SetError("E_CEF_RENDER_TERMINATED：status=" + std::to_string(status) + " code=" +
		         std::to_string(errorCode) + " error=" + errorText);
	}
}  // namespace cef_webview

// ---- 生命周期测量入口（4.4；spike 修订 19/20 的取点口径）----
// CEF 的关闭原本只在模块析构（引擎 Shutdown）里发生，进程退出路径上测不到「CefShutdown 后的句柄」。
// 这两个导出让用例显式关 CEF 并在同一进程里取点：句柄数 + CEF 子进程数（同 exe 名的直接子进程）。
extern "C" __declspec(dllexport) int CefWebViewShutdownCef()
{
	if (cef_webview::g_activePanel == nullptr)
	{
		return 0;
	}
	return cef_webview::g_activePanel->ShutdownCef() ? 1 : 0;
}

extern "C" __declspec(dllexport) int CefWebViewLifecycleSnapshot(unsigned long* handles, int* children)
{
	DWORD handleCount = 0;
	if (::GetProcessHandleCount(::GetCurrentProcess(), &handleCount) == FALSE)
	{
		return 0;
	}
	if (handles != nullptr)
	{
		*handles = static_cast<unsigned long>(handleCount);
	}
	if (children != nullptr)
	{
		*children = cef_webview::CountCefChildProcesses();
	}
	return 1;
}

