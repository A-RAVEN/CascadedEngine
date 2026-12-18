#pragma once
// Vulkan 侧的 CEF 帧落点（cef-realtime-web-panel 2.2 / design D2）：**非绑定面**，不进
// CODEGEN_ANNOTATED。实现在 Vulkan 模块里的原因与 D3D12 侧相同：拷贝必须发生在引擎自己的
// VkDevice/队列上，目标纹理才是后端能采样的 GPUTexture。
//
// 参数组合照抄 cef-accelerated-osr-spike 的 Vulkan 通路（evidence/4.1-vulkan.txt，spike 实测通过）：
//   * 设备创建**先 `DeviceHasExtension` 探测** `VK_KHR_external_memory_win32` 再请求（缺扩展 →
//     不请求 + 本类 `HasExternalMemorySupport()` 为假 + 面板显式错误态，其它功能不受影响）；
//   * 每帧新建源镜像并用 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT` 导入共享句柄
//     （dedicated 分配 + `vkGetMemoryWin32HandlePropertiesKHR` 的 memoryTypeBits 与镜像要求求交）；
//   * 源从 `VK_IMAGE_LAYOUT_GENERAL` + `VK_QUEUE_FAMILY_EXTERNAL` 所有权转移进来，拷完转回；
//   * 目标 pooled 复用（`CreateGPUTexture` 的 VulkanTexture），拷完留在 SHADER_READ_ONLY_OPTIMAL，
//     并同步引擎的 layout/资源状态记录（否则 graph 下一次为采样发屏障会拿旧 layout 与实际对不上）；
//   * 自有 command pool / command buffer / fence，回调内提交并等完成（契约：打开→拷贝→等完成）。
#include <CefWebView/ICefFrameSink.h>

#include <Utils/VulkanIncludes.h>

#include <d3d11.h>

#include <memory>
#include <string>

namespace graphics_backend
{
	class RenderBackend_Vulkan;
	class VulkanTexture;

	/// 设备创建时是否真的启用了 `VK_KHR_external_memory_win32`（探测通过且未被门控关掉）。
	/// 由 `RenderBackend_Vulkan::Init` 写、本模块的帧落点读——**单一事实源**，避免探测与使用两处漂移。
	bool VulkanCefExternalMemoryRequested();

	/// 只允许 `RenderBackend_Vulkan::Init` 调（设备创建时写一次）。
	void SetVulkanCefExternalMemoryRequested(bool requested);

	class VulkanCefFrameSink final : public ICefFrameSink
	{
	public:
		explicit VulkanCefFrameSink(RenderBackend_Vulkan* backend);
		~VulkanCefFrameSink() override;

		bool GetAdapterIds(uint32_t* vendorId, uint32_t* deviceId) override;
		bool CopyFrame(uint64_t sharedHandle, CefFrameTextureDesc& desc, CefFrameCopyProbe* probe,
	                                  char* error,
		               uint32_t errorCapacity) override;
		castl::shared_ptr<GPUTexture> TargetTexture() const override { return m_Target; }
		bool HasExternalMemorySupport() const override { return m_ExternalMemorySupported; }
		void Release() override;
		char const* LastError() const override { return m_LastError.c_str(); }

	private:
		bool EnsureDeviceObjects(std::string& error);
		bool EnsureTarget(uint32_t width, uint32_t height, vk::Format format, std::string& error);
		bool SubmitAndWait(std::string& error);
		bool Fail(std::string message)
		{
			m_LastError = std::move(message);
			return false;
		}

		RenderBackend_Vulkan* m_Backend = nullptr;
		std::string m_LastError;
		bool m_ExternalMemorySupported = false;
		bool m_SourceFlagLogged = false;

		vk::CommandPool m_CommandPool;
		vk::CommandBuffer m_CommandBuffer;
		vk::Fence m_Fence;
		uint32_t m_QueueFamily = 0;

		PFN_vkGetMemoryWin32HandlePropertiesKHR m_GetMemoryWin32HandleProperties = nullptr;

		castl::shared_ptr<GPUTexture> m_Target;
		GPUTexture* m_TargetRaw = nullptr;
		VulkanTexture* m_TargetTexture = nullptr;
		uint32_t m_TargetWidth = 0;
		uint32_t m_TargetHeight = 0;
		int32_t m_TargetFormat = 0;
	};

	class VulkanCefFrameSinkProvider final : public ICefFrameSinkProvider
	{
	public:
		explicit VulkanCefFrameSinkProvider(RenderBackend_Vulkan* backend);
		~VulkanCefFrameSinkProvider() override;

		ICefFrameSink* GetCefFrameSink() override;

	private:
		RenderBackend_Vulkan* m_Backend = nullptr;
		std::unique_ptr<VulkanCefFrameSink> m_Sink;
	};
}  // namespace graphics_backend
