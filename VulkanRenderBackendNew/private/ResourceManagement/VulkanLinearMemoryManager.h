#pragma once
#include <Utils/VulkanSubobjectBase.h>
#include <GPUMemoryLedger.h>
#include <vk_mem_alloc.h>
#include <map>
#include <memory>
#include <vector>

namespace graphics_backend
{
	struct GPUCompletionSet;
	class VulkanFrameContext;
	class VulkanLinearMemoryManager : public VulkanSubobjectBase
	{
	public:
		struct StagingAllocation
		{
			vk::Buffer buffer{};
			uint64_t offset = 0;
			void* mappedPtr = nullptr;
			uint64_t size = 0;
			VmaAllocation allocation{};
			bool coherent = false;
			bool temporary = false;
		};

		void Init();
		void Release() override;
		StagingAllocation AllocUploadStagingBuffer(uint64_t size, uint64_t alignment);
		bool Flush(StagingAllocation const& slice);
		void CancelUnsubmitted();
		void RetireCompleted(VulkanFrameContext const* frame, GPUCompletionSet const& proof);
		uint32_t IdleHeapMask() const noexcept;
		bool TrimIdlePage(uint32_t heap);
		void Reset();
		void BeginCycle() noexcept;
		uint64_t MemorySlot() const noexcept { return m_Statistics.slot; }
		void SetCycleState(char const* state) noexcept;
		void RecordAliasStatistics(gpu_memory::Cycle const& aliases) noexcept;

	private:
		struct Page
		{
			VmaAllocator allocator{};
			VkBuffer buffer{};
			VmaAllocation allocation{};
			VmaAllocationInfo info{};
			uint64_t capacity = 0;
			uint64_t end = 0;
			uint64_t lastUse = 0;
			uint32_t heap = 0;
			unsigned lowUseCycles = 0;
			bool coherent = false;
			bool temporary = false;
			gpu_memory::Receipt receipt;
			~Page()
			{
				if (buffer) vmaDestroyBuffer(allocator, buffer, allocation);
			}
		};
		using Pages = std::vector<std::unique_ptr<Page>>;
		Pages m_Pages;
		Pages m_Temporary;
		// Only partially filled overflow pages participate in this index.
		std::multimap<uint64_t, Page*> m_Tails;
		uint64_t m_Cycle = 0;
		uint64_t m_Capacity = 0;
		uint64_t m_ResidentUsed = 0;
		bool m_StorageRetired = false;
		gpu_memory::Context m_Statistics;

		std::unique_ptr<Page> CreatePage(uint64_t bytes, bool temporary);
		StagingAllocation Slice(Page& page, uint64_t offset, uint64_t size, uint64_t alignment, bool created);
		void ClearTemporary(unsigned reason);
		void TraceRelease(Page const& page, unsigned reason) const;
	};
}
