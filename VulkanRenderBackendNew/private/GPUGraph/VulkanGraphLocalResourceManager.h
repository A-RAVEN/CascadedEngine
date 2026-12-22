#pragma once
#include <Utils/VulkanSubobjectBase.h>
#include <ResourceManagement/VulkanResourceAliasing.h>
#include <GPUMemoryLedger.h>
#include <ShaderResourceHandle.h>
#include <CASTL/CAUnorderedMap.h>
#include <CASTL/CAVector.h>
#include <map>
#include <optional>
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
#if defined(CA_SHADER_LIFETIME_PROBES)
		bool controlledLifetime = false;
#endif
	};

	// Managed GPU resource
	struct ManagedGPUResource
	{
		vk::Buffer buffer;
		vk::Image image;
		vk::ImageView imageView;
		VmaAllocation allocation;
		void* mappedPtr;
		uint64_t aliasedOffset = 0;
		GraphLocalResource const* localResource;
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
		void SetShaderBufferLifetime(uint64_t resourceId, uint32_t firstBatch, uint32_t lastBatch);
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

		// Insert-only guard: whether a handle is ALREADY mapped to a resource. Used by the
		// top-level graph-resource Foreach so it never clobbers a per-pass registration that
		// carries the correct (vertex/index/attachment/sampled) usage.
		bool IsBufferHandleRegistered(BufferHandle const& handle) const;
		bool IsTextureHandleRegistered(ImageHandle const& handle) const;

		// Reverse lookup: resourceId for a registered handle, or 0 if not registered. D-B uses
		// this (after BuildResourceUsageRanges fills m_*Lifetimes) to extend each graph resource's
		// firstUseBatch/lastUseBatch with MarkResourceUse, so aliasing no longer relies on the
		// hardcoded batch 0 from the top-level Foreach. External/Backbuffer handles aren't mapped,
		// so they return 0 and are skipped (they're never aliased).
		uint64_t GetBufferHandleToResource(BufferHandle const& handle) const;
		uint64_t GetTextureHandleToResource(ImageHandle const& handle) const;

		// Get buffer/texture by handle (looks up registered handles, falls back to external)
		vk::Buffer GetBuffer(BufferHandle const& handle) const;
		vk::DeviceSize GetBufferSize(BufferHandle const& handle) const;
		vk::Image GetTexture(ImageHandle const& handle) const;
		vk::ImageView GetTextureView(ImageHandle const& handle) const;
		// fix-imgui-font-whitebox D1: resolve a sampled view honoring the bound GPUTextureView's
		// swizzle (threaded from VulkanResourceBindingInstance). Handle-only callers default to an
		// identity view via the one-arg overload.
		vk::ImageView GetTextureView(ImageHandle const& handle, GPUTextureView const& view) const;

		// Release all resources
		void ReleaseAllResources();

		// Get statistics
		size_t GetResourceCount() const { return m_Resources.size(); }
		uint64_t GetTotalMemoryUsed() const { return m_TotalMemoryUsed; }
		gpu_memory::Cycle CaptureAliasStatistics() const noexcept;

		// D-C cross-alias: expose the per-resource lifetimes and the persistent virtual allocs so
		// the executor can (a) detect graph resources aliasing the same (blockIndex, offset) and
		// (b) insert a vkMemoryBarrier at the later alias's first-use batch. GraphLocalResource has
		// firstUseBatch/lastUseBatch/type; VirtualResourceAllocation has offset/blockIndex.
		castl::unordered_map<uint64_t, GraphLocalResource> const& GetLocalResources() const { return m_LocalResources; }
		castl::unordered_map<uint64_t, VirtualResourceAllocation> const& GetPersistentVirtualAllocs() const { return m_AliasingManager.GetPersistentVirtualAllocs(); }

	private:
		// Phase A: create temp resources to query real memory requirements
		bool PhaseA_CreateTempResourcesAndGetReqs(castl::unordered_map<uint64_t, VkMemoryRequirements>& outMemReqs);

		// Phase B: bind a single buffer to aliased pool (shared with AddBuffer)
		bool BindBufferToAliasedPool(uint64_t id, VkDeviceMemory deviceMemory, void* poolMappedPtr);

		// Phase 2: bind all resources to physical memory at VirtualBlock offsets
		bool BindResourcesToPhysicalMemory();
		void RecordAliasBinding(GraphLocalResource const& resource, VmaAllocation allocation,
			uint32_t memoryType, uint64_t offset, vk::MemoryRequirements const& requirements) noexcept;
		void MarkLogicalBinding(uint64_t previous, uint64_t current) noexcept;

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
		uint64_t m_TotalMemoryUsed = 0;
	};
}
