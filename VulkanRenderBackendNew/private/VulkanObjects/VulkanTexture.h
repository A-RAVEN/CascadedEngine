#pragma once
#include <GPUTexture.h>
#include <CASTL/CAUnorderedMap.h>
#include <Utils/VulkanSubobjectBase.h>
#include <Utils/VulkanTextureViewUtils.h>
#include <GPUGraph/VulkanResourceState.h>
#include <GraphSubmission.h>
#include <vk_mem_alloc.h>
#include <unordered_map>

namespace graphics_backend
{
	class VulkanTexture : public GPUTexture, public VulkanSubobjectBase
	{
	public:
		VulkanTexture() = default;
		// L1-defense (design D5 / [AUDIT-1]): objects are heap-built via `new` + custom deleter and
		// never moved. Deleting the move ops closes the shallow-copy double-free hole where a
		// moved-from object's m_Image/m_Allocation would still point at the moved-to object's
		// allocation — two Releases would vmaDestroy the same allocation twice.
		VulkanTexture(VulkanTexture&& other) noexcept = delete;
		VulkanTexture& operator=(VulkanTexture&& other) noexcept = delete;

		void Init(GPUTextureDescriptor const& descriptor, ETextureAccessTypeFlags accessType);
		virtual void Release() override;

		// GPUTexture interface
		virtual GPUTextureDescriptor const& GetDescriptor() const override { return m_Descriptor; }
		// readback (add-render-readback): access role determines the RT's layout role — an eRT
		// texture rests in COLOR_ATTACHMENT_OPTIMAL (the graph executor tracks it as such), since
		// the graph does NOT update VulkanTexture::m_CurrentLayout for external render targets.
		ETextureAccessTypeFlags const& GetAccessType() const { return m_AccessType; }
		virtual void SetName(castl::string const& name) override;
		virtual castl::string const& GetName() const override { return m_Name; }

		// Vulkan-specific methods
		vk::Image GetImage() const { return m_Image; }
		vk::ImageView GetImageView() const { return m_ImageView; }
		// fix-imgui-font-whitebox D1: honor a requested sampled-image-view swizzle. Identity reuses
		// m_ImageView; a non-identity swizzle derives (and caches) a view with the matching
		// vk::ComponentMapping so a single-channel texture with SingleChannel(R) reads R on .aaaa
		// (before: identity components -> eR8Unorm samples (R,0,0,1), so .aaaa reads A=1 -> white).
		static vk::ComponentMapping ConvertComponentMapping(GPUTextureSwizzle const& swizzle);
		vk::ImageView GetOrCreateImageView(GPUTextureView const& view, bool isUAV = false) const;
		vk::ImageView GetOrCreateSampledImageView(GPUTextureView const& view) const;
		VmaAllocation GetAllocation() const { return m_Allocation; }

		// Image layout management
		vk::ImageLayout GetCurrentLayout() const { return m_CurrentLayout; }
		void SetCurrentLayout(vk::ImageLayout layout) { m_CurrentLayout = layout; }

		// Resource state accessors (aligned with D3D12 D3DImageObject)
		void SetResourceState(VulkanResourceState const& state) { m_LastResourceState = state; }
		VulkanResourceState const& GetResourceState() const { return m_LastResourceState; }
		GPUResourceAccess& GraphAccess() { return m_GraphAccess; }

		// Transition image layout
		void TransitionLayout(vk::CommandBuffer cmdBuf, vk::ImageLayout newLayout
			, vk::PipelineStageFlags srcStage = vk::PipelineStageFlagBits::eTopOfPipe
			, vk::PipelineStageFlags dstStage = vk::PipelineStageFlagBits::eBottomOfPipe);

		// Upload texture data via staging buffer
		void UploadData(void const* pData, uint64_t size);

		// Get aspects for depth/stencil
		vk::ImageAspectFlags GetImageAspect() const;
		// Single-bit view aspect (depth-stencil → DEPTH) for descriptor-bound views
		vk::ImageAspectFlags GetImageViewAspect() const;

		// Helper to convert texture format
		static vk::Format ConvertFormat(ETextureFormat format);
		static vk::ImageType ConvertTextureType(ETextureType type);
		static vk::SampleCountFlagBits ConvertSampleCount(EMultiSampleCount samples);
		castl::shared_ptr<GPUTexture> RecordingOwner() const { return m_RecordingOwner.lock(); }
	private:
		friend class RenderBackend_Vulkan;
		castl::weak_ptr<GPUTexture> m_RecordingOwner;

		vk::Image m_Image;
		vk::ImageView m_ImageView;
		// Lazily-created views for non-default subresource ranges, swizzles, or storage views.
		mutable std::unordered_map<vulkan_texture_view::DerivedViewKey, vk::ImageView, vulkan_texture_view::DerivedViewKeyHash> m_DerivedViews;
		VmaAllocation m_Allocation = VK_NULL_HANDLE;
		GPUTextureDescriptor m_Descriptor{};
		ETextureAccessTypeFlags m_AccessType{};
		castl::string m_Name;
		vk::ImageLayout m_CurrentLayout = vk::ImageLayout::eUndefined;
		GPUResourceAccess m_GraphAccess;
		VulkanResourceState m_LastResourceState = { vk::AccessFlagBits::eNone, vk::PipelineStageFlagBits::eTopOfPipe,
			vk::ImageLayout::eUndefined, EGPUQueueType::eDirect, true };
	};
}
