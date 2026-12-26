#pragma once

#include <Utils/VulkanSubobjectBase.h>
#include <GPUMemoryStatistics.h>
#include <CASTL/CAVector.h>
#include <CASTL/CAUnorderedMap.h>
#include <vk_mem_alloc.h>

namespace graphics_backend
{
	struct ResourceLifetime
	{
		uint32_t startBatch;
		uint32_t endBatch;
		uint64_t size;
		uint64_t alignment;
		bool isBuffer;
		uint32_t memoryTypeBits = 0;
		bool dedicated = false;

		auto operator<=>(ResourceLifetime const& other) const = default;
	};

	struct AliasedAllocation
	{
		VmaAllocation allocation;
		void* mappedPtr;
		uint64_t offset;
		uint64_t size;
		VkDeviceMemory deviceMemory = VK_NULL_HANDLE;
	};

	struct VirtualBlockPool
	{
		VmaVirtualBlock virtualBlock = VK_NULL_HANDLE;
		VmaAllocation physicalAllocation = VK_NULL_HANDLE;
		VkDeviceMemory deviceMemory = VK_NULL_HANDLE;
		void* mappedPtr = nullptr;
		// Bind at blockOffset + resource offset. mappedPtr already includes blockOffset.
		uint64_t blockOffset = 0;
		uint64_t physicalSize = 0;
		uint32_t memoryTypeIndex = 0;
		bool isBufferPool = true;
		bool retired = true;
		uint64_t capacity = 0;
		uint32_t group = UINT32_MAX;
		uint64_t epoch = 0;
		uint64_t granularity = 0;
#if defined(CA_SHADER_LIFETIME_PROBES)
		uint64_t allocationEpoch = 0;
#endif
		uint64_t peak = 0;
		uint64_t alignment = 1;
	};

	struct VirtualResourceAllocation
	{
		VmaVirtualAllocation virtualAlloc = VK_NULL_HANDLE;
		uint64_t offset = 0;
		uint64_t size = 0;
		uint32_t endBatch = 0;
		uint32_t blockIndex = 0;
		uint32_t group = UINT32_MAX;
		uint64_t epoch = 0;
	};

	class VulkanResourceAliasing : public VulkanSubobjectBase
	{
	public:
		void Init();
		void Release() override;

		void RegisterResource(uint64_t resourceId, ResourceLifetime const& lifetime);
		void UnregisterResource(uint64_t resourceId);
		void ExtendResourceLifetime(uint64_t resourceId, uint32_t startBatch, uint32_t endBatch);
		void RequireDedicated(uint64_t id) { m_ResourceLifetimes.at(id).dedicated = true; }
		bool Grouped(uint64_t id) const { return m_ResourceGroups.find(id) != m_ResourceGroups.end(); }
		size_t GroupedCount() const { return m_ResourceGroups.size(); }
		uint64_t Epoch() const { return m_Epoch; }
		bool PrepareRequirements(castl::unordered_map<uint64_t, VkMemoryRequirements> const& requirements);

		// Legacy mapped pool. Capacity and the used tail are tracked separately.
		AliasedAllocation GetAliasedAllocation(uint64_t resourceId) const;
		bool AllocateAliasedPool(uint64_t totalSize, uint32_t memoryTypeBits = 0xFFFFFFFF);
		bool PlanSinglePool(castl::vector<uint64_t> const& ids, uint32_t type);
		void FreeAliasedPool();
		void UpdateAliasedAllocationForLateResource(uint64_t resourceId, AliasedAllocation const& alloc, uint64_t alignedSize);

		bool IsPoolAllocated() const { return m_AliasedPoolAllocation != VK_NULL_HANDLE; }
		VmaAllocation GetPoolAllocation() const { return m_AliasedPoolAllocation; }
		void* GetMappedPtr() const { return m_AliasedPoolMappedPtr; }
		VkDeviceMemory GetPoolDeviceMemory() const { return m_AliasedPoolDeviceMemory; }
		uint32_t GetPoolMemoryType() const { return m_AliasedPoolMemoryType; }
		uint64_t GetPoolBlockOffset() const { return m_AliasedPoolBlockOffset; }
		uint64_t GetPoolCapacity() const { return m_AliasedPoolCapacity; }
		uint64_t GetTotalAliasedSize() const { return m_TotalAliasedSize; }

		VkResult CreateVirtualBlocks(castl::vector<castl::vector<uint64_t>> const& arrivals);
		void DestroyVirtualBlocks();
		bool AllocResource(uint64_t resourceId, uint64_t size, uint64_t alignment,
			uint32_t startBatch, uint32_t endBatch, bool isBuffer,
			uint64_t& outOffset, uint32_t& outBlockIndex);
		void FreeResourcesUpToBatch(uint32_t batchIndex);
#if defined(CA_SHADER_LIFETIME_PROBES)
		bool ReserveBufferPlacements(castl::vector<uint64_t> const& resourceIds,
			castl::unordered_map<uint64_t, VkMemoryRequirements> const& requirements);
#endif
		uint64_t GetPeakVirtualUsage(uint32_t blockIndex) const;
		VkResult CommitVirtualAllocations();

		// Call after the graph's bound native objects have been released from a retired slot.
		void ResetVirtualBlocks();

		void CaptureMemoryTotals(gpu_memory::Cycle& cycle) const noexcept;
		VirtualBlockPool const* GetBlockPool(uint32_t blockIndex) const;
		auto const& GetActiveVirtualAllocs() const { return m_ActiveVirtualAllocs; }

		// Keep the complete interval history after the active virtual entries are freed.
		auto const& GetPersistentVirtualAllocs() const { return m_PersistentVirtualAllocs; }

	private:
		struct MemoryGroup
		{
			uint32_t types = 0;
			bool isBuffer = false;
			castl::vector<uint32_t> blocks;
#if defined(CA_SHADER_LIFETIME_PROBES)
			uint32_t allocated = 0;
#endif
		};

		VkResult AddBlock(uint32_t group, uint64_t need, uint64_t alignment);
		void FreePhysicalBlock(uint32_t index);
		bool AllocateAliasedPoolMemory(VkMemoryRequirements const& req);

		castl::unordered_map<uint64_t, ResourceLifetime> m_ResourceLifetimes;
		castl::unordered_map<uint64_t, AliasedAllocation> m_AliasedAllocations;

		VmaAllocation m_AliasedPoolAllocation = VK_NULL_HANDLE;
		VkDeviceMemory m_AliasedPoolDeviceMemory = VK_NULL_HANDLE;
		uint32_t m_AliasedPoolMemoryType = 0;
		void* m_AliasedPoolMappedPtr = nullptr;
		uint64_t m_AliasedPoolBlockOffset = 0;
		uint64_t m_AliasedPoolCapacity = 0;
		uint64_t m_TotalAliasedSize = 0;

		castl::vector<MemoryGroup> m_Groups;
		castl::unordered_map<uint64_t, uint32_t> m_ResourceGroups;
		castl::vector<VirtualBlockPool> m_BlockPools;
		castl::unordered_map<uint64_t, VirtualResourceAllocation> m_ActiveVirtualAllocs;
		castl::unordered_map<uint64_t, VirtualResourceAllocation> m_PersistentVirtualAllocs;
		uint64_t m_Epoch = 0;
		uint32_t m_BlockCount = 0;
		static constexpr uint64_t DefaultBlockSize = 256 * 1024 * 1024;
	};
}
