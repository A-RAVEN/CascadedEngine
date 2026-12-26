#include <ResourceManagement/VulkanLinearMemoryManager.h>
#include <RenderBackend_Vulkan.h>
#include <ResourceManagement/VulkanMemoryManager.h>
#include "../../../Tools/GpuSyncTrace.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <optional>

namespace
{
	constexpr uint64_t FirstPageBytes = 64u << 10;
	constexpr uint64_t MaxPageBytes = 1u << 20;
	constexpr uint64_t ResidentBudget = 2u << 20;
	constexpr unsigned ColdCycles = 2;

	// Computes an aligned range without assuming power-of-two caller alignment.
	std::optional<uint64_t> Fit(uint64_t end, uint64_t capacity, uint64_t bytes, uint64_t alignment)
	{
		auto const remaining = capacity - end;
		auto const remainder = end % alignment;
		auto const pad = remainder ? alignment - remainder : 0;
		if (pad > remaining || bytes > remaining - pad) return {};
		return end + pad;
	}

#if defined(CA_SHADER_LIFETIME_PROBES)
	std::atomic<unsigned> armed{0};
	constexpr unsigned Hit = 7;
	bool Inject(bool temporary, unsigned stage)
	{
		auto action = (temporary ? 3u : 0u) + stage;
		if (!armed.compare_exchange_strong(action, Hit)) return false;
		GS_EVENT("vstagefault action=%u", action);
		return true;
	}
#endif
}

#if defined(CA_SHADER_LIFETIME_PROBES)
extern "C" __declspec(dllexport) bool TestVulkanStagingFault(unsigned action) noexcept
{
	if (!action) return armed.exchange(0) == Hit;
	if (action > 6) return false;
	unsigned expected = 0;
	return armed.compare_exchange_strong(expected, action);
}
#endif

