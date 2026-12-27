#include <Utils/BackendProbes.h>
#include <GraphSubmissionProbe.h>
#include <optional>
#include <VulkanObjects/VulkanWindowHandle.h>
#include <RenderBackend_Vulkan.h>
#include <VulkanQueue/QueueContext.h>
#include <CAWindow/WindowSystem.h>
#include <Utils/VulkanDebug.h>

namespace graphics_backend
{
	// Reverse of VulkanTexture::ConvertFormat for the formats a swapchain can present.
	// The backbuffer descriptor must use the ACTUAL swapchain format — hardcoding
	// B8G8R8A8 breaks when ChooseSurfaceFormat falls back to another format.
	static std::optional<ETextureFormat> ExactSurfaceFormat(vk::Format format)
	{
		switch (format)
		{
		case vk::Format::eB8G8R8A8Unorm:
		case vk::Format::eB8G8R8A8Srgb:
			return ETextureFormat::E_B8G8R8A8_UNORM;
		case vk::Format::eR8G8B8A8Unorm:
		case vk::Format::eR8G8B8A8Srgb:
			return ETextureFormat::E_R8G8B8A8_UNORM;
		case vk::Format::eR16G16B16A16Sfloat: return ETextureFormat::E_R16G16B16A16_SFLOAT;
		case vk::Format::eR32G32B32A32Sfloat: return ETextureFormat::E_R32G32B32A32_SFLOAT;
		default:
			return {};
		}
	}

	void VulkanWindowHandle::Init(castl::shared_ptr<cawindow::IWindow> window)
	{
		m_Window = window;
		CreateSurface();
		CreateSwapchain();
		CreateImageViews();

		CA_LOG_INFO("VulkanWindowHandle initialized");
	}

	VulkanWindowHandle::~VulkanWindowHandle()
	{
		Release();
	}

	void VulkanWindowHandle::Release()
	{
		if (m_Released) return;
		if (m_Swapchain)
		{
			try
			{
				GetDevice().waitIdle();
				WaitForPresentFences();
			}
			catch (vk::DeviceLostError const&)
			{
				// Device-loss teardown may destroy device objects.
			}
		}
		m_Released = true;

		CleanupSwapchain();

		if (m_Surface)
		{
			GetInstance().destroySurfaceKHR(m_Surface);
			m_Surface = nullptr;
		}

		m_Window.reset();
		CA_LOG_INFO("VulkanWindowHandle released");
	}

