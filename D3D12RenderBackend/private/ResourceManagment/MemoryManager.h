#pragma once

#include <array>
#include <GraphSubmission.h>
#include <map>
#include <memory>
#include <vector>
#include <Utils/D3D12SubobjectBase.h>
#include <ResourceManagment/GPUResource.h>
#include <CASTL/CANoCopy.h>
#include <CASTL/CAUnorderedMap.h>

namespace graphics_backend
{
	class AliasedMemoryAllocator;

	//Common Immediate Memory Manager
	class MemoryManager : public D3D12SubobjectBase
	{
	public:
		static constexpr auto PrimaryFlags = D3D12MA::ALLOCATOR_FLAG_MSAA_TEXTURES_ALWAYS_COMMITTED |
			D3D12MA::ALLOCATOR_FLAG_DEFAULT_POOLS_NOT_ZEROED | D3D12MA::ALLOCATOR_FLAG_DONT_USE_TIGHT_ALIGNMENT;
		MemoryManager(RenderBackend_D3D12* app);
		MemoryManager(MemoryManager&& other) = default;
		MemoryManager& operator=(MemoryManager&& other) = default;
		void Release() override;
		D3D12MA::Allocation* AllocMemory(D3D12_RESOURCE_ALLOCATION_INFO const& allocationInfo, D3D12_HEAP_TYPE heapType);
		GPUResource AllocGPUResource(D3D12_RESOURCE_DESC const& resourceDesc, D3D12_HEAP_TYPE heapType,
			gpu_memory::Measurement requested, bool structuredPage = false);
		GPUResource AllocUploadStagingBuffer(uint64_t bufferSize);
		// add-render-readback: host-readable GPU→CPU readback staging (READBACK heap). Mirrors
		// AllocUploadStagingBuffer but with HEAP_TYPE_READBACK + initial COPY_DEST state.
		GPUResource AllocReadbackStagingBuffer(uint64_t bufferSize);

		ComPtr<D3D12MA::Allocator>& GetAllocator() { return m_Allocator; }
		ComPtr<D3D12MA::Allocator> const& GetAllocator() const { return m_Allocator; }
	private:
		ComPtr<D3D12MA::Allocator> m_Allocator;
	};

	class LinearMemoryManager : public D3D12SubobjectBase
	{
	public:
		LinearMemoryManager(RenderBackend_D3D12* app);
		LinearMemoryManager(LinearMemoryManager&& other) = default;
		void Release() override;
		struct UploadRange
		{
			ID3D12Resource* resource;
			uint64_t offset, size;
		};
		// The slot retains the resource until every consuming queue has retired.
		UploadRange StageBufferUpload(void const* source, uint64_t bytes);
		UploadRange ReserveConstantUpload(uint64_t bytes);
		ID3D12Resource* AllocUploadStagingBuffer(uint64_t bufferSize, gpu_memory::Measurement payload = std::nullopt);
		void Reset();
		void BeginMemoryCycle() noexcept;
		bool HasCachedPage() const noexcept { return !m_UploadPages.empty(); }
		void TrimCachedPage();
		void ReadMemoryUsage(gpu_memory::Context& context) const noexcept;
		gpu_memory::Cycle GetMemoryCycle() const noexcept { return m_MemoryCycle; }
		D3D12MA::Allocator* GetAllocator() const noexcept { return m_Allocator.Get(); }
	private:
		static constexpr uint64_t PageBytes = 64 * 1024;
		static constexpr size_t MaxPages = 32;
		enum class UploadKind { Buffer, Constant, Exclusive };
		UploadRange ReserveUpload(uint64_t bytes, uint64_t payload, UploadKind kind);
		ComPtr<D3D12MA::Allocator> m_Allocator;
		ComPtr<D3D12MA::Allocation> CreateUpload(D3D12_RESOURCE_DESC const& resourceDesc);
		castl::vector<ComPtr<D3D12MA::Allocation>> m_Allocations;
		// Remaining bytes -> index in this cycle's temporary allocations.
		std::multimap<uint64_t, size_t> m_ConstantTails;
		castl::vector<ComPtr<D3D12MA::Allocation>> m_UploadPages;
		// Only indices below the borrowed count are valid in the current cycle.
		size_t m_BorrowedPages = 0;
		std::array<uint64_t, MaxPages> m_Ends{};
		gpu_memory::Cycle m_MemoryCycle;
		std::optional<std::vector<gpu_memory::Receipt>> m_TemporaryReceipts;
		std::optional<std::vector<gpu_memory::Receipt>> m_PageReceipts;
	};

	// Valid only during this slot's allocation cycle. Independent of diagnostics.
	struct GraphPlacement
	{
		AliasedMemoryAllocator const* slot = nullptr;
		uint64_t cycle = 0;
		ID3D12Heap* heap = nullptr;
		uint64_t base = 0, bytes = 0, begin = 0, end = 0;
		uint32_t group = 0;
		size_t block = 0;
	};

