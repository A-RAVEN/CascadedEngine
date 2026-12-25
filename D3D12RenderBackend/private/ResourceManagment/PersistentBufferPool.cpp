#include "../../../Tools/GpuSyncTrace.h"
#include "PersistentBufferPool.h"
#include <RenderBackend_D3D12.h>
#include <D3D12Debug.h>
#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <unordered_set>

namespace graphics_backend
{
	struct PersistentBufferPool::Page
	{
		BufferStorage storage;
		ComPtr<D3D12MA::VirtualBlock> block;
		std::array<uint64_t, Slots> slices{};
		uint64_t used = 0;

		Page(uint64_t generation, GPUResource&& resource) : storage(generation, std::move(resource))
		{
			D3D12MA::VIRTUAL_BLOCK_DESC desc{};
			desc.Size = Slots;
			ThrowIfFailed(D3D12MA::CreateVirtualBlock(&desc, &block));
		}

		~Page()
		{
			GS_EVENT("pool_page_close page=%llu gen=%llu", gs_trace::id(storage.identity), gs_trace::id(storage.deviceGeneration));
		}
	};

	// An aliasing shared_ptr exposes the page's storage but owns this reservation.
	// Views die before the alias. The lease also keeps its allocator alive across shutdown.
	struct PersistentBufferPool::Lease
	{
		std::shared_ptr<PersistentBufferPool> pool;
		Page* page = nullptr;
		uint64_t index = 0;
		D3D12MA::VirtualAllocation allocation{};
		gpu_memory::Receipt receipt;

		~Lease()
		{
			if (page) pool->Return(*this);
		}
	};

	PersistentBufferPool::PersistentBufferPool(uint64_t generation) : m_Generation(generation)
	{
		if (auto const* setting = std::getenv("CASCADED_D3D12_BUFFER_POOL"))
			m_Enabled = std::string_view(setting) != "0";
#ifdef CA_SHADER_LIFETIME_PROBES
		if (auto const* fault = std::getenv("CASCADED_POOL_FAIL"))
			m_FailGrowth = std::string_view(fault) == "1";
		if (auto const* audit = _wgetenv(L"CASCADED_POOL_AUDIT"); audit && *audit)
			_wfopen_s(&m_Audit, audit, L"ab");
#endif
	}

	PersistentBufferPool::~PersistentBufferPool()
	{
#ifdef CA_SHADER_LIFETIME_PROBES
		if (m_Audit) std::fclose(m_Audit);
#endif
	}

	bool PersistentBufferPool::Eligible(GPUBufferDescriptor desc, EBufferUsageFlags usage)
	{
		return desc.count == 1 && desc.stride == Stride &&
			usage == (EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst);
	}

	castl::shared_ptr<D3DBufferObject> PersistentBufferPool::TryCreate(RenderBackend_D3D12& app)
	{
		if (!Enabled()) return nullptr;
		try
		{
			// Keep a local lease outside the lock's lifetime for exception rollback.
			auto lease = std::make_shared<Lease>();
			lease->pool = shared_from_this();
			std::lock_guard lock(m_Mutex);
			auto found = std::find_if(m_Pages.begin(), m_Pages.end(), [](auto const& p) { return p->used < Slots; });
			bool const grow = found == m_Pages.end();
			std::unique_ptr<Page> fresh;
			if (grow)
			{
				auto resource = app.GetMemoryManager().AllocGPUResource(CD3DX12_RESOURCE_DESC::Buffer(Capacity),
					D3D12_HEAP_TYPE_DEFAULT, 0, true);
				fresh = std::make_unique<Page>(m_Generation, std::move(resource));
				// Reserve the owner slot before making the virtual allocation.
				if (m_Pages.size() == m_Pages.capacity()) m_Pages.reserve(m_Pages.size() * 2 + 1);
			}
			auto& page = grow ? *fresh : **found;
			D3D12MA::VIRTUAL_ALLOCATION_DESC desc{};
			desc.Size = desc.Alignment = 1;
			ThrowIfFailed(page.block->Allocate(&desc, &lease->allocation, &lease->index));
			if (grow) m_Pages.push_back(std::move(fresh));
			lease->page = &page;
			++page.used;
#ifdef CA_SHADER_LIFETIME_PROBES
			if (grow && std::exchange(m_FailGrowth, false)) throw std::bad_alloc();
#endif
			auto object = castl::make_shared<D3DBufferObject>(&app, GPUBufferDescriptor{1, Stride},
				std::shared_ptr<BufferStorage>(lease, &page.storage),
				BufferRange{lease->index * Stride, Stride, Stride}, true);
			page.slices.at(lease->index) = object->SliceGeneration();
			auto& ledger = app.GetMemoryDiagnostics();
			if (ledger.Enabled())
				lease->receipt = ledger.Track({gpu_memory::Purpose::Buffer, Stride, std::nullopt, std::nullopt,
					"d3d12-structured-slice", "local", 1, 0, false, false, "shared-physical-page"});
			return object;
		}
		catch (HrException const& error)
		{
			if (error.Error() != E_OUTOFMEMORY) throw;
		}
		catch (std::bad_alloc const&) {}
		GS_EVENT("pool_fallback reason=growth");
		return nullptr;
	}