	uint2 VulkanWindowHandle::GetSizeSafe() const
	{
		if (m_Window)
		{
			if (m_Window->GetWindowMinimized())
				return uint2{ 0, 0 };
#if defined(_WIN32)
			if (auto* hwndPtr = static_cast<HWND*>(m_Window->GetNativeWindowHandle()))
			{
				if (*hwndPtr)
				{
					if (::IsIconic(*hwndPtr))
						return uint2{ 0, 0 };
					RECT rc{};
					if (!::GetClientRect(*hwndPtr, &rc) || (rc.right - rc.left) <= 0 || (rc.bottom - rc.top) <= 0)
						return uint2{ 0, 0 };
					return uint2{
						static_cast<uint32_t>(rc.right - rc.left),
						static_cast<uint32_t>(rc.bottom - rc.top)
					};
				}
			}
#endif
			int width = 0, height = 0;
			m_Window->GetWindowSize(width, height);
			if (width <= 0 || height <= 0)
				return uint2{ 0, 0 };
			return uint2{ static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
		}
		return uint2{ 800, 600 };
	}

	void VulkanWindowHandle::CreateSurface()
	{
#if defined(VK_USE_PLATFORM_WIN32_KHR)
		vk::Win32SurfaceCreateInfoKHR surfaceInfo{};
		surfaceInfo.hinstance = *static_cast<HINSTANCE*>(m_Window->GetWindowSystem()->GetSystemNativeHandle());
		surfaceInfo.hwnd = *static_cast<HWND*>(m_Window->GetNativeWindowHandle());

		m_Surface = GetInstance().createWin32SurfaceKHR(surfaceInfo);

		if (!m_Surface)
		{
			CA_LOG_ERR("Failed to create Win32 Vulkan Surface");
		}
#elif defined(VK_USE_PLATFORM_XCB_KHR)
		// TODO: XCB surface creation
#endif
	}

	void VulkanWindowHandle::CreateSwapchain()
	{
		auto physicalDevice = GetPhysicalDevice();
		auto device = GetDevice();
		auto const& queueContext = GetQueueContext();

		// Get surface capabilities
		auto capabilities = physicalDevice.getSurfaceCapabilitiesKHR(m_Surface);

		// Choose format
		auto formats = physicalDevice.getSurfaceFormatsKHR(m_Surface);
		auto surfaceFormat = ChooseSurfaceFormat(formats);
		m_Format = surfaceFormat.format;
		m_ColorSpace = surfaceFormat.colorSpace;

		// Choose present mode
		auto presentModes = physicalDevice.getSurfacePresentModesKHR(m_Surface);
		auto presentMode = ChoosePresentMode(presentModes);

		// Choose extent
		m_Extent = ChooseSwapchainExtent(capabilities);
		if (m_Extent.width == 0 || m_Extent.height == 0)
		{
			m_SwapchainOutdated = true;
			m_AcquireFailed = true;
			return;
		}

		// Image count
		uint32_t imageCount = capabilities.minImageCount + 1;
		if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount)
		{
			imageCount = capabilities.maxImageCount;
		}

		// Create swapchain
		vk::SwapchainCreateInfoKHR swapchainInfo{};
		swapchainInfo.surface = m_Surface;
		swapchainInfo.minImageCount = imageCount;
		swapchainInfo.imageFormat = m_Format;
		swapchainInfo.imageColorSpace = m_ColorSpace;
		swapchainInfo.imageExtent = m_Extent;
		swapchainInfo.imageArrayLayers = 1;
		// imageUsage must be a subset of supportedUsageFlags (VUID-VkSwapchainCreateInfoKHR-imageUsage-01275)
		vk::ImageUsageFlags desiredUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst
			| vk::ImageUsageFlagBits::eTransferSrc;
		swapchainInfo.imageUsage = desiredUsage & capabilities.supportedUsageFlags;
		if (swapchainInfo.imageUsage != desiredUsage)
		{
			CA_LOG_WARN("VulkanWindowHandle: imageUsage reduced from {} to {} (surface supports {})",
				vk::to_string(desiredUsage), vk::to_string(swapchainInfo.imageUsage), vk::to_string(capabilities.supportedUsageFlags));
		}
		if (!swapchainInfo.imageUsage)
		{
			CA_LOG_ERR("VulkanWindowHandle: surface supports no usable image usage flags; falling back to eColorAttachment");
			swapchainInfo.imageUsage = vk::ImageUsageFlagBits::eColorAttachment & capabilities.supportedUsageFlags;
		}

		// Queue family indices
		uint32_t graphicsFamily = queueContext.GetGraphicsQueueFamily();
		uint32_t presentFamily = queueContext.FindPresentQueueFamily(m_Surface);

		if (graphicsFamily != presentFamily)
		{
			uint32_t queueFamilyIndices[] = { graphicsFamily, presentFamily };
			swapchainInfo.imageSharingMode = vk::SharingMode::eConcurrent;
			swapchainInfo.queueFamilyIndexCount = 2;
			swapchainInfo.pQueueFamilyIndices = queueFamilyIndices;
		}
		else
		{
			swapchainInfo.imageSharingMode = vk::SharingMode::eExclusive;
		}

		swapchainInfo.preTransform = capabilities.currentTransform;
		// compositeAlpha must be a bit in supportedCompositeAlpha (VUID-VkSwapchainCreateInfoKHR-compositeAlpha-01281)
		if (capabilities.supportedCompositeAlpha & vk::CompositeAlphaFlagBitsKHR::eOpaque)
		{
			swapchainInfo.compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque;
		}
		else
		{
			// Fall back to the lowest supported bit — any single supported bit is legal.
			uint32_t raw = static_cast<uint32_t>(capabilities.supportedCompositeAlpha);
			swapchainInfo.compositeAlpha = static_cast<vk::CompositeAlphaFlagBitsKHR>(raw & (~raw + 1));
			CA_LOG_WARN("VulkanWindowHandle: eOpaque compositeAlpha unsupported, falling back to {}",
				vk::to_string(swapchainInfo.compositeAlpha));
		}
		swapchainInfo.presentMode = presentMode;
		swapchainInfo.clipped = VK_TRUE;
		swapchainInfo.oldSwapchain = nullptr;

		m_Swapchain = device.createSwapchainKHR(swapchainInfo);

		// Get swapchain images
		m_SwapchainImages = device.getSwapchainImagesKHR(m_Swapchain);
		m_PresentSemaphores.resize(m_SwapchainImages.size());
		for (auto& semaphore : m_PresentSemaphores)
			semaphore = device.createSemaphore(vk::SemaphoreCreateInfo{});
		if (GetApp()->HasPresentFences())
		{
			m_PresentFences.resize(m_SwapchainImages.size());
			m_PresentPending.resize(m_SwapchainImages.size());
			for (auto& fence : m_PresentFences)
				fence = device.createFence(vk::FenceCreateInfo{});
		}

		// Initialize per-swapchain-image backbuffer resource states.
		// editor-imgui-shell 交互验收（白窗）：重建交换链时**新 image 的实际布局一律是 UNDEFINED**，
		// 但交换链常以**相同 image 数量**重建（本机重建前后都是 3 张）；`resize(n, v)` 在数量不变时
		// 不会重置已有元素，旧的终态（PRESENT_SRC_KHR）会被原样留给新 image，重建帧的布局过渡就拿
		// 旧 layout 当 oldLayout（验证层：pSubmits[0] 期望 PRESENT_SRC、实际 UNDEFINED，三条
		// VUID-vkCmdDraw-None-09600 紧随 `Swapchain recreated`），呈现内容因此不可信（白窗）。
		// 所以必须先清空再按新数量填 UNDEFINED，数量相同也重置。
		m_ImageAccess.clear();
		m_ImageAccess.resize(m_SwapchainImages.size());
		m_BackBufferResourceStates.clear();
		m_BackBufferResourceStates.resize(m_SwapchainImages.size(),
			{ vk::AccessFlagBits::eNone, vk::PipelineStageFlagBits::eTopOfPipe,
			  vk::ImageLayout::eUndefined, EGPUQueueType::eDirect, true });

		// Update backbuffer descriptor — format MUST mirror the actual swapchain format
		// m_Format (ChooseSurfaceFormat may fall back to availableFormats[0]).
		auto const actualFormat = ExactSurfaceFormat(m_Format);
		if (!actualFormat)
			CA_LOG_WARN("Unmapped swapchain format {}, backbuffer descriptor approximated as B8G8R8A8_UNORM",
				vk::to_string(m_Format));
		m_SupportsBackbufferUpload = actualFormat.has_value() &&
			bool(swapchainInfo.imageUsage & vk::ImageUsageFlagBits::eTransferDst);
		m_BackbufferDescriptor = GPUTextureDescriptor::Create(
			m_Extent.width, m_Extent.height,
			actualFormat.value_or(ETextureFormat::E_B8G8R8A8_UNORM),
			ETextureType::e2D, 1, 1, EMultiSampleCount::e1
		);

		// editor-window-panel（⑩）：呈现前回读窗口交换链 image 需要 TRANSFER_SRC 能力位。
		m_SupportsBackbufferTransferSrc =
			(swapchainInfo.imageUsage & vk::ImageUsageFlagBits::eTransferSrc) != vk::ImageUsageFlags{};
		CA_LOG_INFO("Swapchain created: {}x{}, {} images, backbufferTransferSrc={}", m_Extent.width, m_Extent.height,
		            m_SwapchainImages.size(), m_SupportsBackbufferTransferSrc ? 1 : 0);
	}