namespace graphics_backend
{
	void VulkanLinearMemoryManager::Init()
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (stats.Enabled())
		{
			m_Statistics.slot = stats.NextSlot();
			stats.SetContext(m_Statistics);
		}
	}

	void VulkanLinearMemoryManager::TraceRelease(Page const& page, unsigned reason) const
	{
		GS_EVENT("vfree slot=%llu cycle=%llu res=%llu alloc=%llu bytes=%llu temporary=%u reason=%u heap=%u context=%llu",
			m_Statistics.slot, m_Cycle, gs_trace::id(page.buffer), gs_trace::id(page.allocation),
			page.info.size, unsigned(page.temporary), reason, page.heap, gs_trace::id(this));
	}

	void VulkanLinearMemoryManager::ClearTemporary(unsigned reason)
	{
		m_Tails.clear();
		for (auto const& page : m_Temporary) TraceRelease(*page, reason);
		m_Temporary.clear();
		m_Statistics.temporaryBytes = 0;
	}

	void VulkanLinearMemoryManager::Release()
	{
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		ClearTemporary(3);
		for (auto const& page : m_Pages) TraceRelease(*page, 3);
		m_Pages.clear();
		m_Capacity = 0;
		m_Statistics.pages = m_Statistics.capacity = 0;
		m_Statistics.current = {};
		SetCycleState("idle");
	}

	std::unique_ptr<VulkanLinearMemoryManager::Page> VulkanLinearMemoryManager::CreatePage(uint64_t bytes, bool temporary)
	{
		auto& memory = GetApp()->GetMemoryManager();
		auto page = std::make_unique<Page>();
		page->allocator = memory.GetAllocator();
		auto const& queues = GetApp()->GetQueueContext();
		auto const graphics = queues.GetGraphicsQueueFamily();
		auto const compute = queues.GetComputeQueueFamily();
		std::array<uint32_t, 2> families{uint32_t(graphics), uint32_t(compute)};
		bool const concurrent = compute >= 0 && compute != graphics;

		VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		buffer.size = bytes;
		buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
		buffer.sharingMode = concurrent ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
		buffer.queueFamilyIndexCount = concurrent ? uint32_t(families.size()) : 0;
		buffer.pQueueFamilyIndices = concurrent ? families.data() : nullptr;
		VmaAllocationCreateInfo allocation{};
		allocation.usage = VMA_MEMORY_USAGE_AUTO;
		allocation.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;

		VkResult status =
#if defined(CA_SHADER_LIFETIME_PROBES)
			Inject(temporary, 1) ? VK_ERROR_OUT_OF_DEVICE_MEMORY :
#endif
			vmaCreateBuffer(page->allocator, &buffer, &allocation, &page->buffer, &page->allocation, &page->info);
		if (status == VK_ERROR_DEVICE_LOST) throw vk::DeviceLostError("Vulkan staging buffer allocation");
		if (status != VK_SUCCESS)
		{
			CA_LOG_ERR("Vulkan staging allocation of {} bytes failed ({})", bytes, int(status));
			return {};
		}

		auto* mapped = page->info.pMappedData;
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (Inject(temporary, 2)) mapped = nullptr;
#endif
		if (!mapped || page->info.size < bytes)
		{
			GS_EVENT("vdiscard slot=%llu cycle=%llu res=%llu alloc=%llu bytes=%llu temporary=%u",
				m_Statistics.slot, m_Cycle, gs_trace::id(page->buffer), gs_trace::id(page->allocation),
				page->info.size, unsigned(temporary));
			CA_LOG_ERR("Vulkan upload buffer lacks a complete writable mapping for {} bytes", bytes);
			return {};
		}
		VkMemoryPropertyFlags properties{};
		vmaGetAllocationMemoryProperties(page->allocator, page->allocation, &properties);
		VkPhysicalDeviceMemoryProperties const* memoryProperties{};
		vmaGetMemoryProperties(page->allocator, &memoryProperties);
		page->heap = memoryProperties->memoryTypes[page->info.memoryType].heapIndex;
		page->coherent = (properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
		page->temporary = temporary;
		page->capacity = bytes;
		if (GetApp()->MemoryStatistics().Enabled())
		{
			auto const requirements = GetDevice().getBufferMemoryRequirements(vk::Buffer(page->buffer));
			page->receipt = memory.TrackAllocation(page->allocation, gpu_memory::Purpose::Upload,
				bytes, requirements.alignment, 1, temporary ? "vma-upload-temporary" : "vma-upload-page");
		}
		GS_EVENT("vpage slot=%llu cycle=%llu res=%llu alloc=%llu mapped=%llu capacity=%llu bytes=%llu "
			"temporary=%u coherent=%u graphics=%u compute=%u concurrent=%u heap=%u context=%llu",
			m_Statistics.slot, m_Cycle, gs_trace::id(page->buffer), gs_trace::id(page->allocation),
			gs_trace::id(mapped), bytes, page->info.size, unsigned(temporary), unsigned(page->coherent),
			families[0], families[1], unsigned(concurrent), page->heap, gs_trace::id(this));
		return page;
	}

	VulkanLinearMemoryManager::StagingAllocation VulkanLinearMemoryManager::Slice(
		Page& page, uint64_t offset, uint64_t size, uint64_t alignment, bool created)
	{
		auto const oldEnd = page.end;
		auto const first = page.lastUse != m_Cycle;
		page.end = offset + size;
		if (!page.temporary) m_ResidentUsed += page.end - oldEnd;
		page.lastUse = m_Cycle;
		auto* ptr = static_cast<uint8_t*>(page.info.pMappedData) + offset;
		auto& stats = GetApp()->MemoryStatistics();
		if (stats.Enabled())
		{
			auto add = [&](uint64_t& counter, uint64_t value) {
				if (!gpu_memory::Add(counter, value)) stats.Fail();
			};
			auto& c = m_Statistics.current;
			add(c.requests, 1);
			add(c.payload, size);
			if (page.temporary)
			{
				add(c.temporaryRequests, 1);
				add(c.temporaryRequested, size);
				if (created)
				{
					add(c.temporaryBytes, page.info.size);
					add(m_Statistics.temporaryBytes, page.info.size);
				}
			}
			else
			{
				add(c.occupied, page.end - oldEnd);
				if (first)
				{
					add(c.pagesUsed, 1);
					add(created ? c.createdPages : c.reusedPages, 1);
				}
				m_Statistics.capacity = m_Capacity;
				m_Statistics.pages = m_Pages.size();
			}
		}
		GS_EVENT("vslice slot=%llu cycle=%llu res=%llu offset=%llu size=%llu alignment=%llu ptr=%llu temporary=%u created=%u",
			m_Statistics.slot, m_Cycle, gs_trace::id(page.buffer), offset, size, alignment,
			gs_trace::id(ptr), unsigned(page.temporary), unsigned(created));
		return {vk::Buffer(page.buffer), offset, ptr, size, page.allocation, page.coherent, page.temporary};
	}

	VulkanLinearMemoryManager::StagingAllocation VulkanLinearMemoryManager::AllocUploadStagingBuffer(
		uint64_t size, uint64_t alignment)
	{
		if (!size || !alignment || size > SIZE_MAX) return {};
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		uint64_t nextCapacity = FirstPageBytes;
		Page* best = nullptr;
		uint64_t offset = 0;
		for (auto const& page : m_Pages)
		{
			nextCapacity = (std::max)(nextCapacity, (std::min)(MaxPageBytes, page->capacity * 2));
			if (best && page->capacity >= best->capacity) continue;
			auto const fit = Fit(page->end, page->capacity, size, alignment);
			if (fit)
			{
				best = page.get();
				offset = *fit;
			}
		}
		if (best) return Slice(*best, offset, size, alignment, false);

		if (size <= MaxPageBytes && size <= ResidentBudget - m_Capacity)
		{
			auto const capacity = (std::min)(ResidentBudget - m_Capacity, (std::max)(nextCapacity, size));
			auto page = CreatePage(capacity, false);
			if (!page) return {};
			m_Pages.push_back(std::move(page));
			m_Capacity += capacity;
			return Slice(*m_Pages.back(), 0, size, alignment, true);
		}

		// Overflow pages all have the same capacity. Equal free tails have the
		// same alignment loss. Oversized buffers are exact-size single requests.
		auto it = m_Tails.lower_bound(size);
		while (it != m_Tails.end())
		{
			auto& page = *it->second;
			auto fit = Fit(page.end, page.capacity, size, alignment);
			if (!fit)
			{
				it = m_Tails.upper_bound(it->first);
				continue;
			}
			auto tail = m_Tails.extract(it);
			auto result = Slice(page, *fit, size, alignment, false);
			if (page.end < page.capacity)
			{
				tail.key() = page.capacity - page.end;
				m_Tails.insert(std::move(tail));
			}
			return result;
		}
		auto const capacity = (std::max)(MaxPageBytes, size);
		auto page = CreatePage(capacity, true);
		if (!page) return {};
		m_Temporary.push_back(std::move(page));
		auto& added = *m_Temporary.back();
		try
		{
			if (capacity > size) m_Tails.emplace(capacity - size, &added);
		}
		catch (...)
		{
			TraceRelease(added, 2);
			m_Temporary.pop_back();
			throw;
		}
		return Slice(added, 0, size, alignment, true);
	}

	bool VulkanLinearMemoryManager::Flush(StagingAllocation const& slice)
	{
		if (!slice.allocation || !slice.mappedPtr || !slice.size) return false;
		VkResult status = VK_SUCCESS;
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (Inject(slice.temporary, 3)) status = VK_ERROR_MEMORY_MAP_FAILED;
		else
#endif
		if (!slice.coherent)
		{
			// VMA rounds this allocation-relative range to nonCoherentAtomSize
			// and clips it to the allocation before issuing vkFlushMappedMemoryRanges.
			status = vmaFlushAllocation(GetApp()->GetMemoryManager().GetAllocator(), slice.allocation, slice.offset, slice.size);
		}
		GS_EVENT("vflush slot=%llu cycle=%llu res=%llu offset=%llu size=%llu coherent=%u ok=%u",
			m_Statistics.slot, m_Cycle, gs_trace::id(static_cast<VkBuffer>(slice.buffer)),
			slice.offset, slice.size, unsigned(slice.coherent), unsigned(status == VK_SUCCESS));
		if (status == VK_ERROR_DEVICE_LOST) throw vk::DeviceLostError("Vulkan staging flush");
		return status == VK_SUCCESS;
	}

	void VulkanLinearMemoryManager::CancelUnsubmitted()
	{
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		ClearTemporary(2);
		if (GetApp()->MemoryStatistics().Enabled()) GetApp()->MemoryStatistics().SetContext(m_Statistics);
	}

	void VulkanLinearMemoryManager::RetireCompleted(VulkanFrameContext const* frame, GPUCompletionSet const& proof)
	{
		if (m_StorageRetired) return;
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		ClearTemporary(4);
		m_StorageRetired = true;
		m_Statistics.storageRetired = true;
		SetCycleState("completed");
		GS_EVENT("vretirestorage slot=%llu context=%llu frame=%llu cycle=%llu sequence=%llu owner=%llu gen=%llu direct=%llu compute=%llu",
			m_Statistics.slot, gs_trace::id(this), gs_trace::id(frame), m_Cycle, m_Statistics.current.sequence,
			gs_trace::id(proof.owner), gs_trace::id(proof.generation),
			gs_trace::id(proof.Value(EGPUQueueType::eDirect)), gs_trace::id(proof.Value(EGPUQueueType::eCompute)));
	}

	uint32_t VulkanLinearMemoryManager::IdleHeapMask() const noexcept
	{
		static_assert(VK_MAX_MEMORY_HEAPS <= 32);
		uint32_t mask = 0;
		if (m_StorageRetired)
			for (auto const& page : m_Pages) mask |= uint32_t{1} << page->heap;
		return mask;
	}

	bool VulkanLinearMemoryManager::TrimIdlePage(uint32_t heap)
	{
		if (!m_StorageRetired) return false;
		auto oldest = m_Pages.end();
		for (auto it = m_Pages.begin(); it != m_Pages.end(); ++it)
			if ((*it)->heap == heap && (oldest == m_Pages.end() || (*it)->lastUse < (*oldest)->lastUse))
				oldest = it;
		if (oldest == m_Pages.end()) return false;
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		m_Capacity -= (*oldest)->capacity;
		TraceRelease(**oldest, 5);
		m_Pages.erase(oldest);
		m_Statistics.pages = m_Pages.size();
		m_Statistics.capacity = m_Capacity;
		SetCycleState("completed");
		return true;
	}

	void VulkanLinearMemoryManager::Reset()
	{
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		ClearTemporary(1);
		// Slot acquisition proves every submitted queue completed before rewind.
		// A short occupied tail can be needed every cycle if earlier pages are full.
		// Its demand still counts if pressure released one of those pages after completion.
		std::erase_if(m_Pages, [&](auto const& page) {
			bool const low = page->end == 0 || (page->capacity > FirstPageBytes && m_ResidentUsed <= page->capacity / 4);
			page->lowUseCycles = low ? page->lowUseCycles + 1 : 0;
			page->end = 0;
			if (page->lowUseCycles < ColdCycles) return false;
			m_Capacity -= page->capacity;
			TraceRelease(*page, 1);
			return true;
		});
		m_ResidentUsed = 0;
		if (m_Statistics.current.sequence) m_Statistics.previous = m_Statistics.current;
		m_Statistics.current = {};
		m_Statistics.pages = m_Pages.size();
		m_Statistics.capacity = m_Capacity;
		SetCycleState("idle");
	}

	void VulkanLinearMemoryManager::BeginCycle() noexcept
	{
		++m_Cycle;
		m_StorageRetired = false;
		m_Statistics.storageRetired = false;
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
