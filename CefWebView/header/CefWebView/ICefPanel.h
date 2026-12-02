#pragma once
// CEF 实时网页面板的绑定门面（cef-realtime-web-panel 任务 3.1 / design D3）。
//
// 门面形状 = 生成器的输入形状：**C++ 接口类 + CA_BIND**（正向：引擎实现、C# 调），回调一侧是
// **CA_BIND_REVERSE**（反向：C# 实现、引擎调）。纯 C 函数表是生成器的**产物**，不是输入。
//
// 形状约定（全部落在生成器现有投影矩阵里，本批不改生成器）：
//   * `castl::string const&` 入参走 UTF-8 两段；`castl::string` 返回值同理；
//   * `bool` / `int32_t` / `uint64_t` 按各自宽度过界；`float` 入参是矩阵里"本来就同名"的形状；
//   * `castl::shared_ptr<GPUTexture>` 返回投影成托管 `GPUTexture` 对象（SceneView 的入参就是它）。
//
// 线程边界（spec MUST）：所有方法只在**引擎主线程**调用；CEF 回调在 `Pump()` 内被分派回主线程，
// 不回放到 CEF 的渲染线程。
//
// 面板生命周期：`Create` 一次只允许一个实例（v1 不做多面板，proposal「不做什么」）；`Destroy`
// 关浏览器；CEF 进程级初始化/关闭由实现模块管（挂引擎 Shutdown，见 CefWebView 模块）。
#include <CodeGenMeta.h>
#include <CASTL/CAString.h>
#include <CASTL/CASharedPtr.h>
#include <GPUTexture.h>
#include <stdint.h>

namespace cef_webview
{
	/// 面板事件回调（C# 实现）。三个方法都是**主线程**、在 `ICefPanel::Pump()` 返回前被调。
	CA_BIND_REVERSE()
	class ICefPanelCallback
	{
	public:
		virtual ~ICefPanelCallback() {}

		/// 一帧被成功拷进后端纹理（frameIndex 从 1 开始，等于 `FrameCount()` 的当前值）。
		virtual void OnFrameReady(int32_t frameIndex) = 0;

		/// 主框架加载结束（httpStatus = HTTP 状态码；file:// 页面是 0）。
		virtual void OnLoadEnd(int32_t httpStatus) = 0;

		/// 页面 console 消息到达（文本经 `ICefPanel::LastConsoleMessage()` 取；反向参数位置不收
		/// `castl::string const&` —— 生成器明确拒绝，见 3.1 的实测）。
		virtual void OnConsoleMessage() = 0;
	};

	CA_BIND()
	class ICefPanel
	{
	public:
		virtual ~ICefPanel() {}

		/**
		 * 建浏览器（CEF 进程级初始化在这里懒做一次）。
		 * 失败返回 false，原因由 `LastError()` 给出（面板据此显示显式错误态，不许黑图）。
		 * width×height 是**首帧前的初始视图尺寸**（调用方传主窗尺寸，真正的尺寸由面板内容区
		 * 在首帧 Draw 后经 `Resize` 收敛；spec：视图尺寸 MUST 跟随面板内容区，不写死分辨率）。
		 */
		virtual bool Create(int32_t width, int32_t height, castl::string const& url) = 0;

		/// 关浏览器（幂等）。CEF 进程级关闭见模块 Release。
		virtual void Destroy() = 0;

		/**
		 * 视图尺寸跟随面板内容区（cef-realtime-web-panel 3.3 / spec MUST）：宽高是**物理像素**，
		 * 内部转成 `CefBrowserHost::WasResized()`；纹理随之为内容区宽高比，显示端因此 1:1。
		 * 尺寸未变时零行为；建浏览器之前调用只改初始尺寸。
		 */
		virtual void Resize(int32_t width, int32_t height) = 0;

		/// 当前 CEF 视图宽（物理像素；测试与读数按它换算页内坐标，**不写死 1280×720**）。
		virtual int32_t ViewWidth() = 0;
		virtual int32_t ViewHeight() = 0;

		/// 在主框架导航到新 URL（测试与壳的页面切换用；空串忽略）。
		virtual void Navigate(castl::string const& url) = 0;

		/// 每帧一次：泵 CEF 消息循环并把回调事件分派给 `ICefPanelCallback`（主线程）。
		virtual void Pump() = 0;

		/// 最近一帧的后端纹理（未就绪返回空；对象由后端持有，C# 只借用）。
		virtual castl::shared_ptr<graphics_backend::GPUTexture> LatestTexture() = 0;

		/// 注册事件回调（C# 侧经生成的 `Create` 拿强句柄后传进来；0 = 清空）。
		virtual void SetCallback(uint64_t callbackHandle) = 0;

		// ---- CEF 原生鼠标输入（坐标是**视图坐标**，0..width / 0..height；键盘/IME 不在本期）----
		virtual void SendMouseMove(float x, float y) = 0;
		virtual void SendMouseClick(float x, float y, int32_t button, bool down) = 0;
		virtual void SendMouseWheel(float x, float y, int32_t deltaY) = 0;

		// ---- 读数（测试与壳的断言用；全部是本帧/累计值，不返回指针）----
		virtual int32_t FrameCount() = 0;        ///< 成功拷进纹理的帧数
		virtual int32_t CallbackCount() = 0;     ///< OnAcceleratedPaint 回调总数（含失败）
		virtual int32_t CpuPaintCount() = 0;     ///< CPU OnPaint 回调数（加速通路正常时应为 0）
		virtual int32_t CallbackP95Microseconds() = 0;  ///< 回调内"打开+拷贝+等完成" p95（微秒）
		virtual int32_t WindowlessFrameRate() = 0;       ///< 显式设置的 windowless_frame_rate（60）
		virtual int32_t TextureWidth() = 0;
		virtual int32_t TextureHeight() = 0;
		virtual bool Loaded() = 0;
		virtual int32_t LastHttpStatus() = 0;
		virtual uint32_t AdapterVendorId() = 0;
		virtual uint32_t AdapterDeviceId() = 0;
		/// CEF 纹理**实际**落的那张适配器（由 D3D11 打开共享句柄读出；与上面两个应相等 —— spec 场景）。
		virtual uint32_t TextureAdapterVendorId() = 0;
		virtual uint32_t TextureAdapterDeviceId() = 0;
		virtual bool HasExternalMemorySupport() = 0;
		virtual bool BrowserClosed() = 0;
		virtual castl::string CefVersion() = 0;   ///< 编译期版本串（158.0.6）
		virtual castl::string LastConsoleMessage() = 0;  ///< 最近一条 console 消息（UTF-8；未有过为空串）
		virtual castl::string LastError() = 0;
	};
}  // namespace cef_webview
