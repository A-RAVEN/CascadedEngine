#include "../../../Tools/GpuSyncTrace.h"
#include <ResourceManagement/VulkanMemoryManager.h>
#include <RenderBackend_Vulkan.h>
#include <Utils/VulkanDebug.h>
#include <Utils/VulkanVMAUtils.h>

#if defined(CA_SHADER_LIFETIME_PROBES)
namespace
{
	uint64_t TraceGraphAllocation(VmaAllocator allocator, VmaAllocation allocation, vk::PhysicalDevice device, unsigned kind)
	{
		if (!gs_trace::enabled()) return 0;
		VmaAllocationInfo info{};
		vmaGetAllocationInfo(allocator, allocation, &info);
		auto const props = device.getMemoryProperties().memoryTypes[info.memoryType].propertyFlags;
		GS_EVENT("allocation alloc=%llu heap=%llu base=%llu capacity=%llu type=%u props=%u mapped=%llu kind=%u",
			gs_trace::id(allocation), gs_trace::id(info.deviceMemory), gs_trace::id(info.offset), gs_trace::id(info.size),
			info.memoryType, unsigned(static_cast<VkMemoryPropertyFlags>(props)), gs_trace::id(info.pMappedData), kind);
		return gs_trace::execution.load();
	}
}
#endif

namespace graphics_backend
{
	namespace
	{
		std::string HeapName(uint32_t index)
		{
			return "heap-" + std::to_string(index);
		}

		std::string AllocationHeap(VmaAllocator allocator, uint32_t memoryType)
		{
			VkPhysicalDeviceMemoryProperties const* properties = nullptr;
			vmaGetMemoryProperties(allocator, &properties);
			return HeapName(properties->memoryTypes[memoryType].heapIndex);
		}
	}

	void VulkanMemoryManager::Init()
	{
		auto& stats = GetApp()->MemoryStatistics();
		auto mutation = stats.Mutate();
		VmaAllocatorCreateInfo allocatorInfo = {};
		allocatorInfo.physicalDevice = GetPhysicalDevice();
		allocatorInfo.device = GetDevice();
		allocatorInfo.instance = GetInstance();
		allocatorInfo.vulkanApiVersion = VULKAN_API_VERSION_IN_USE;

		VmaVulkanFunctions vmaFuncs{};
		FillVmaVulkanFunctions(vmaFuncs);
		allocatorInfo.pVulkanFunctions = &vmaFuncs;

		VkResult result = vmaCreateAllocator(&allocatorInfo, &m_Allocator);
		VK_RESULT_CHECK(result);
		if (stats.Enabled())
			m_StatisticsAllocator.store(m_Allocator, std::memory_order_release);
		CA_LOG_INFO("VulkanMemoryManager initialized successfully");
	}

	void VulkanMemoryManager::Release()
	{
		if (m_Allocator != VK_NULL_HANDLE)
		{
			// L3a (design D5, [AUDIT-R5-1]): sweep remaining allocations BEFORE destroying the
			// allocator — vmaDestroyAllocator asserts if any allocation is still outstanding.
			// Maintain the table as the single "is this freed?" authority at every step:
			//  (a) snapshot owners (collect only — owner->Release() erases table entries, so an
			//      iterator over m_Allocations would be invalidated mid-sweep).
			//  (b) owner-live (count still >0, dragged to teardown) → virtual Release(): clears the
			//      object's m_Allocation, then the idempotent Free* erases the table entry. The
			//      object's later destruction then sees m_Allocation==null → no-op, no double-free,
			//      no deref of a pApp/device already torn down.
			//  (c) remaining ownerless (aliased pool physical block / virtual-block commit / raw /
			//      graph-local) → idempotent Free* per kind.
			if (!m_Allocations.empty())
			{
				castl::vector<VulkanSubobjectBase*> owners;
				owners.reserve(m_Allocations.size());
				for (auto& [alloc, rec] : m_Allocations)
				{
					if (rec.owner) owners.push_back(rec.owner);
				}
				for (auto* owner : owners)
				{
					owner->Release();
				}

				castl::vector<VmaAllocation> stale;
				stale.reserve(m_Allocations.size());
				for (auto& [alloc, rec] : m_Allocations)
				{
					stale.push_back(alloc);
				}
				for (auto alloc : stale)
				{
					auto it = m_Allocations.find(alloc);
					if (it == m_Allocations.end()) continue;
					switch (it->second.kind)
					{
					case Kind::Buffer: FreeBuffer(it->second.buffer, alloc); break;
					case Kind::Image: FreeImage(it->second.image, alloc); break;
					case Kind::Memory: FreeMemory(alloc); break;
					}
				}
			}

			m_StatisticsAllocator.store(VK_NULL_HANDLE, std::memory_order_release);
			vmaDestroyAllocator(m_Allocator);
			m_Allocator = VK_NULL_HANDLE;
			CA_LOG_INFO("VulkanMemoryManager released");
		}
	}

