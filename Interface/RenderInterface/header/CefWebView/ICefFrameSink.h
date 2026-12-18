#pragma once
// CEF 帧落点的**非绑定面**原生接口（cef-realtime-web-panel 任务 2.1/2.2）。
//
// 为什么单独一个头、且**没有 CA_BIND**：`GPUTexture` / `CRenderBackend` 在可绑定面上
// （interface-ids.lock 编号 6 / 3），给它们加"从共享句柄拷入"的方法会重生成绑定产物；
// 这个能力只有 C++ 模块之间用（CefWebView → 具体后端），不需要过托管边界。CodeGen 完全看不到它。
//
// 谁实现：各渲染后端模块（`graphics_backend::RenderBackend_D3D12` / `RenderBackend_Vulkan`）。
//   拷贝必须发生在**引擎自己的设备与队列**上，目标纹理才是后端能采样的 GPUTexture（design D2）。
// 谁使用：`CefWebView` 模块的 `FrameConsumer`（每帧 OnAcceleratedPaint 里调）。
// 与 RenderInterface 的 CreateGPUTexture 一样，目标引用使用同一个引擎控制块。
#include <GPUTexture.h>
#include <CASTL/CASharedPtr.h>

#include <cstdint>

namespace graphics_backend
{
	// Vulkan 由查询设备填入；D3D12 直接用已打开的源资源返回实际形态。
	struct CefFrameTextureDesc
	{
		uint32_t width = 0;
		uint32_t height = 0;
		int32_t dxgiFormat = 0;
		uint32_t mipLevels = 0;
		uint32_t arraySize = 0;
		uint32_t sampleCount = 0;
		uint32_t miscFlags = 0;
		uint32_t adapterVendorId = 0;
		uint32_t adapterDeviceId = 0;
		uint64_t adapterLuid = 0;
		int32_t cefColorType = -1;
	};

	// TestCefWebPanel only. Compare the scaled barcode row on the same submission.
	struct CefFrameCopyProbe
	{
		bool omitCopy = false;
		bool matched = false;
		static uint32_t Row(uint32_t height) { return (height + 9u) / 18u; }
	};

	class ICefFrameSink
	{
	public:
		/** 后端设备对应的适配器 vendor/device id（CEF 的 --gpu-vendor-id/--gpu-device-id 用它钉死）。 */
		virtual bool GetAdapterIds(uint32_t* vendorId, uint32_t* deviceId) = 0;

		/**
		 * 把这一帧的共享句柄拷进后端的 pooled 目标纹理（必要时先建/重建目标）。返回 false 时
		 * `error` 里是点名原因的 UTF-8 文本（帧号由调用方补）。
		 * 契约：每帧重开句柄（绝不按句柄缓存）；D3D12 用 OpenSharedHandle 直开、源全程 COMMON；
		 * Vulkan 用 D3D11_TEXTURE 导入 + dedicated 分配；两条路都在回调内等到 GPU 完成。
		 */
		virtual bool CopyFrame(uint64_t sharedHandle, CefFrameTextureDesc& desc, CefFrameCopyProbe* probe,
	                                  char* error,
		                       uint32_t errorCapacity) = 0;

		/** 最近一次成功拷贝的目标纹理（后端持有；未成功过返回空）。 */
		virtual castl::shared_ptr<GPUTexture> TargetTexture() const = 0;
		virtual bool ReadsSourceDescriptor() const { return false; }
		// Updated only after the backend confirms the copy fence.
		uint64_t CompletedCopies() const { return completedCopies_; }

		/** 后端设备是否支持外部内存导入（D3D12 恒真；Vulkan 看 VK_KHR_external_memory_win32）。 */
		virtual bool HasExternalMemorySupport() const = 0;

		/** 释放目标纹理与后端侧资源（幂等；后端 Release 时也会调）。 */
		virtual void Release() = 0;

		/** 最近一次失败原因（UTF-8，指向内部存储）。 */
		virtual char const* LastError() const = 0;

	protected:
		virtual ~ICefFrameSink() = default;
		uint64_t completedCopies_{};
	};

	class ICefFrameSinkProvider
	{
	public:
		/** 懒创建并返回本后端的帧落点；设备未初始化时返回空指针。 */
		virtual ICefFrameSink* GetCefFrameSink() = 0;

	protected:
		virtual ~ICefFrameSinkProvider() = default;
	};
}  // namespace graphics_backend
