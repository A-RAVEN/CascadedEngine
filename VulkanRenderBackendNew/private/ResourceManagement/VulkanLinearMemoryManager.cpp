#include <ResourceManagement/VulkanLinearMemoryManager.h>
#include <RenderBackend_Vulkan.h>
#include <ResourceManagement/VulkanMemoryManager.h>

namespace graphics_backend
{
	void VulkanLinearMemoryManager::Init(uint64_t pageSize)
	{
		m_PageSize = pageSize;
		m_Pages.clear();
		auto& stats = GetApp()->MemoryStatistics();
		if (stats.Enabled())
		{
			m_Statistics.slot = stats.NextSlot();
			stats.SetContext(m_Statistics);
		}
	}

	void VulkanLinearMemoryManager::Release()
	{
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		auto device = GetDevice();
		auto& memoryManager = GetApp()->GetMemoryManager();
		auto allocator = memoryManager.GetAllocator();

		for (auto& page : m_Pages)
		{
			if (page.buffer)
			{
				device.destroyBuffer(page.buffer);
			}
			if (page.allocation)
			{
				vmaFreeMemory(allocator, page.allocation);
			}
		}
		m_Pages.clear();
	}

	void VulkanLinearMemoryManager::AllocatePage()
	{
		auto device = GetDevice();
		auto& memoryManager = GetApp()->GetMemoryManager();
		auto allocator = memoryManager.GetAllocator();
		auto& stats = GetApp()->MemoryStatistics();

		vk::BufferCreateInfo bufferInfo{};
		bufferInfo.size = m_PageSize;
		bufferInfo.usage = vk::BufferUsageFlagBits::eTransferSrc;
		bufferInfo.sharingMode = vk::SharingMode::eExclusive;

		VmaAllocationCreateInfo allocInfo{};
		allocInfo.usage = VMA_MEMORY_USAGE_CPU_ONLY;
		allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

		VkBuffer vkBuffer;
		VmaAllocation allocation;
		VmaAllocationInfo allocResultInfo{};

		VkBufferCreateInfo vkBufferInfo = static_cast<VkBufferCreateInfo>(bufferInfo);
		VkResult result = vmaCreateBuffer(allocator, &vkBufferInfo, &allocInfo,
			&vkBuffer, &allocation, &allocResultInfo);

		if (result != VK_SUCCESS)
		{
			if (result == VK_ERROR_DEVICE_LOST) throw vk::DeviceLostError("Vulkan upload staging page allocation");
			CA_LOG_ERR("VulkanLinearMemoryManager: Failed to allocate page of {} bytes", m_PageSize);
			return;
		}
		if (!allocResultInfo.pMappedData)
		{
			vmaDestroyBuffer(allocator, vkBuffer, allocation);
			CA_LOG_ERR("VulkanLinearMemoryManager: Staging page has no mapped memory");
			return;
		}

		try
		{
			Page page;
			page.buffer = vk::Buffer(vkBuffer);
			page.allocation = allocation;
			page.mappedPtr = allocResultInfo.pMappedData;
			page.size = m_PageSize;
			page.currentOffset = 0;
			m_Pages.push_back(std::move(page));
		}
		catch (...)
		{
			vmaDestroyBuffer(allocator, vkBuffer, allocation);
			CA_LOG_ERR("VulkanLinearMemoryManager: AllocatePage push_back failed, destroying buffer");
			throw;
		}
		if (stats.Enabled())
		{
			auto const requirements = device.getBufferMemoryRequirements(vk::Buffer(vkBuffer));
			m_Pages.back().statistics = memoryManager.TrackAllocation(allocation, gpu_memory::Purpose::Upload,
				m_PageSize, requirements.alignment, 1, "vma-upload-page");
			if (!gpu_memory::Add(m_Statistics.pages, 1) || !gpu_memory::Add(m_Statistics.capacity, m_PageSize))
				stats.Fail();
		}
	}