	void PersistentBufferPool::Return(Lease& lease) noexcept
	{
		auto mutation = lease.receipt.Mutate();
		std::lock_guard lock(m_Mutex);
		auto& page = *lease.page;
		auto& id = page.slices[lease.index];
		if (id)
			GS_EVENT("pool_free page=%llu slice=%llu offset=%llu", gs_trace::id(page.storage.identity),
				gs_trace::id(id), gs_trace::id(lease.index * Stride));
		id = 0;
		page.block->FreeAllocation(lease.allocation);
		lease.receipt.Reset();
		if (--page.used == 0)
			std::erase_if(m_Pages, [&](auto const& candidate) { return candidate.get() == lease.page; });
	}

	void PersistentBufferPool::Seal()
	{
		std::lock_guard lock(m_Mutex);
		m_Sealed = true;
		for (auto const& page : m_Pages)
			GS_EVENT("pool_seal page=%llu", gs_trace::id(page->storage.identity));
	}

	void PersistentBufferPool::Capture(gpu_memory::Snapshot& snapshot) const
	{
		std::lock_guard lock(m_Mutex);
		snapshot.bufferGeneration = m_Generation;
		snapshot.bufferPooling = m_Enabled;
		std::unordered_set<uint64_t> retained;
		for (auto const& slot : snapshot.contexts)
			retained.insert(slot.retainedSlices.begin(), slot.retainedSlices.end());
		for (auto const& page : m_Pages)
		{
			auto& row = snapshot.persistentPages.emplace_back();
			row.id = page->storage.identity;
			row.generation = m_Generation;
			row.capacity = Capacity;
			row.allocated = page->storage.resource.GetAllocation()->GetSize();
			row.stride = Stride;
			row.free = (Slots - page->used) * Stride;
			row.tail = Capacity % Stride;
			row.sealed = m_Sealed;
			row.slices.reserve(page->used);
			for (uint64_t i = 0; i < Slots; ++i)
			{
				auto id = page->slices[i];
				if (!id) continue;
				bool const pending = retained.contains(id);
				(pending ? row.pending : row.live) += Stride;
				row.slices.push_back({id, i * Stride, Stride, pending});
			}
		}
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	void PersistentBufferPool::Observe(D3DBufferObject const& object, EBufferUsageFlags usage)
	{
		auto& storage = object.Storage();
		auto* allocation = storage.resource.GetAllocation();
		GS_EVENT("pool_buffer obj=%llu res=%llu page=%llu slice=%llu offset=%llu size=%llu gen=%llu pooled=%u usage=%u heap=%llu start=%llu allocated=%llu",
			gs_trace::id(&object), gs_trace::id(storage.resource.GetResource()), gs_trace::id(storage.identity),
			gs_trace::id(object.SliceGeneration()), gs_trace::id(object.Range().base), gs_trace::id(object.Range().length),
			gs_trace::id(m_Generation), unsigned(object.IsPooled()), unsigned(static_cast<EBufferUsageFlags::MaskType>(usage)), gs_trace::id(allocation->GetHeap()),
			gs_trace::id(allocation->GetOffset()), gs_trace::id(allocation->GetSize()));
		if (m_Audit && Eligible(object.GetDescriptor(), usage))
			std::fprintf(m_Audit, "buffer %llu %llu %llu %llu %llu %u\n", gs_trace::id(object.SliceGeneration()),
				gs_trace::id(storage.identity), gs_trace::id(object.Range().base), gs_trace::id(object.Range().length),
				gs_trace::id(allocation->GetSize()), unsigned(object.IsPooled()));
	}
#endif
}
