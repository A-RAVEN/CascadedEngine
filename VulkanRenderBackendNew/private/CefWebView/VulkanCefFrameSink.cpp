#include "VulkanCefFrameSink.h"

#include <RenderBackend_Vulkan.h>
#include <VulkanObjects/VulkanTexture.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace graphics_backend
{
	namespace
	{
		// 启用状态由 RenderBackend_Vulkan::Init 在设备创建时写一次（探测 + 门控）。
		bool g_CefExternalMemoryRequested = false;

		std::string VkResultText(VkResult result)
		{
			char buffer[48] = {};
			std::snprintf(buffer, sizeof(buffer), "VkResult=%d", static_cast<int>(result));
			return buffer;
		}

		void CopyError(char* destination, uint32_t capacity, std::string const& text)
		{
			if (destination == nullptr || capacity == 0)
			{
				return;
			}
			const size_t count = (text.size() < capacity - 1) ? text.size() : capacity - 1;
			std::memcpy(destination, text.data(), count);
			destination[count] = '\0';
		}

		bool ToVkFormat(int32_t dxgiFormat, vk::Format& out)
		{
			switch (static_cast<DXGI_FORMAT>(dxgiFormat))
			{
			case DXGI_FORMAT_B8G8R8A8_UNORM:
				out = vk::Format::eB8G8R8A8Unorm;
				return true;
			case DXGI_FORMAT_R8G8B8A8_UNORM:
				out = vk::Format::eR8G8B8A8Unorm;
				return true;
			default:
				return false;
			}
		}

		vk::ImageSubresourceRange ColorRange()
		{
			vk::ImageSubresourceRange range;
			range.aspectMask = vk::ImageAspectFlagBits::eColor;
			range.baseMipLevel = 0;
			range.levelCount = 1;
			range.baseArrayLayer = 0;
			range.layerCount = 1;
			return range;
		}
	}  // namespace

	bool VulkanCefExternalMemoryRequested()
	{
		return g_CefExternalMemoryRequested;
	}

	void SetVulkanCefExternalMemoryRequested(bool requested)
	{
		g_CefExternalMemoryRequested = requested;
	}

	VulkanCefFrameSink::VulkanCefFrameSink(RenderBackend_Vulkan* backend) : m_Backend(backend)
	{
		m_ExternalMemorySupported = VulkanCefExternalMemoryRequested();
	}

	VulkanCefFrameSink::~VulkanCefFrameSink()
	{
		Release();
	}

	bool VulkanCefFrameSink::GetAdapterIds(uint32_t* vendorId, uint32_t* deviceId)
	{
		if (m_Backend == nullptr || !m_Backend->GetVulkanPhysicalDevice())
		{
			return false;
		}
		vk::PhysicalDeviceProperties properties = m_Backend->GetVulkanPhysicalDevice().getProperties();
		if (vendorId != nullptr)
		{
			*vendorId = properties.vendorID;
		}
		if (deviceId != nullptr)
		{
			*deviceId = properties.deviceID;
		}
		return true;
	}

	bool VulkanCefFrameSink::EnsureDeviceObjects(std::string& error)
	{
		if (m_CommandPool && m_CommandBuffer && m_Fence && m_GetMemoryWin32HandleProperties)
		{
			return true;
		}
		if (m_Backend == nullptr || !m_Backend->GetVulkanDevice())
		{
			error = "E_CEF_VULKAN_NO_DEVICE：Vulkan 设备未初始化";
			return false;
		}
		vk::Device const device = m_Backend->GetVulkanDevice();
		int family = m_Backend->GetQueueContext().GetGraphicsQueueFamily();
		if (family < 0)
		{
			error = "E_CEF_VULKAN_NO_QUEUE：后端没有图形队列族（CEF 拷贝无处提交）";
			return false;
		}
		m_QueueFamily = static_cast<uint32_t>(family);
		try
		{
			m_GetMemoryWin32HandleProperties = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
				device.getProcAddr("vkGetMemoryWin32HandlePropertiesKHR"));
			if (!m_GetMemoryWin32HandleProperties)
			{
				error = "E_CEF_VULKAN_NO_PROC: vkGetMemoryWin32HandlePropertiesKHR";
				return false;
			}
			vk::CommandPoolCreateInfo poolInfo;
			poolInfo.queueFamilyIndex = m_QueueFamily;
			poolInfo.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
			m_CommandPool = device.createCommandPool(poolInfo);
			vk::CommandBufferAllocateInfo allocateInfo;
			allocateInfo.commandPool = m_CommandPool;
			allocateInfo.level = vk::CommandBufferLevel::ePrimary;
			allocateInfo.commandBufferCount = 1;
			m_CommandBuffer = device.allocateCommandBuffers(allocateInfo).front();
			vk::FenceCreateInfo fenceInfo;
			m_Fence = device.createFence(fenceInfo);

		}
		catch (vk::SystemError const& e)
		{
			Release();
			error = std::string("E_CEF_VULKAN_SETUP：创建设备对象失败：") + e.what();
			return false;
		}
		return true;
	}

	bool VulkanCefFrameSink::EnsureTarget(uint32_t width, uint32_t height, vk::Format format,
	                                      std::string& error)
	{
		const int32_t dxgiFormat = static_cast<int32_t>(format == vk::Format::eB8G8R8A8Unorm
			? DXGI_FORMAT_B8G8R8A8_UNORM
			: DXGI_FORMAT_R8G8B8A8_UNORM);
		if (m_TargetTexture && m_TargetTexture->GetImage() && m_TargetTexture->GetImageView() && m_TargetWidth == width && m_TargetHeight == height &&
		    m_TargetFormat == dxgiFormat)
		{
			return true;
		}
		// CopyFrame has confirmed completion of readers of this specific target.
		m_Target.reset();
		m_TargetRaw = nullptr;
		m_TargetTexture = nullptr;
		ETextureFormat engineFormat = ETextureFormat::E_B8G8R8A8_UNORM;
		if (dxgiFormat == static_cast<int32_t>(DXGI_FORMAT_R8G8B8A8_UNORM))
		{
			engineFormat = ETextureFormat::E_R8G8B8A8_UNORM;
		}
		// 目标必须能采样（ImGui SceneView）、能被拷贝写入（eTransferDst → TRANSFER_DST usage），
		// 还要能被读回（eTransferSrc → TRANSFER_SRC usage；TestCefWebPanel 的条纹判据走 Readback）。
		m_Target = m_Backend->CreateGPUTexture(GPUTextureDescriptor::Create(width, height, engineFormat),
		                                       ETextureAccessType::eSampled | ETextureAccessType::eTransferDst |
		                                           ETextureAccessType::eTransferSrc);
		if (m_Target == nullptr)
		{
			error = "E_CEF_VULKAN_TARGET：CreateGPUTexture 返回空（" + std::to_string(width) + "x" +
			        std::to_string(height) + "）";
			return false;
		}
		m_TargetRaw = m_Target.get();
		m_TargetTexture = dynamic_cast<VulkanTexture*>(m_TargetRaw);
		if (!m_TargetTexture || !m_TargetTexture->GetImage() || !m_TargetTexture->GetImageView())
		{
			error = "E_CEF_VULKAN_TARGET：目标纹理不是 VulkanTexture";
			return false;
		}
		m_TargetWidth = width;
		m_TargetHeight = height;
		m_TargetFormat = dxgiFormat;
		m_Target->SetName("CefPanelFrame");
		return true;
	}

	bool VulkanCefFrameSink::SubmitAndWait(std::string& error)
	{
		vk::Device const device = m_Backend->GetVulkanDevice();
		try
		{
			m_CommandBuffer.end();
			vk::SubmitInfo submitInfo;
			submitInfo.commandBufferCount = 1;
			submitInfo.pCommandBuffers = &m_CommandBuffer;
			vk::Queue queue = device.getQueue(m_QueueFamily, 0);
			auto const submitted = queue.submit(1, &submitInfo, m_Fence);
			if (submitted != vk::Result::eSuccess)
			{
				m_Backend->m_GraphExecutionFailure = GraphError::Unknown;
				error = "E_CEF_VULKAN_SUBMIT: " + vk::to_string(submitted);
				return false;
			}
			const uint64_t timeout = 10ull * 1000ull * 1000ull * 1000ull;  // 10 秒（与 D3D12 侧同口径）
			const vk::Result waitResult = device.waitForFences(1, &m_Fence, VK_TRUE, timeout);
			if (waitResult != vk::Result::eSuccess)
			{
				// A timeout is not proof that CEF can reclaim its source. Drain this
				// queue before unwinding the import and reject any further submissions.
				m_Backend->m_GraphExecutionFailure = GraphError::Wait;
				if (waitResult != vk::Result::eErrorDeviceLost)
				{
					auto const drained = VULKAN_HPP_DEFAULT_DISPATCHER.vkQueueWaitIdle(static_cast<VkQueue>(queue));
					if (drained != VK_SUCCESS && drained != VK_ERROR_DEVICE_LOST)
						std::terminate(); // no safe return to the external producer
				}
				error = "E_CEF_VULKAN_WAIT：等待 GPU 完成失败（" + VkResultText(static_cast<VkResult>(waitResult)) +
				        "）";
				return false;
			}
			if (device.resetFences(1, &m_Fence) != vk::Result::eSuccess)
			{
				m_Backend->m_GraphExecutionFailure = GraphError::Wait;
				error = "E_CEF_VULKAN_WAIT: reset fence failed";
				return false;
			}
		}
		catch (vk::SystemError const& e)
		{
			error = std::string("E_CEF_VULKAN_SUBMIT：提交/等待失败：") + e.what();
			return false;
		}
		return true;
	}

	bool VulkanCefFrameSink::CopyFrame(uint64_t sharedHandle, CefFrameTextureDesc& desc, CefFrameCopyProbe* probe,
	                                  char* error,
	                                   uint32_t errorCapacity)
	{
		m_LastError.clear();
		if (!m_ExternalMemorySupported)
		{
			const std::string text =
				"E_CEF_NO_EXTERNAL_MEMORY：Vulkan 设备未启用 VK_KHR_external_memory_win32（缺扩展或门控 "
				"no-vulkan-ext），CEF 实时纹理不可用";
			CopyError(error, errorCapacity, text);
			return Fail(text);
		}
		if (sharedHandle == 0)
		{
			const std::string text = "E_CEF_VULKAN_HANDLE：共享句柄为空";
			CopyError(error, errorCapacity, text);
			return Fail(text);
		}
		std::unique_lock lock(m_Backend->m_GraphExecutionMutex);
		if (m_Backend->m_Released || !m_Backend->GetVulkanDevice() ||
		    m_Backend->m_GraphExecutionFailure != GraphError::None ||
		    (m_TargetTexture && m_Backend->WaitGraphPoints(m_TargetTexture->GraphAccess().Dependencies(true),
		                                                    5'000'000'000ull) != GPUWaitStatus::Complete))
		{
			const std::string text = "E_CEF_VULKAN_TARGET: graph work did not retire before the external copy";
			CopyError(error, errorCapacity, text);
			return Fail(text);
		}
		std::string setupError;
		if (!EnsureDeviceObjects(setupError))
		{
			CopyError(error, errorCapacity, setupError);
			return Fail(setupError);
		}
		vk::Format format = vk::Format::eUndefined;
		if (!ToVkFormat(desc.dxgiFormat, format))
		{
			const std::string text = "E_CEF_VULKAN_FORMAT：CEF 的 DXGI 格式 " +
			                         std::to_string(desc.dxgiFormat) + " 没有对应的 VkFormat";
			CopyError(error, errorCapacity, text);
			return Fail(text);
		}
		vk::Device const device = m_Backend->GetVulkanDevice();
		vk::PhysicalDevice const physical = m_Backend->GetVulkanPhysicalDevice();
		const HANDLE handle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(sharedHandle));

		// 1) 先验可导入性与 max_extent（spike 同一组合）。
		try
		{
			vk::PhysicalDeviceExternalImageFormatInfo externalFormatInfo;
			externalFormatInfo.handleType = vk::ExternalMemoryHandleTypeFlagBits::eD3D11Texture;
			vk::PhysicalDeviceImageFormatInfo2 formatInfo;
			formatInfo.format = format;
			formatInfo.type = vk::ImageType::e2D;
			formatInfo.tiling = vk::ImageTiling::eOptimal;
			formatInfo.usage = vk::ImageUsageFlagBits::eTransferSrc;
			formatInfo.pNext = &externalFormatInfo;
			vk::ExternalImageFormatProperties externalProperties;
			vk::ImageFormatProperties2 imageFormatProperties;
			imageFormatProperties.pNext = &externalProperties;
			const vk::Result result = physical.getImageFormatProperties2(&formatInfo, &imageFormatProperties);
			if (result != vk::Result::eSuccess)
			{
				const std::string text = "E_CEF_VULKAN_IMPORT：vkGetPhysicalDeviceImageFormatProperties2 失败（" +
				                         VkResultText(static_cast<VkResult>(result)) + "）";
				CopyError(error, errorCapacity, text);
				return Fail(text);
			}
			const vk::ExternalMemoryFeatureFlags features =
				externalProperties.externalMemoryProperties.externalMemoryFeatures;
			if ((features & vk::ExternalMemoryFeatureFlagBits::eImportable) ==
			    vk::ExternalMemoryFeatureFlags{})
			{
				const std::string text =
					"E_CEF_VULKAN_IMPORT：D3D11 纹理格式不可导入（缺 IMPORTABLE 特性）";
				CopyError(error, errorCapacity, text);
				return Fail(text);
			}
			const vk::Extent3D maxExtent = imageFormatProperties.imageFormatProperties.maxExtent;
			if (maxExtent.width < desc.width || maxExtent.height < desc.height)
			{
				const std::string text = "E_CEF_VULKAN_IMPORT：尺寸超过 max_extent（" +
				                         std::to_string(maxExtent.width) + "x" +
				                         std::to_string(maxExtent.height) + "）";
				CopyError(error, errorCapacity, text);
				return Fail(text);
			}
		}
		catch (vk::SystemError const& e)
		{
			const std::string text = std::string("E_CEF_VULKAN_IMPORT：格式探测抛错：") + e.what();
			CopyError(error, errorCapacity, text);
			return Fail(text);
		}

		// 2) 建源镜像（外部句柄类型 = D3D11_TEXTURE）+ 导入内存（dedicated）。
		// Import may fail after either allocation. Destroy the image first on every exit.
		struct ImportedFrame
		{
			vk::Device device;
			vk::Image image{};
			vk::DeviceMemory memory{};
			~ImportedFrame()
			{
				if (image) device.destroyImage(image);
				if (memory) device.freeMemory(memory);
			}
		} imported{device};
		auto& sourceImage = imported.image;
		auto& sourceMemory = imported.memory;
		try
		{
			vk::ExternalMemoryImageCreateInfo externalImageInfo;
			externalImageInfo.handleTypes = vk::ExternalMemoryHandleTypeFlagBits::eD3D11Texture;
			vk::ImageCreateInfo imageInfo;
			imageInfo.pNext = &externalImageInfo;
			imageInfo.imageType = vk::ImageType::e2D;
			imageInfo.format = format;
			imageInfo.extent = vk::Extent3D{desc.width, desc.height, 1};
			imageInfo.mipLevels = 1;
			imageInfo.arrayLayers = 1;
			imageInfo.samples = vk::SampleCountFlagBits::e1;
			imageInfo.tiling = vk::ImageTiling::eOptimal;
			imageInfo.usage = vk::ImageUsageFlagBits::eTransferSrc;
			imageInfo.sharingMode = vk::SharingMode::eExclusive;
			imageInfo.initialLayout = vk::ImageLayout::eUndefined;
			sourceImage = device.createImage(imageInfo);
			const vk::MemoryRequirements requirements = device.getImageMemoryRequirements(sourceImage);

			VkMemoryWin32HandlePropertiesKHR handleProperties = {};
			handleProperties.sType = VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR;
			const VkResult handleResult = m_GetMemoryWin32HandleProperties(
				static_cast<VkDevice>(device),
				static_cast<VkExternalMemoryHandleTypeFlagBits>(VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT),
				handle, &handleProperties);
			if (handleResult != VK_SUCCESS)
			{
				const std::string text = "E_CEF_VULKAN_IMPORT：vkGetMemoryWin32HandlePropertiesKHR 失败（" +
				                         VkResultText(handleResult) + "）";
				CopyError(error, errorCapacity, text);
				return Fail(text);
			}
			const uint32_t intersection = requirements.memoryTypeBits & handleProperties.memoryTypeBits;
			if (intersection == 0)
			{
				char buffer[256] = {};
				std::snprintf(buffer, sizeof(buffer),
				              "E_CEF_VULKAN_MEMTYPE：内存类型位交集为空（镜像 0x%08X，句柄 0x%08X）",
				              requirements.memoryTypeBits, handleProperties.memoryTypeBits);
				CopyError(error, errorCapacity, buffer);
				return Fail(buffer);
			}
			uint32_t memoryTypeIndex = 0;
			while (((intersection >> memoryTypeIndex) & 1u) == 0)
			{
				++memoryTypeIndex;
			}
			if (!m_SourceFlagLogged)
			{
				CA_LOG("[CefWebView] Vulkan 源导入：format={} 镜像 memoryTypeBits=0x{:08X} 句柄 "
				       "memoryTypeBits=0x{:08X} 交集=0x{:08X} 选中类型={}（非 0 即 spec 判据）",
				       static_cast<int>(format), requirements.memoryTypeBits, handleProperties.memoryTypeBits,
				       intersection, memoryTypeIndex);
				m_SourceFlagLogged = true;
			}

			vk::MemoryDedicatedAllocateInfo dedicatedInfo;
			dedicatedInfo.image = sourceImage;
			vk::ImportMemoryWin32HandleInfoKHR importInfo;
			importInfo.handleType = vk::ExternalMemoryHandleTypeFlagBits::eD3D11Texture;
			importInfo.handle = handle;
			importInfo.pNext = &dedicatedInfo;
			vk::MemoryAllocateInfo allocateInfo;
			allocateInfo.allocationSize = requirements.size;
			allocateInfo.memoryTypeIndex = memoryTypeIndex;
			allocateInfo.pNext = &importInfo;
			sourceMemory = device.allocateMemory(allocateInfo);
			device.bindImageMemory(sourceImage, sourceMemory, 0);
		}
		catch (vk::SystemError const& e)
		{
			const std::string text = std::string("E_CEF_VULKAN_IMPORT：导入共享句柄失败：") + e.what();
			CopyError(error, errorCapacity, text);
			return Fail(text);
		}

		// 3) pooled 目标 + 命令缓冲。
		if (!EnsureTarget(desc.width, desc.height, format, setupError))
		{
			CopyError(error, errorCapacity, setupError);
			return Fail(setupError);
		}
		if (m_TargetTexture && m_TargetTexture->GetResourceState().queueType != EGPUQueueType::eDirect)
		{
			const std::string text = "E_CEF_VULKAN_TARGET: copy requires graphics queue ownership";
			CopyError(error, errorCapacity, text);
			return Fail(text);
		}
		struct ProbeRows
		{
			vk::Device device;
			vk::Buffer buffer{};
			vk::DeviceMemory memory{};
			void* mapped{};
			~ProbeRows()
			{
				if (mapped) device.unmapMemory(memory);
				if (buffer) device.destroyBuffer(buffer);
				if (memory) device.freeMemory(memory);
			}
		} rows{device};
		const vk::DeviceSize rowBytes = desc.width * 4ull;
		try
		{
			if (probe)
			{
				vk::BufferCreateInfo bufferInfo;
				bufferInfo.size = 2 * rowBytes;
				bufferInfo.usage = vk::BufferUsageFlagBits::eTransferDst;
				rows.buffer = device.createBuffer(bufferInfo);
				auto const req = device.getBufferMemoryRequirements(rows.buffer);
				auto const props = physical.getMemoryProperties();
				auto const flags = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
				uint32_t index = 0;
				for (; index < props.memoryTypeCount; ++index)
					if ((req.memoryTypeBits & (1u << index)) &&
					    (props.memoryTypes[index].propertyFlags & flags) == flags) break;
				if (index == props.memoryTypeCount)
				{
					CopyError(error, errorCapacity, "E_CEF_PROBE_MEMORY");
					return Fail("E_CEF_PROBE_MEMORY");
				}
				rows.memory = device.allocateMemory(vk::MemoryAllocateInfo{req.size, index});
				device.bindBufferMemory(rows.buffer, rows.memory, 0);
				rows.mapped = device.mapMemory(rows.memory, 0, 2 * rowBytes);
			}
			m_CommandBuffer.reset(vk::CommandBufferResetFlagBits::eReleaseResources);
			vk::CommandBufferBeginInfo beginInfo;
			beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
			m_CommandBuffer.begin(beginInfo);

			vk::ImageMemoryBarrier acquire;
			acquire.srcAccessMask = vk::AccessFlags{};
			acquire.dstAccessMask = vk::AccessFlagBits::eTransferRead;
			acquire.oldLayout = vk::ImageLayout::eGeneral;  // D3D11 侧纹理按 GENERAL 交出
			acquire.newLayout = vk::ImageLayout::eTransferSrcOptimal;
			acquire.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
			acquire.dstQueueFamilyIndex = m_QueueFamily;
			acquire.image = sourceImage;
			acquire.subresourceRange = ColorRange();
			m_CommandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe,
			                                vk::PipelineStageFlagBits::eTransfer, vk::DependencyFlags{}, {},
			                                {}, acquire);

			const vk::Image targetImage = m_TargetTexture->GetImage();
			auto const targetState = m_TargetTexture->GetResourceState();
			vk::ImageMemoryBarrier toCopyDest;
			toCopyDest.srcAccessMask = targetState.accessFlags;
			toCopyDest.dstAccessMask = vk::AccessFlagBits::eTransferWrite;
			toCopyDest.oldLayout = targetState.imageLayout;
			toCopyDest.newLayout = vk::ImageLayout::eTransferDstOptimal;
			toCopyDest.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toCopyDest.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toCopyDest.image = targetImage;
			toCopyDest.subresourceRange = ColorRange();
			m_CommandBuffer.pipelineBarrier(targetState.stageFlags, vk::PipelineStageFlagBits::eTransfer,
			                                vk::DependencyFlags{}, {}, {}, toCopyDest);

			vk::ImageCopy copyRegion;
			copyRegion.srcSubresource = vk::ImageSubresourceLayers{}
			                                .setAspectMask(vk::ImageAspectFlagBits::eColor)
			                                .setMipLevel(0)
			                                .setBaseArrayLayer(0)
			                                .setLayerCount(1);
			copyRegion.dstSubresource = copyRegion.srcSubresource;
			copyRegion.extent = vk::Extent3D{desc.width, desc.height, 1};
			if (!probe || !probe->omitCopy)
				m_CommandBuffer.copyImage(sourceImage, vk::ImageLayout::eTransferSrcOptimal, targetImage,
				                          vk::ImageLayout::eTransferDstOptimal, copyRegion);
			if (probe)
			{
				auto toRead = toCopyDest;
				toRead.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
				toRead.dstAccessMask = vk::AccessFlagBits::eTransferRead;
				toRead.oldLayout = vk::ImageLayout::eTransferDstOptimal;
				toRead.newLayout = vk::ImageLayout::eTransferSrcOptimal;
				m_CommandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
					vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, toRead);
				vk::BufferImageCopy row;
				row.imageSubresource = copyRegion.srcSubresource;
				row.imageOffset.y = static_cast<int32_t>(probe->Row(desc.height));
				row.imageExtent = vk::Extent3D{desc.width, 1, 1};
				m_CommandBuffer.copyImageToBuffer(sourceImage, toRead.newLayout, rows.buffer, row);
				row.bufferOffset = rowBytes;
				m_CommandBuffer.copyImageToBuffer(targetImage, toRead.newLayout, rows.buffer, row);
				vk::MemoryBarrier toHost{vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eHostRead};
				m_CommandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
					vk::PipelineStageFlagBits::eHost, {}, toHost, {}, {});
			}

			vk::ImageMemoryBarrier release;
			release.srcAccessMask = vk::AccessFlagBits::eTransferRead;
			release.dstAccessMask = vk::AccessFlags{};
			release.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
			release.newLayout = vk::ImageLayout::eGeneral;
			release.srcQueueFamilyIndex = m_QueueFamily;
			release.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
			release.image = sourceImage;
			release.subresourceRange = ColorRange();
			m_CommandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
			                                vk::PipelineStageFlagBits::eBottomOfPipe, vk::DependencyFlags{},
			                                {}, {}, release);

			vk::ImageMemoryBarrier toSampled;
			toSampled.srcAccessMask = probe ? vk::AccessFlagBits::eTransferRead : vk::AccessFlagBits::eTransferWrite;
			toSampled.dstAccessMask = vk::AccessFlagBits::eShaderRead;
			toSampled.oldLayout = probe ? vk::ImageLayout::eTransferSrcOptimal : vk::ImageLayout::eTransferDstOptimal;
			toSampled.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
			toSampled.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toSampled.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toSampled.image = targetImage;
			toSampled.subresourceRange = ColorRange();
			m_CommandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
			                                vk::PipelineStageFlagBits::eFragmentShader |
			                                    vk::PipelineStageFlagBits::eVertexShader |
			                                    vk::PipelineStageFlagBits::eComputeShader,
			                                vk::DependencyFlags{}, {}, {}, toSampled);
		}
		catch (vk::SystemError const& e)
		{
			const std::string text = std::string("E_CEF_VULKAN_RECORD：记录拷贝命令失败：") + e.what();
			CopyError(error, errorCapacity, text);
			return Fail(text);
		}

		if (!SubmitAndWait(setupError))
		{
			CopyError(error, errorCapacity, setupError);
			return Fail(setupError);
		}

		// 4) 把引擎对这张纹理的 layout / 资源状态记录同步到实际状态（graph 下一次为采样发屏障时
		//    必须从 SHADER_READ_ONLY_OPTIMAL 起跳，否则验证层报 oldLayout 与实际不符）。
		m_TargetTexture->SetCurrentLayout(vk::ImageLayout::eShaderReadOnlyOptimal);
		m_TargetTexture->SetResourceState(VulkanResourceState{vk::AccessFlagBits::eTransferWrite,
			vk::PipelineStageFlagBits::eTransfer, vk::ImageLayout::eShaderReadOnlyOptimal, EGPUQueueType::eDirect, true});
		m_TargetTexture->GraphAccess().Clear();
		++completedCopies_;
		if (probe)
			probe->matched = std::memcmp(rows.mapped, static_cast<char*>(rows.mapped) + rowBytes, rowBytes) == 0;
		return true;
	}

	void VulkanCefFrameSink::Release()
	{
		m_Target.reset();
		m_TargetRaw = nullptr;
		m_TargetTexture = nullptr;
		m_TargetWidth = 0;
		m_TargetHeight = 0;
		m_TargetFormat = 0;
		if (m_Backend != nullptr && m_Backend->GetVulkanDevice())
		{
			vk::Device const device = m_Backend->GetVulkanDevice();
			try
			{
				if (m_Fence)
				{
					device.destroyFence(m_Fence);
				}
				if (m_CommandPool)
				{
					device.destroyCommandPool(m_CommandPool);
				}
			}
			catch (vk::SystemError const&)
			{
				// 关闭路径不覆盖已有错误；设备销毁前由驱动回收。
			}
		}
		m_Fence = nullptr;
		m_CommandPool = nullptr;
		m_CommandBuffer = nullptr;
	}

	VulkanCefFrameSinkProvider::VulkanCefFrameSinkProvider(RenderBackend_Vulkan* backend) : m_Backend(backend) {}

	VulkanCefFrameSinkProvider::~VulkanCefFrameSinkProvider() = default;

	ICefFrameSink* VulkanCefFrameSinkProvider::GetCefFrameSink()
	{
		if (m_Backend == nullptr || !m_Backend->GetVulkanDevice())
		{
			return nullptr;
		}
		if (m_Sink == nullptr)
		{
			m_Sink = std::make_unique<VulkanCefFrameSink>(m_Backend);
		}
		return m_Sink.get();
	}
}  // namespace graphics_backend
