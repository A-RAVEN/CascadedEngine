#pragma once
#include <Utils/VulkanSubobjectBase.h>
#include <GPUMemoryLedger.h>
#include <vk_mem_alloc.h>
#include <CASTL/CAVector.h>

namespace graphics_backend
{
	class VulkanLinearMemoryManager : public VulkanSubobjectBase
	{
	public:
		static constexpr uint64_t DEFAULT_PAGE_SIZE = 64 * 1024 * 1024; // 64MB

		struct StagingAllocation
		{
			vk::Buffer buffer;
			uint64_t offset;
			void* mappedPtr;
			uint64_t size;
		};

		VulkanLinearMemoryManager() = default;
		void Init(uint64_t pageSize = DEFAULT_PAGE_SIZE);
		virtual void Release() override;

		StagingAllocation AllocUploadStagingBuffer(uint64_t size, uint64_t alignment = 256);
		void Reset();
		void BeginCycle() noexcept;
		uint64_t MemorySlot() const noexcept { return m_Statistics.slot; }
		void SetCycleState(char const* state) noexcept;
		void RecordAliasStatistics(gpu_memory::Cycle const& aliases) noexcept;

	private:
		struct Page
		{
			vk::Buffer buffer;
			VmaAllocation allocation;
			void* mappedPtr;
			uint64_t size;
			uint64_t currentOffset = 0;
			uint64_t lastUsedCycle = 0;
			gpu_memory::Receipt statistics;
		};

		castl::vector<Page> m_Pages;
		uint64_t m_PageSize = DEFAULT_PAGE_SIZE;
		gpu_memory::Context m_Statistics;

		void AllocatePage();
		void RecordStagingUse(Page& page, uint64_t occupied, uint64_t payload, bool created) noexcept;
	};
}