	void VulkanMemoryManager::CaptureStatistics(gpu_memory::Snapshot& snapshot) const
	{
		auto const allocator = m_StatisticsAllocator.load(std::memory_order_acquire);
		if (!allocator)
		{
			snapshot.status = gpu_memory::Status::Incomplete;
			snapshot.reason = "vma-allocator-unavailable";
			return;
		}

		VkPhysicalDeviceMemoryProperties const* properties = nullptr;
		vmaGetMemoryProperties(allocator, &properties);
		VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
		vmaGetHeapBudgets(allocator, budgets);
		bool const detailed = snapshot.mode == gpu_memory::Mode::Detailed;
		VmaTotalStatistics statistics{};
		if (detailed)
			vmaCalculateStatistics(allocator, &statistics);

		for (uint32_t index = 0; index < properties->memoryHeapCount; ++index)
		{
			gpu_memory::Domain domain;
			domain.allocator = "vma";
			domain.domain = HeapName(index);
			domain.source = detailed ? "vmaCalculateStatistics" : "vmaGetHeapBudgets";
			domain.source += (properties->memoryHeaps[index].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
				? " (device-local heap" : " (non-device-local heap";
			for (uint32_t type = 0; type < properties->memoryTypeCount; ++type)
			{
				auto const& memoryType = properties->memoryTypes[type];
				if (memoryType.heapIndex == index && (memoryType.propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
				{
					domain.source += ", host-visible type available";
					break;
				}
			}
			domain.source += ")";

			auto const& heap = statistics.memoryHeap[index];
			auto const& totals = detailed ? heap.statistics : budgets[index].statistics;
			domain.blocks = totals.blockCount;
			domain.capacity = totals.blockBytes;
			domain.allocations = totals.allocationCount;
			domain.allocated = totals.allocationBytes;
			if (detailed)
			{
				domain.ranges = heap.unusedRangeCount;
				domain.largest = heap.unusedRangeCount ? heap.unusedRangeSizeMax : 0;
			}
			else
				domain.rangeReason = "not-requested";
			snapshot.domains.push_back(std::move(domain));

			// Device creation does not enable VK_EXT_memory_budget. VMA supplies its estimate.
			snapshot.budgets.push_back({HeapName(index), "vma-estimate", budgets[index].usage,
				budgets[index].budget, "VK_EXT_memory_budget-not-enabled"});
		}
	}

	gpu_memory::Receipt VulkanMemoryManager::TrackAllocation(VmaAllocation allocation, gpu_memory::Purpose purpose,
		gpu_memory::Measurement requested, VkDeviceSize alignment, uint64_t objects,
		char const* source, char const* reason) const noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return {};
		try
		{
			VmaAllocationInfo2 info{};
			vmaGetAllocationInfo2(m_Allocator, allocation, &info);
			return stats.Track({purpose, requested, info.allocationInfo.size, alignment,
				source, AllocationHeap(m_Allocator, info.allocationInfo.memoryType),
				objects, 0, false, info.dedicatedMemory == VK_TRUE, requested ? "" : reason});
		}
		catch (...)
		{
			stats.Fail();
			return {};
		}
	}

	gpu_memory::Receipt VulkanMemoryManager::TrackAliasBinding(uint32_t memoryType, gpu_memory::Measurement requested,
		VkDeviceSize alignment, bool requestOverflowed, bool logicalResource) const noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return {};
		try
		{
			if (!logicalResource)
				return stats.Track({gpu_memory::Purpose::Graph, std::nullopt, std::nullopt, alignment,
					"vulkan-unreferenced-alias-binding", AllocationHeap(m_Allocator, memoryType),
					0, 0, false, false, "native-binding-without-logical-resource"});
			char const* reason = requested ? "shared-alias-allocation"
				: (requestOverflowed ? "descriptor-size-overflow" : "image-logical-size-unavailable");
			return stats.Track({gpu_memory::Purpose::Graph, requested, std::nullopt, alignment,
				"vulkan-alias-binding", AllocationHeap(m_Allocator, memoryType), 1, 0, false, false, reason});
		}
		catch (...)
		{
			stats.Fail();
			return {};
		}
	}

	gpu_memory::Receipt VulkanMemoryManager::TrackExternalImport(uint32_t memoryType, VkDeviceSize alignment) const noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return {};
		try
		{
			return stats.Track({gpu_memory::Purpose::External, std::nullopt, std::nullopt, alignment,
				"vulkan-import-win32-d3d11-texture", AllocationHeap(m_Allocator, memoryType),
				1, 0, false, false, "borrowed-external-storage"});
		}
		catch (...)
		{
			stats.Fail();
			return {};
		}
	}