	struct GraphOverlap
	{
		size_t before, after;
		uint64_t begin, end;
	};

#ifdef CA_SHADER_LIFETIME_PROBES
	namespace allocation_probe
	{
		inline thread_local bool tracing = false;
		inline thread_local unsigned fault = 0;
		inline thread_local unsigned placements = 0;
		inline bool Consume(unsigned stage)
		{
			if (fault != stage) return false;
			fault = 0;
			return true;
		}
	}
	namespace block_probe
	{
		inline thread_local bool tracing = false;
	}
#endif

	inline GraphError GraphAllocationError(HRESULT hr)
	{
		return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
			hr == DXGI_ERROR_DEVICE_HUNG ? GraphError::DeviceLost : GraphError::Acquire;
	}

	struct GraphRequest
	{
		uint64_t cycle = 0;
		uint32_t batch = 0, usage = 0;
		uint64_t identity = 0;
		uint32_t lastBatch = 0;
	};

	struct ResourceInfo
	{
		D3D12_RESOURCE_DESC m_Desc;
		GraphPlacement placement;
		GraphRequest request;
		D3D12MA::VirtualAllocation m_Allocation;
		D3D12_RESOURCE_STATES m_InitialState;
		uint64_t m_Offset;
		uint64_t m_Size;
		uint64_t m_Alignment;
	};

	class AliasedGPUResource
	{
	public:
		void FreeVirtualMemmories();
		ResourceInfo const& GetResourceInfo() const;
		ID3D12Resource* GetResource() const;
		bool IsValid() const;
	private:
		AliasedMemoryAllocator* p_OwningAllocator = nullptr;
		uint64_t m_Cycle = 0;
		size_t m_BlockID = 0;
		size_t m_ResourceID = 0;

		friend class AliasedMemoryAllocator;
	};

	struct GraphHeapGroup
	{
		D3D12_HEAP_TYPE type;
		D3D12_HEAP_FLAGS flags;
		bool operator==(GraphHeapGroup const&) const = default;
		uint32_t Id() const { return (uint32_t(type) << 16) | uint32_t(flags); }
	};

	class AliasedMemoryAllocator : public D3D12SubobjectBase
	{
		class VirtualBlock
		{
		public:
			VirtualBlock(GraphHeapGroup group, size_t index, uint64_t capacity);
			~VirtualBlock() { Reset(); }
			bool TryAllocateGPUResource(ResourceInfo const& request, AliasedGPUResource& result);
			void CommitBlock(AliasedMemoryAllocator& owner);
			void Reset();
			GraphHeapGroup const m_Group;
			size_t const m_Index;
			uint64_t const m_Capacity;
			ComPtr<D3D12MA::VirtualBlock> m_Block;
			castl::vector<ResourceInfo> m_Resources;
			uint64_t m_MaxAlignment = 0;
			uint64_t m_MaxSize = 0;
			bool m_HasMSAA = false;
#ifdef CA_SHADER_LIFETIME_PROBES
			uint64_t m_TracedCycle = 0;
			uint64_t m_PhysicalCycle = 0;
#endif
			ComPtr<D3D12MA::Allocation> p_BlockAllocation;
			castl::vector<ComPtr<ID3D12Resource>> m_BlockPlacedResources;
			gpu_memory::Receipt m_PhysicalReceipt;
			std::optional<std::vector<gpu_memory::Receipt>> m_BindingReceipts;
		};
	public:
		AliasedMemoryAllocator(RenderBackend_D3D12* app, ComPtr<D3D12MA::Allocator> allocator, uint64_t virtualBlockSize = (512 << 20));
		AliasedMemoryAllocator(RenderBackend_D3D12* app, uint64_t virtualBlockSize = (512 << 20));
		AliasedGPUResource AllocateGPUResource(D3D12_RESOURCE_DESC const& resourceDesc, D3D12_HEAP_TYPE heapType
			, D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON, GraphRequest request = {});
		// Placements are ordered by first use. Return physical intersections only.
		static bool FindPredecessors(std::vector<GraphPlacement> const& placements,
			std::vector<GraphOverlap>& edges);
		void LogAllocatorStates();
		void CommitAllocations();
#ifdef CA_SHADER_LIFETIME_PROBES
		struct PlacementCandidate
		{
			AliasedGPUResource const* resource;
			uint64_t offset;
			uint32_t firstBatch, lastBatch;
		};
		// Reserve a region beyond the natural high-water mark of one uncommitted block.
		void ReservePlacementRegion(std::vector<PlacementCandidate> const& candidates, uint64_t bytes);
#endif
		//Only Free Memories
		void Reset();
		void Release() override;
		void ReadMemoryUsage(gpu_memory::Cycle& cycle) const noexcept;
	private:
		friend class AliasedGPUResource;
		VirtualBlock& Resolve(AliasedGPUResource const& handle);
		ComPtr<D3D12MA::Allocator> m_Allocator;
		// Only the active prefix belongs to this plan. Reuse cleared metadata
		// in the next cycle only if its capacity and group still match.
		std::vector<std::unique_ptr<VirtualBlock>> m_Blocks;
		size_t m_ActiveBlocks = 0;
		uint64_t m_VirtualBlockSize;
		uint64_t m_PlacementCycle = 0;
		gpu_memory::Cycle m_MemoryCycle;
	};
}
