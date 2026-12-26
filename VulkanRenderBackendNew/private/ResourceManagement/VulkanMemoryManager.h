#pragma once
#include <Utils/VulkanSubobjectBase.h>
#include <GPUMemoryLedger.h>
#include <vk_mem_alloc.h>
#include <atomic>
#include <CASTL/CAUnorderedMap.h>
#include <CASTL/CAVector.h>

namespace graphics_backend
{
	class VulkanMemoryManager : public VulkanSubobjectBase
	{
	public:
		VulkanMemoryManager() = default;
		// Owns a VMA allocator + the L3a allocation table. It must never be moved: a default move
		// would leave the moved-from m_Allocator non-null, so both objects would vmaDestroyAllocator
		// the same allocator (double-destroy). The backend holds it as a value member created by the
		// module factory (new/delete), so it is never moved.
		VulkanMemoryManager(VulkanMemoryManager&& other) noexcept = delete;
		VulkanMemoryManager& operator=(VulkanMemoryManager&& other) noexcept = delete;

		void Init(bool deviceMemoryBudgetEnabled);
		virtual void Release() override;

		VmaAllocator GetAllocator() const { return m_Allocator; }
		// Zero budgets denote unavailable heap readings. Uses the physical device, independently of ledger sampling.
		VkPhysicalDeviceMemoryBudgetPropertiesEXT ReadDriverBudgets() const;
		void CaptureStatistics(gpu_memory::Snapshot& snapshot) const;
		gpu_memory::Receipt TrackAllocation(VmaAllocation allocation, gpu_memory::Purpose purpose,
			gpu_memory::Measurement requested, VkDeviceSize alignment, uint64_t objects = 1,
			char const* source = "vma-allocation", char const* reason = "logical-size-unavailable") const noexcept;
		gpu_memory::Receipt TrackAliasBinding(uint32_t memoryType, gpu_memory::Measurement requested,
			VkDeviceSize alignment, bool requestOverflowed, bool logicalResource = true) const noexcept;
		gpu_memory::Receipt TrackExternalImport(uint32_t memoryType, VkDeviceSize alignment) const noexcept;
		gpu_memory::Receipt TrackDirectReadback(uint32_t memoryType, VkDeviceSize requested,
			VkMemoryRequirements const& requirements) const noexcept;

		// Buffer allocation
		VmaAllocation AllocateBuffer(vk::BufferCreateInfo const& bufferInfo
			, VmaAllocationCreateInfo const& allocInfo
			, vk::Buffer& outBuffer
			, VmaAllocationInfo* pAllocationInfo = nullptr
			, VulkanSubobjectBase* owner = nullptr
			, gpu_memory::Purpose purpose = gpu_memory::Purpose::Other
			, bool requestOverflowed = false
			, bool logicalResource = true);

		// Image allocation
		VmaAllocation AllocateImage(vk::ImageCreateInfo const& imageInfo
			, VmaAllocationCreateInfo const& allocInfo
			, vk::Image& outImage
			, VmaAllocationInfo* pAllocationInfo = nullptr
			, VulkanSubobjectBase* owner = nullptr
			, gpu_memory::Purpose purpose = gpu_memory::Purpose::Other
			, bool logicalResource = true);

		// Raw memory allocation (for aliasing pools, etc.)
		VkResult AllocateMemory(VmaAllocation& allocation, VkMemoryRequirements const& memReq
			, VmaAllocationCreateInfo const& allocInfo
			, VmaAllocationInfo* pAllocationInfo = nullptr
			, VulkanSubobjectBase* owner = nullptr
			, gpu_memory::Purpose purpose = gpu_memory::Purpose::Other);
		void FreeMemory(VmaAllocation allocation);

		// Map/Unmap
		void* MapMemory(VmaAllocation allocation);
		void UnmapMemory(VmaAllocation allocation);

		// Query allocation info (deviceMemory, offset, size, pMappedData)
		void GetAllocationInfo(VmaAllocation allocation, VmaAllocationInfo* outInfo) const
		{
			vmaGetAllocationInfo(m_Allocator, allocation, outInfo);
		}

		bool IsDedicated(VmaAllocation allocation) const noexcept
		{
			VmaAllocationInfo2 info{};
			vmaGetAllocationInfo2(m_Allocator, allocation, &info);
			return info.dedicatedMemory == VK_TRUE;
		}

		// Free
		void FreeBuffer(vk::Buffer buffer, VmaAllocation allocation);
		void FreeImage(vk::Image image, VmaAllocation allocation);

	private:
		// L3a (design D5, [AUDIT-R5-1]): register every live VMA allocation so backend
		// teardown can sweep any leftover before vmaDestroyAllocator. "Is this freed?" is
		// answered by presence in this table, NOT by a member flag on the owning object —
		// every release path (L1 deleter → VulkanX::Release → Free*, and L3a sweep →
		// owner->Release() → Free*) goes through the same idempotent Free*, so double-free
		// is structurally impossible.
		enum class Kind { Buffer, Image, Memory };
		struct AllocRecord
		{
			Kind kind;
			vk::Buffer buffer;
			vk::Image image;
			VulkanSubobjectBase* owner; // null == ownerless (aliased pool / raw / graph-local)
			gpu_memory::Receipt statistics;
#if defined(CA_SHADER_LIFETIME_PROBES)
			uint64_t graphOwner = 0;
#endif
		};
		AllocRecord& RegisterAllocation(VmaAllocation allocation, Kind kind, vk::Buffer buffer,
			vk::Image image, VulkanSubobjectBase* owner);
		castl::unordered_map<VmaAllocation, AllocRecord> m_Allocations;

		VmaAllocator m_Allocator = VK_NULL_HANDLE;
		bool m_MemoryBudgetEnabled = false;
		PFN_vkGetPhysicalDeviceMemoryProperties2 m_QueryMemoryProperties = nullptr;
		// Publication for samples during initialization. The ledger closes before teardown.
		std::atomic<VmaAllocator> m_StatisticsAllocator{VK_NULL_HANDLE};
	};
}