	VulkanLinearMemoryManager::StagingAllocation VulkanLinearMemoryManager::AllocUploadStagingBuffer(
		uint64_t size, uint64_t alignment)
	{
		auto& stats = GetApp()->MemoryStatistics();
		auto mutation = stats.Mutate();
		if (stats.Enabled() && !gpu_memory::Add(m_Statistics.current.requests, 1))
			stats.Fail();

		// Try to allocate from the last page first
		if (!m_Pages.empty())
		{
			Page& lastPage = m_Pages.back();
			uint64_t alignedOffset = (lastPage.currentOffset + alignment - 1) & ~(alignment - 1);

			if (alignedOffset <= lastPage.size && size <= lastPage.size - alignedOffset)
			{
				auto const occupied = alignedOffset + size - lastPage.currentOffset;
				lastPage.currentOffset = alignedOffset + size;
				RecordStagingUse(lastPage, occupied, size, false);
				return {
					lastPage.buffer,
					alignedOffset,
					static_cast<uint8_t*>(lastPage.mappedPtr) + alignedOffset,
					size
				};
			}
		}

		// Need a new page
		// F18: reject oversized allocations BEFORE allocating a fresh page — a new
		// (up to 64MB) page would otherwise sit in m_Pages permanently unused.
		if (size > m_PageSize)
		{
			CA_LOG_ERR("VulkanLinearMemoryManager: Allocation size {} exceeds page size {}, cannot allocate", size, m_PageSize);
			return {};
		}

		// F18a: AllocatePage() can fail silently (VMA error). If the previous page was
		// full, falling through to m_Pages.back() would return a STALE allocation
		// reusing already-consumed staging memory — return failure instead.
		size_t pageCountBefore = m_Pages.size();
		AllocatePage();
		if (m_Pages.size() <= pageCountBefore)
		{
			CA_LOG_ERR("VulkanLinearMemoryManager: AllocatePage failed (VMA), allocation of {} bytes aborted", size);
			return {};
		}

		Page& newPage = m_Pages.back();
		uint64_t alignedOffset = 0;

		newPage.currentOffset = alignedOffset + size;
		RecordStagingUse(newPage, size, size, true);
		return {
			newPage.buffer,
			alignedOffset,
			static_cast<uint8_t*>(newPage.mappedPtr) + alignedOffset,
			size
		};
	}

	void VulkanLinearMemoryManager::Reset()
	{
		auto& stats = GetApp()->MemoryStatistics();
		auto mutation = stats.Mutate();
		// F19 PRECONDITION: rewinding page offsets reuses staging regions that GPU work
		// may still reference. This is safe ONLY because the caller guarantees GPU
		// completion before Reset() — VulkanFrameContext::Aquire() runs after
		// SubmitBatches' queue completion waits (single frame in flight). If async
		// frames-in-flight are introduced, per-page fence tracking MUST be added here.
		// Trim old pages: AllocUploadStagingBuffer only probes m_Pages.back(),
		// so pages before the last are dead weight. Keep at least 1 page.
		if (m_Pages.size() > 1)
		{
			auto device = GetDevice();
			auto& memoryManager = GetApp()->GetMemoryManager();
			auto allocator = memoryManager.GetAllocator();

			for (size_t i = 0; i + 1 < m_Pages.size(); ++i)
			{
				if (m_Pages[i].buffer)
					device.destroyBuffer(m_Pages[i].buffer);
				if (m_Pages[i].allocation)
					vmaFreeMemory(allocator, m_Pages[i].allocation);
			}

			Page lastPage = std::move(m_Pages.back());
			m_Pages.clear();
			m_Pages.push_back(std::move(lastPage));
		}

		for (auto& page : m_Pages)
		{
			page.currentOffset = 0;
		}
		if (stats.Enabled())
		{
			if (m_Statistics.current.sequence)
				m_Statistics.previous = m_Statistics.current;
			m_Statistics.current = {};
			m_Statistics.pages = m_Pages.size();
			m_Statistics.capacity = m_Pages.empty() ? 0 : m_Pages.back().size;
			SetCycleState("idle");
		}
	}

	void VulkanLinearMemoryManager::BeginCycle() noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return;
		m_Statistics.current.sequence = stats.NextCycle();
		SetCycleState("recording");
	}

	void VulkanLinearMemoryManager::SetCycleState(char const* state) noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return;
		try
		{
			m_Statistics.state = state;
			stats.SetContext(m_Statistics);
		}
		catch (...)
		{
			stats.Fail();
		}
	}

	void VulkanLinearMemoryManager::RecordStagingUse(Page& page, uint64_t occupied, uint64_t payload, bool created) noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return;
		auto& cycle = m_Statistics.current;
		if (!gpu_memory::Add(cycle.payload, payload) || !gpu_memory::Add(cycle.occupied, occupied))
			stats.Fail();
		if (page.lastUsedCycle != cycle.sequence)
		{
			page.lastUsedCycle = cycle.sequence;
			auto& pageEvent = created ? cycle.createdPages : cycle.reusedPages;
			if (!gpu_memory::Add(cycle.pagesUsed, 1) || !gpu_memory::Add(pageEvent, 1))
				stats.Fail();
		}
	}

	void VulkanLinearMemoryManager::RecordAliasStatistics(gpu_memory::Cycle const& aliases) noexcept
	{
		if (!GetApp()->MemoryStatistics().Enabled()) return;
		auto& cycle = m_Statistics.current;
		cycle.aliasBindings = aliases.aliasBindings;
		cycle.aliasReusedBindings = aliases.aliasReusedBindings;
		cycle.aliasUnreferenced = aliases.aliasUnreferenced;
		cycle.aliasAllocations = aliases.aliasAllocations;
		cycle.aliasBytes = aliases.aliasBytes;
		cycle.aliasVirtualBytes = aliases.aliasVirtualBytes;
		cycle.aliasRequested = aliases.aliasRequested;
		cycle.aliasUnknown = aliases.aliasUnknown;
	}
}
