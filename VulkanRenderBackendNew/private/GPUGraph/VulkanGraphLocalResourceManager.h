#pragma once
#include <Utils/VulkanSubobjectBase.h>
#include <Utils/VulkanTextureViewUtils.h>
#include <ResourceManagement/VulkanResourceAliasing.h>
#include <GPUMemoryLedger.h>
#include <ShaderResourceHandle.h>
#include <CASTL/CAUnorderedMap.h>
#include <CASTL/CAVector.h>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

namespace graphics_backend
{
	// Graph-local temporary resource
	struct GraphLocalResource
	{
		enum class Type { Buffer, Texture };
		Type type;
		union
		{
			GPUBufferDescriptor bufferDesc;
			GPUTextureDescriptor textureDesc;
		};
		EBufferUsageFlags bufferUsage = EBufferUsageFlags{};
		ETextureAccessTypeFlags textureAccess = ETextureAccessTypeFlags{};
		uint32_t firstUseBatch = UINT32_MAX;
		uint32_t lastUseBatch = 0;
		uint64_t resourceId = 0;
		uint32_t concurrentFamilies[2]{};
		bool concurrentBuffer = false;
		bool logicalResource = true;
		bool dedicated = false;
		bool driverDedicated = false;
#if defined(CA_SHADER_LIFETIME_PROBES)
		bool controlledPlacement = false;
		uint64_t graphOwner = 0;
#endif
	};

	// A completed binding retains its owner and its absolute interval even
	// after the virtual allocator has recycled the relative offset.
	enum class Storage : uint8_t { Virtual = 1, Single, Standalone };
	struct ManagedGPUResource
	{
		vk::Buffer buffer{};
		vk::Image image{};
		vk::ImageView imageView{};
		mutable std::unordered_map<vulkan_texture_view::DerivedViewKey, vk::ImageView, vulkan_texture_view::DerivedViewKeyHash> derivedViews;
		GraphLocalResource const* localResource = nullptr;
		Storage storage = Storage::Virtual;
		VmaAllocation allocation{};
		VkDeviceMemory memory{};
		uint32_t memoryType = UINT32_MAX;
		uint64_t base = 0;
		uint64_t aliasedOffset = 0;
		uint64_t epoch = 0;
		uint32_t group = UINT32_MAX;
		uint32_t block = UINT32_MAX;
		vk::MemoryRequirements requirements{};
		void* mappedPtr = nullptr;

		uint64_t BindOffset() const { return base + aliasedOffset; }
		bool Pooled() const { return storage != Storage::Standalone; }
	};

	class VulkanGraphLocalResourceManager : public VulkanSubobjectBase
	{
	public:
		VulkanGraphLocalResourceManager() = default;
		~VulkanGraphLocalResourceManager() = default;

		void Init();
		virtual void Release() override;

		// Register a temporary buffer
		uint64_t RegisterTemporaryBuffer(GPUBufferDescriptor const& desc, EBufferUsageFlags usage, uint32_t batchIndex,
			bool logicalResource = true);

		// Add a buffer (wrapper around RegisterTemporaryBuffer)
		uint64_t AddBuffer(GPUBufferDescriptor const& desc, EBufferUsageFlags usage, uint32_t batchIndex);

		// Register a temporary texture
		uint64_t RegisterTemporaryTexture(GPUTextureDescriptor const& desc, ETextureAccessTypeFlags access, uint32_t batchIndex,
			bool logicalResource = true);

		// Mark resource usage for a batch
		void MarkResourceUse(uint64_t resourceId, uint32_t batchIndex);
#if defined(CA_SHADER_LIFETIME_PROBES)
		void SelectControlledPlacement(uint64_t resourceId, uint32_t firstBatch, uint32_t lastBatch);
#endif
		void ShareBufferBetweenQueues(uint64_t resourceId, uint32_t graphicsFamily, uint32_t computeFamily);

		// Allocate all registered resources with aliasing
		bool AllocateAliasedResources();

		// Get managed resource
		ManagedGPUResource const* GetResource(uint64_t resourceId) const;

		// Get buffer resource by ID
		vk::Buffer GetBuffer(uint64_t resourceId) const;

		// Get texture resource by ID
		vk::Image GetTexture(uint64_t resourceId) const;
		vk::ImageView GetTextureView(uint64_t resourceId) const;

		// Register and get buffer by handle (for external/internal buffers)
		void RegisterBufferHandle(BufferHandle const& handle, uint64_t resourceId);
		void RegisterTextureHandle(ImageHandle const& handle, uint64_t resourceId);

		uint64_t GetBufferHandleToResource(BufferHandle const& handle) const;

		// Get buffer/texture by handle (looks up registered handles, falls back to external)
		vk::Buffer GetBuffer(BufferHandle const& handle) const;
		vk::DeviceSize GetBufferSize(BufferHandle const& handle) const;
		vk::Image GetTexture(ImageHandle const& handle) const;
		vk::ImageView GetTextureView(ImageHandle const& handle) const;
		// Resolve a sampled or storage view honoring the bound GPUTextureView's subresource range
		// and swizzle for both graph-local and external textures.
		vk::ImageView GetTextureView(ImageHandle const& handle, GPUTextureView const& view, bool isUAV = false) const;

		// Release all resources
		void ReleaseAllResources();

		// Get statistics
		size_t GetResourceCount() const { return m_Ready ? m_Resources.size() : 0; }
		uint64_t GetTotalMemoryUsed() const;
		gpu_memory::Cycle CaptureAliasStatistics() const noexcept;

		castl::unordered_map<uint64_t, ManagedGPUResource> const& GetPlacements() const;

	private:
		using Requirements = castl::unordered_map<uint64_t, VkMemoryRequirements>;
		bool PlanAndBind();
		bool PhaseA_CreateTempResourcesAndGetReqs(Requirements& outMemReqs);
		bool BindLateBuffer(uint64_t id);
		bool BindResourcesToPhysicalMemory(Requirements const& requirements, bool useVirtual);
		bool CreateAndBind(ManagedGPUResource& bound, uint64_t capacity,
			void* mappedBase, vk::PhysicalDeviceMemoryProperties const& props);
		void RecordPlacement(ManagedGPUResource const& bound);
		void DestroyResource(ManagedGPUResource& resource, bool completed);
		void RecordAliasBinding(GraphLocalResource const& resource, VmaAllocation allocation,
			uint32_t memoryType, uint64_t offset, vk::MemoryRequirements const& requirements) noexcept;

		castl::unordered_map<uint64_t, GraphLocalResource> m_LocalResources;
		castl::unordered_map<uint64_t, ManagedGPUResource> m_Resources;
		VulkanResourceAliasing m_AliasingManager;
		gpu_memory::Cycle m_AliasStatistics;
		std::vector<gpu_memory::Receipt> m_AliasReceipts;
		// Disjoint intervals already bound within each physical allocation, including retired virtual ranges.
		std::optional<std::map<VmaAllocation, std::map<uint64_t, uint64_t>>> m_AliasRanges;

		// Handle to resource ID mappings
		castl::unordered_map<BufferHandle, uint64_t> m_BufferHandleToResource;
		castl::unordered_map<ImageHandle, uint64_t> m_TextureHandleToResource;

		uint64_t m_NextResourceId = 1;
		bool m_Ready = false;
	};
}