	void VulkanWindowHandle::CreateImageViews()
	{
		m_SwapchainImageViews.clear();
		m_SwapchainImageViews.reserve(m_SwapchainImages.size());

		for (auto image : m_SwapchainImages)
		{
			vk::ImageViewCreateInfo viewInfo{};
			viewInfo.image = image;
			viewInfo.viewType = vk::ImageViewType::e2D;
			viewInfo.format = m_Format;
			viewInfo.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
			viewInfo.subresourceRange.baseMipLevel = 0;
			viewInfo.subresourceRange.levelCount = 1;
			viewInfo.subresourceRange.baseArrayLayer = 0;
			viewInfo.subresourceRange.layerCount = 1;

			auto view = GetDevice().createImageView(viewInfo);
			m_SwapchainImageViews.push_back(view);
		}
	}

	void VulkanWindowHandle::CleanupSwapchain()
	{
		auto device = GetDevice();

		for (auto view : m_SwapchainImageViews)
		{
			if (view)
			{
				GetApp()->InvalidateFramebuffers(view);
				device.destroyImageView(view);
				GS_EVENT("window_view_destroy view=%llu", gs_trace::id(static_cast<VkImageView>(view)));
			}
		}
		m_SwapchainImageViews.clear();
		m_SwapchainImages.clear();
		for (auto semaphore : m_PresentSemaphores)
			if (semaphore) device.destroySemaphore(semaphore);
		m_PresentSemaphores.clear();
		for (auto fence : m_PresentFences)
			if (fence) device.destroyFence(fence);
		m_PresentFences.clear();
		m_PresentPending.clear();

		if (m_Swapchain)
		{
			device.destroySwapchainKHR(m_Swapchain);
			m_Swapchain = nullptr;
		}
	}