	gpu_memory::Receipt VulkanMemoryManager::TrackDirectReadback(uint32_t memoryType, VkDeviceSize requested,
		VkMemoryRequirements const& requirements) const noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return {};
		try
		{
			return stats.Track({gpu_memory::Purpose::Readback, requested, requirements.size, requirements.alignment,
				"vulkan-direct-region-readback-vk-memory-requirements", AllocationHeap(m_Allocator, memoryType),
				1, 0, true, true});
		}
		catch (...)
		{
			stats.Fail();
			return {};
		}
	}

	VmaAllocation VulkanMemoryManager::AllocateBuffer(vk::BufferCreateInfo const& bufferInfo
		, VmaAllocationCreateInfo const& allocInfo
		, vk::Buffer& outBuffer
		, VmaAllocationInfo* pAllocationInfo
		, VulkanSubobjectBase* owner
		, gpu_memory::Purpose purpose
		, bool requestOverflowed
		, bool logicalResource)
	{
		auto& stats = GetApp()->MemoryStatistics();
		auto mutation = stats.Mutate();
		VkBuffer buffer;
		VmaAllocation allocation;

		VkResult result = vmaCreateBuffer(m_Allocator
			, reinterpret_cast<VkBufferCreateInfo const*>(&bufferInfo)
			, &allocInfo
			, &buffer
			, &allocation
			, pAllocationInfo);

		if (result != VK_SUCCESS)
		{
			CA_LOG_ERR("Failed to allocate Vulkan buffer: {}", (int)result);
			outBuffer = vk::Buffer{};
			return VK_NULL_HANDLE;
		}

		outBuffer = buffer;
		auto& record = m_Allocations[allocation];
		record = { Kind::Buffer, buffer, vk::Image{}, owner };
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (purpose == gpu_memory::Purpose::Graph)
			record.graphOwner = TraceGraphAllocation(m_Allocator, allocation, GetPhysicalDevice(), 1);
#endif
		if (stats.Enabled())
		{
			auto const requirements = GetDevice().getBufferMemoryRequirements(outBuffer);
			if (logicalResource)
				record.statistics = TrackAllocation(allocation, purpose,
					requestOverflowed ? std::nullopt : gpu_memory::Measurement(bufferInfo.size), requirements.alignment,
					1, "vma-allocation", "descriptor-size-overflow");
			else
				record.statistics = TrackAllocation(allocation, purpose, std::nullopt, requirements.alignment,
					0, "vma-unreferenced-allocation", "native-allocation-without-logical-resource");
		}
		return allocation;
	}

	VmaAllocation VulkanMemoryManager::AllocateImage(vk::ImageCreateInfo const& imageInfo
		, VmaAllocationCreateInfo const& allocInfo
		, vk::Image& outImage
		, VmaAllocationInfo* pAllocationInfo
		, VulkanSubobjectBase* owner
		, gpu_memory::Purpose purpose
		, bool logicalResource)
	{
		auto& stats = GetApp()->MemoryStatistics();
		auto mutation = stats.Mutate();
		VkImage image;
		VmaAllocation allocation;

		VkResult result = vmaCreateImage(m_Allocator
			, reinterpret_cast<VkImageCreateInfo const*>(&imageInfo)
			, &allocInfo
			, &image
			, &allocation
			, pAllocationInfo);

		if (result != VK_SUCCESS)
		{
			CA_LOG_ERR("Failed to allocate Vulkan image: {}", (int)result);
			outImage = vk::Image{};
			return VK_NULL_HANDLE;
		}

		outImage = image;
		auto& record = m_Allocations[allocation];
		record = { Kind::Image, vk::Buffer{}, image, owner };
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (purpose == gpu_memory::Purpose::Graph)
			record.graphOwner = TraceGraphAllocation(m_Allocator, allocation, GetPhysicalDevice(), 2);
#endif
		if (stats.Enabled())
		{
			auto const requirements = GetDevice().getImageMemoryRequirements(outImage);
			if (logicalResource)
				record.statistics = TrackAllocation(allocation, purpose, std::nullopt, requirements.alignment);
			else
				record.statistics = TrackAllocation(allocation, purpose, std::nullopt, requirements.alignment,
					0, "vma-unreferenced-allocation", "native-allocation-without-logical-resource");
		}
		return allocation;
	}

	VmaAllocation VulkanMemoryManager::AllocateMemory(VkMemoryRequirements const& memReq
		, VmaAllocationCreateInfo const& allocInfo
		, VmaAllocationInfo* pAllocationInfo
		, VulkanSubobjectBase* owner
		, gpu_memory::Purpose purpose)
	{
		auto& stats = GetApp()->MemoryStatistics();
		auto mutation = stats.Mutate();
		VmaAllocation allocation;
		VkResult result = vmaAllocateMemory(m_Allocator, &memReq, &allocInfo, &allocation, pAllocationInfo);
		if (result != VK_SUCCESS)
		{
			CA_LOG_ERR("Failed to allocate raw Vulkan memory: {}", (int)result);
			return VK_NULL_HANDLE;
		}
		auto& record = m_Allocations[allocation];
		record = { Kind::Memory, vk::Buffer{}, vk::Image{}, owner };
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (purpose == gpu_memory::Purpose::Graph)
			record.graphOwner = TraceGraphAllocation(m_Allocator, allocation, GetPhysicalDevice(), 0);
#endif
		if (stats.Enabled())
			record.statistics = TrackAllocation(allocation, purpose, std::nullopt, memReq.alignment,
				0, "vma-alias-pool", "separate-physical-alias-allocation");
		return allocation;
	}

	void VulkanMemoryManager::FreeMemory(VmaAllocation allocation)
	{
		auto it = m_Allocations.find(allocation);
		if (it == m_Allocations.end()) return;
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		vmaFreeMemory(m_Allocator, allocation);
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (it->second.graphOwner)
			GS_EVENT("dealloc alloc=%llu ownerg=%llu", gs_trace::id(allocation), gs_trace::id(it->second.graphOwner));
#endif
		m_Allocations.erase(it);
	}

	void* VulkanMemoryManager::MapMemory(VmaAllocation allocation)
	{
		void* pData = nullptr;
		VkResult result = vmaMapMemory(m_Allocator, allocation, &pData);
		if (result != VK_SUCCESS)
		{
			CA_LOG_ERR("Failed to map Vulkan memory: {}", (int)result);
			return nullptr;
		}
		return pData;
	}

	void VulkanMemoryManager::UnmapMemory(VmaAllocation allocation)
	{
		vmaUnmapMemory(m_Allocator, allocation);
	}

	void VulkanMemoryManager::FreeBuffer(vk::Buffer buffer, VmaAllocation allocation)
	{
		auto it = m_Allocations.find(allocation);
		if (it == m_Allocations.end()) return;
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		if (buffer && allocation)
		{
			vmaDestroyBuffer(m_Allocator, buffer, allocation);
		}
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (it->second.graphOwner)
			GS_EVENT("dealloc alloc=%llu ownerg=%llu", gs_trace::id(allocation), gs_trace::id(it->second.graphOwner));
#endif
		m_Allocations.erase(it);
	}

	void VulkanMemoryManager::FreeImage(vk::Image image, VmaAllocation allocation)
	{
		auto it = m_Allocations.find(allocation);
		if (it == m_Allocations.end()) return;
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		if (image && allocation)
		{
			vmaDestroyImage(m_Allocator, image, allocation);
		}
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (it->second.graphOwner)
			GS_EVENT("dealloc alloc=%llu ownerg=%llu", gs_trace::id(allocation), gs_trace::id(it->second.graphOwner));
#endif
		m_Allocations.erase(it);
	}
}
