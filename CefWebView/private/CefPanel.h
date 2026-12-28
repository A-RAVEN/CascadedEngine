#pragma once
// CefPanel：ICefPanel 的产品实现（cef-realtime-web-panel 1.1 / 2.1 / 3.1）。
//
// 所有者关系：CefWebView 模块持有一个 CefPanel（模块级单例，v1 只允许一个面板），并在模块
// link 阶段把**默认实例**登记给 CSharpHost（C# 侧经 get_interface_api 取到 ICefPanel 表）。
//
// 每帧路径（主线程）：
//   C# OnFrame → ICefPanel::Pump() → CefDoMessageLoopWork → CEF 回调（OnAcceleratedPaint）
//     → FrameConsumer 校验来源并通过 GPUGraph 复制到面板目标，确认本图完成
//     → 记事件 → Pump 末尾把事件分派给 ICefPanelCallback（C#）
//
// 门控：CASCADED_CEF_GATE=no-cef-init 时 `Create` 必须失败并写点名错误（面板显式错误态，非黑图）。

#include "CefCommon.h"
#include "CefHost.h"
#include "FrameConsumer.h"
#include <CefWebView/ICefPanel.h>
#include <CefWebView/ICefWindowInput.h>

#include <CACore/CAModuleManager.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cef_webview
{
	class CefPanel final : public ICefPanel, public ICefWindowInput
	{
	public:
		CefPanel() = default;
		~CefPanel() override;

		/// 模块 link 阶段注入（CefWebView 模块的 Init；`CA_MODULE_INSTANCE` 的 linkable 概念按这个名字调）。
		void Init(cacore::IModuleManager* moduleManager)
		{
			moduleManager_ = moduleManager;
			RegisterWithScriptHost();
		}
		void SetModuleManager(cacore::IModuleManager* moduleManager) { moduleManager_ = moduleManager; }
		/// 把本面板登记成 ICefPanel 的默认实例（幂等）。
		void RegisterWithScriptHost();
		/// 撤销默认实例登记（模块释放时调；理由见 CefPanel.cpp 的析构注释）。
		void UnregisterFromScriptHost();

		// ---- ICefPanel ----
		bool Create(int32_t width, int32_t height, castl::string const& url) override;
		void Destroy() override;
		void Resize(int32_t width, int32_t height) override;
		int32_t ViewWidth() override { return viewWidth_; }
		int32_t ViewHeight() override { return viewHeight_; }
		void Navigate(castl::string const& url) override;
		void Pump() override;
		castl::shared_ptr<graphics_backend::GPUTexture> LatestTexture() override;
		void SetCallback(uint64_t callbackHandle) override;
		int32_t ViewId() const override { return 1; } // CefPanelHost.SceneId
		void SetViewVisible(bool visible) override;
		void SetInputFocus(void* hwnd) override;
		void SetInputBounds(float x, float y, float width, float height) override;
		void SendWindowInput(cawindow::WindowEvent const& event) override;
		void UpdateCandidate(CefRect const& caret);
		void SendMouseMove(float x, float y) override;
		void SendMouseClick(float x, float y, int32_t button, bool down) override;
		void SendMouseWheel(float x, float y, int32_t deltaY) override;
		int32_t FrameCount() override { return publishedFrames_; }
		int32_t CallbackCount() override { return consumer_.callback_count(); }
		int32_t CpuPaintCount() override { return consumer_.cpu_paint_count(); }
		int32_t CallbackP95Microseconds() override { return static_cast<int32_t>(consumer_.p95_microseconds()); }
		int32_t WindowlessFrameRate() override { return kWindowlessFrameRate; }
		int32_t TextureWidth() override { return static_cast<int32_t>(publishedDescriptor_.width); }
		int32_t TextureHeight() override { return static_cast<int32_t>(publishedDescriptor_.height); }
		bool Loaded() override { return loaded_; }
		int32_t LastHttpStatus() override { return lastHttpStatus_; }
		uint32_t AdapterVendorId() override { return adapterVendorId_; }
		uint32_t AdapterDeviceId() override { return adapterDeviceId_; }
		uint32_t TextureAdapterVendorId() override { return publishedDescriptor_.adapterVendorId; }
		uint32_t TextureAdapterDeviceId() override { return publishedDescriptor_.adapterDeviceId; }
		bool HasExternalMemorySupport() override;
		bool BrowserClosed() override { return browserClosed_; }
		castl::string CefVersion() override;
		castl::string LastConsoleMessage() override;
		castl::string LastError() override;

		// ---- CefHost 事件入口（主线程，CEF 回调里）----
		void OnHostAcceleratedPaint(int cefFormat, HANDLE sharedHandle, uint32_t codedWidth, uint32_t codedHeight);
		void OnHostCpuPaint(void const* buffer, int width, int height);
		void OnHostLoadEnd(int httpStatus);
		void OnHostLoadError(int errorCode, std::string const& errorText);
		void OnHostConsoleMessage(std::string const& message);
		void OnHostRenderTerminated(int status, int errorCode, std::string const& errorText);
		bool GetAdapterIds(uint32_t* vendorId, uint32_t* deviceId);

		/// 模块释放时调用（挂 CefShutdown；幂等）。
		bool ShutdownCef();

	private:
		void SetError(std::string const& error);
		bool ResolveRenderer(std::string& error);
		int ResolveMouseClickCount(int button, int x, int y, bool down);
		void DispatchEvents();
		ICefPanelCallback* ResolveCallback() const;

		struct Event
		{
			int type = 0;  // 1 = frame ready, 2 = load end, 3 = console
			int32_t value = 0;
			std::string text;
		};

		cacore::IModuleManager* moduleManager_ = nullptr;
		// CEF 侧以引用计数持有本对象（CefApp / GetBrowserProcessHandler 都把 this 交给 CEF）：
		// 必须用 CefRefPtr 而不是 unique_ptr，否则 CEF 在 CefShutdown 里把计数降到 0 时 `delete this`，
		// 宿主再 delete 一次 = 双重释放（实测崩溃：~CefHost 里写 vtable 就 AV，
		// crash_20261202_174425.dmp）。CefRefPtr 让 CEF 与宿主各持一份计数，谁最后放手谁删除。
		CefRefPtr<CefHost> host_;
		FrameConsumer consumer_;
		uint64_t callbackHandle_ = 0;
		mutable std::mutex mutex_;
		std::vector<Event> events_;
		std::string error_;
		std::string firstFrameError_;
		FrameDescriptor publishedDescriptor_{};
		std::string lastConsoleMessage_;
		castl::shared_ptr<graphics_backend::GPUTexture> texture_;
		bool registered_ = false;
		bool destroyed_ = false;
		bool loadEnded_ = false;
		bool loaded_ = false;
		bool browserClosed_ = false;
		int32_t publishedFrames_ = 0;
		int32_t lastHttpStatus_ = -1;
		uint32_t adapterVendorId_ = 0;
		uint32_t adapterDeviceId_ = 0;
		HWND inputWindow_{};
		float inputX_{}, inputY_{}, inputWidth_{1}, inputHeight_{1};
		uint32_t mouseFlags_{};
		bool composing_{};
		bool visible_ = true;
		int32_t viewWidth_ = 1;
		int32_t viewHeight_ = 1;
		int lastClickButton_ = -1;
		int lastClickX_ = 0;
		int lastClickY_ = 0;
		int lastClickCount_ = 0;
		uint64_t lastClickTimeMs_ = 0;
	};
}  // namespace cef_webview