	vk::SurfaceFormatKHR VulkanWindowHandle::ChooseSurfaceFormat(castl::vector<vk::SurfaceFormatKHR> const& availableFormats)
	{
		for (auto const& format : availableFormats)
		{
			if (format.format == vk::Format::eB8G8R8A8Unorm &&
				format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear)
			{
				return format;
			}
		}
		return availableFormats[0];
	}

	vk::PresentModeKHR VulkanWindowHandle::ChoosePresentMode(castl::vector<vk::PresentModeKHR> const& availableModes)
	{
		if (InteractiveVsyncEnabled())
		{
			return vk::PresentModeKHR::eFifo;
		}
		for (auto const& mode : availableModes)
		{
			if (mode == vk::PresentModeKHR::eMailbox)
			{
				return mode;
			}
		}
		return vk::PresentModeKHR::eFifo;
	}

	vk::Extent2D VulkanWindowHandle::ChooseSwapchainExtent(vk::SurfaceCapabilitiesKHR const& capabilities)
	{
		if (capabilities.currentExtent.width != UINT32_MAX)
		{
			return capabilities.currentExtent;
		}

		auto size = GetSizeSafe();
		vk::Extent2D actualExtent = { size.x, size.y };
		actualExtent.width = std::clamp(actualExtent.width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
		actualExtent.height = std::clamp(actualExtent.height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
		return actualExtent;
	}

	vk::Result VulkanWindowHandle::AcquireNextImage(vk::Semaphore semaphore, vk::Fence fence)
	{
#ifndef NDEBUG
		// Exercise the same pre-submit failure path without invalidating a real surface.
		if (::GetEnvironmentVariableA("CASCADED_TEST_VIEWPORT_ACQUIRE_FAILURE", nullptr, 0))
		{
			m_AcquireFailed = true;
			m_SwapchainOutdated = true;
			return vk::Result::eErrorOutOfDateKHR;
		}
#endif
		// throwing-mode vulkan.hpp: the result-check whitelist for acquireNextImageKHR is
		// {eSuccess, eTimeout, eNotReady, eSuboptimalKHR} — OUT_OF_DATE / SURFACE_LOST /
		// DEVICE_LOST throw instead of returning, so they must be caught here or the
		// swapchain-rebuild path would be unreachable dead code.
		if (!m_Swapchain)
		{
			m_SwapchainOutdated = true;
			m_AcquireFailed = true;
			return vk::Result::eErrorOutOfDateKHR;
		}
		try
		{
			auto result = GetDevice().acquireNextImageKHR(m_Swapchain, 5000000000ULL, semaphore, fence);
			m_AcquireFailed = result.result != vk::Result::eSuccess && result.result != vk::Result::eSuboptimalKHR;
			if (!m_AcquireFailed) m_CurrentImageIndex = result.value;
			return result.result;
		}
		catch (vk::OutOfDateKHRError const&)
		{
			// eSuboptimalKHR is in the throwing whitelist (returns normally) — only the
			// error codes below throw.
			// F3a: the acquire semaphore was NOT signaled — consumers must skip waiting
			// on it this frame (IsAcquireFailed) or the GPU would hang.
			m_SwapchainOutdated = true;
			m_AcquireFailed = true;
			return vk::Result::eErrorOutOfDateKHR;
		}
		catch (vk::DeviceLostError const& e)
		{
			CA_LOG_ERR("VulkanWindowHandle: acquireNextImageKHR device lost: {}", e.what());
			m_SwapchainOutdated = true;
			m_AcquireFailed = true;
			return vk::Result::eErrorDeviceLost;
		}
		catch (vk::SurfaceLostKHRError const& e)
		{
			CA_LOG_ERR("VulkanWindowHandle: acquireNextImageKHR surface lost: {}", e.what());
			m_SwapchainOutdated = true;
			m_AcquireFailed = true;
			return vk::Result::eErrorSurfaceLostKHR;
		}
	}

	void VulkanWindowHandle::WaitForPresentFence(uint32_t imageIndex)
	{
		if (m_PresentPending.empty() || !m_PresentPending[imageIndex]) return;
		graph_probe::Span wait(CA_GRAPH_STAGE("presentFenceWait"));
		auto device = GetDevice();
		auto const fence = m_PresentFences[imageIndex];
		if (device.waitForFences(fence, VK_TRUE, 5000000000ULL) != vk::Result::eSuccess)
			throw std::runtime_error("Vulkan presentation fence wait timed out");
		device.resetFences(fence);
		m_PresentPending[imageIndex] = false;
	}

	void VulkanWindowHandle::WaitForPresentFences()
	{
		for (uint32_t i = 0; i < m_PresentFences.size(); ++i)
			WaitForPresentFence(i);
	}

	vk::Result VulkanWindowHandle::Present(vk::Queue queue, vk::Semaphore waitSemaphore)
	{
		WaitForPresentFence(m_CurrentImageIndex);
		vk::SwapchainPresentFenceInfoEXT fenceInfo{};
		vk::PresentInfoKHR presentInfo{};
		if (!m_PresentFences.empty())
		{
			fenceInfo.swapchainCount = 1;
			fenceInfo.pFences = &m_PresentFences[m_CurrentImageIndex];
			presentInfo.pNext = &fenceInfo;
		}
		auto markEnqueued = [&]
		{
			if (!m_PresentPending.empty()) m_PresentPending[m_CurrentImageIndex] = true;
		};
		presentInfo.waitSemaphoreCount = 1;
		presentInfo.pWaitSemaphores = &waitSemaphore;
		presentInfo.swapchainCount = 1;
		presentInfo.pSwapchains = &m_Swapchain;
		presentInfo.pImageIndices = &m_CurrentImageIndex;

		// throwing-mode vulkan.hpp: presentKHR's result-check whitelist is
		// {eSuccess, eSuboptimalKHR} — OUT_OF_DATE / SURFACE_LOST / DEVICE_LOST throw
		// instead of returning, so they must be caught here or the rebuild path is dead code.
		try
		{
			auto result = queue.presentKHR(presentInfo);
			markEnqueued();
			return result;
		}
		catch (vk::OutOfDateKHRError const&)
		{
			// eSuboptimalKHR is in the throwing whitelist (returns normally) — only the
			// error codes below throw.
			// 21.9 REVERTED (scope audit): m_AcquireFailed not set here — redundant;
			// the next frame's acquire fails the same way and sets it itself.
			m_SwapchainOutdated = true;
			markEnqueued();
			return vk::Result::eErrorOutOfDateKHR;
		}
		catch (vk::DeviceLostError const& e)
		{
			CA_LOG_ERR("VulkanWindowHandle: presentKHR device lost: {}", e.what());
			m_SwapchainOutdated = true;
			return vk::Result::eErrorDeviceLost;
		}
		catch (vk::SurfaceLostKHRError const& e)
		{
			CA_LOG_ERR("VulkanWindowHandle: presentKHR surface lost: {}", e.what());
			m_SwapchainOutdated = true;
			markEnqueued();
			return vk::Result::eErrorSurfaceLostKHR;
		}
	}

	vk::Image VulkanWindowHandle::GetCurrentImage() const
	{
		if (m_CurrentImageIndex < m_SwapchainImages.size())
		{
			return m_SwapchainImages[m_CurrentImageIndex];
		}
		return nullptr;
	}

	vk::ImageView VulkanWindowHandle::GetCurrentImageView() const
	{
		if (m_CurrentImageIndex < m_SwapchainImageViews.size())
		{
			return m_SwapchainImageViews[m_CurrentImageIndex];
		}
		return nullptr;
	}

	void VulkanWindowHandle::RecreateSwapchain()
	{
		auto const targetSize = GetSizeSafe();
		if (targetSize.x == 0 || targetSize.y == 0)
		{
			m_SwapchainOutdated = true;
			m_AcquireFailed = true;
			return;
		}
		GetDevice().waitIdle();
		GetApp()->ReleaseCompletedGraphContexts();
		WaitForPresentFences();
		CleanupSwapchain();
		CreateSwapchain();
		if (!m_Swapchain)
		{
			m_SwapchainOutdated = true;
			m_AcquireFailed = true;
			return;
		}
		CreateImageViews();
		m_SwapchainOutdated = false;
		m_AcquireFailed = false; // R4-2: keep symmetric with m_SwapchainOutdated
		m_CurrentImageIndex = 0; // R5-12: a stale index would alias into the new image array
		m_Released = false;
		CA_LOG_INFO("Swapchain recreated");
	}

	void VulkanWindowHandle::ApplyCurrentBackBufferResourceState(VulkanResourceState const& state)
	{
		if (m_CurrentImageIndex < m_BackBufferResourceStates.size())
		{
			m_BackBufferResourceStates[m_CurrentImageIndex] = state;
		}
	}

	VulkanResourceState const& VulkanWindowHandle::GetCurrentBackBufferResourceState() const
	{
		if (m_CurrentImageIndex < m_BackBufferResourceStates.size())
			return m_BackBufferResourceStates[m_CurrentImageIndex];
		static VulkanResourceState s_Default = VulkanResourceState::InitializedImageState();
		return s_Default;
	}
}
