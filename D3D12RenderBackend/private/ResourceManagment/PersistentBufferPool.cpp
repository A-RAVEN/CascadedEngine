#include "../../../Tools/GpuSyncTrace.h"
#include "PersistentBufferPool.h"
#include "BufferAudit.h"
#include <RenderBackend_D3D12.h>
#include <D3D12Debug.h>
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <map>
#include <numeric>
#include <string_view>
#include <unordered_set>

namespace graphics_backend
{
	namespace
	{
		constexpr uint64_t Capacity = 64 * 1024;
		struct Layout
		{
			uint64_t unit, alignment, units;
			bool fits;
		};

		// D3D12MA takes power-of-two alignment, expressed in virtual units.
		// Factor out only the odd part of lcm(stride, additional alignment).
		constexpr Layout Plan(uint64_t stride, uint64_t length, uint64_t extra = 1)
		{
			if (!stride || !length || !extra) throw std::invalid_argument("Empty buffer layout");
			auto const factor = extra / std::gcd(stride, extra);
			if (factor > UINT64_MAX / stride) return {};
			auto const multiple = stride * factor;
			uint64_t const alignment = uint64_t(1) << std::countr_zero(multiple);
			auto const unit = multiple / alignment;
			auto const count = length / unit + (length % unit != 0);
			auto const limit = Capacity / unit;
			auto const gap = (alignment - count % alignment) % alignment;
			// Second allocation begins at count + gap. Subtract to avoid overflow.
			return {unit, alignment, count, count <= limit / 2 && gap <= limit - 2 * count};
		}
	}

	struct PersistentBufferPool::Page
	{
		BufferStorage storage;
		ComPtr<D3D12MA::VirtualBlock> block;
		uint64_t const unit;
#ifdef CA_SHADER_LIFETIME_PROBES
		uint64_t constraint = 0;
#endif
		uint64_t reservations = 0; // Includes allocations still unwinding before publication.
		std::map<uint64_t, gpu_memory::PersistentSlice> slices;

		Page(uint64_t generation, GPUResource&& resource, uint64_t unitBytes)
			: storage(generation, std::move(resource)), unit(unitBytes)
		{
			D3D12MA::VIRTUAL_BLOCK_DESC desc{};
			desc.Size = Capacity / unit;
			ThrowIfFailed(D3D12MA::CreateVirtualBlock(&desc, &block));
		}

		~Page()
		{
			GS_EVENT("pool_page_close page=%llu gen=%llu", gs_trace::id(storage.identity), gs_trace::id(storage.deviceGeneration));
		}
	};

	// The alias owns an entire reservation. All views and recorded uses hold
	// this lease, including uses retained across shutdown.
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
		if (buffer_audit::Get().run)
		{
			gs_trace::instance = gs_trace::id(this);
			gs_trace::poolGeneration = generation;
		}
		if (auto const* fault = std::getenv("CASCADED_POOL_FAIL"))
		{
			m_FailGrowth = std::string_view(fault) == "1";
			m_FailPage = m_FailDedicated = std::string_view(fault) == "native";
		}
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

	castl::shared_ptr<D3DBufferObject> PersistentBufferPool::TryCreate(RenderBackend_D3D12& app,
		GPUBufferDescriptor descriptor, EBufferUsageFlags usage, Attempt& attempt)
	{
		auto& reason = attempt.reason;
		auto const length = CheckedBufferBytes(descriptor);
		if ((usage & EBufferUsage::eStructuredBuffer) &&
			(descriptor.count > UINT32_MAX || descriptor.stride > D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES ||
				descriptor.stride % sizeof(uint32_t)))
			throw std::invalid_argument("Invalid D3D12 structured buffer layout");
		if (usage != (EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst))
		{
			reason = "usage";
			return nullptr;
		}
		auto const plan = Plan(descriptor.stride, length);
		if (!plan.fits || !Enabled())
		{
			reason = !plan.fits ? "capacity" : m_Sealed ? "sealed" : "disabled";
			return nullptr;
		}
		attempt.stage = "reservation";
		reason = "shared";
		[[maybe_unused]] unsigned nativeError = 0;
		[[maybe_unused]] bool growth = false;
		try
		{
			// A partially initialized lease is destroyed after releasing the lock.
			auto lease = std::make_shared<Lease>();
			lease->pool = shared_from_this();
			std::lock_guard lock(m_Mutex);
			D3D12MA::VIRTUAL_ALLOCATION_DESC request{};
			request.Size = plan.units;
			request.Alignment = plan.alignment;
			auto group = m_Classes.find(plan.unit);
			if (group != m_Classes.end())
			{
				for (auto const& candidate : group->second)
				{
#ifdef CA_SHADER_LIFETIME_PROBES
					if (buffer_audit::Get().constrained && candidate->constraint != m_Group) continue;
#endif
					auto hr = candidate->block->Allocate(&request, &lease->allocation, &lease->index);
					if (hr == E_OUTOFMEMORY) continue;
					ThrowIfFailed(hr);
					lease->page = candidate.get();
					++lease->page->reservations;
					reason = "reuse";
					break;
				}
			}
			if (!lease->page)
			{
				growth = true;
				reason = group == m_Classes.end() ? "new_class" : "no_fit";
				attempt.stage = "page_allocation";
#ifdef CA_SHADER_LIFETIME_PROBES
				BeforeNativeAllocation(m_Request, true);
#endif
				auto resource = app.GetMemoryManager().AllocGPUResource(CD3DX12_RESOURCE_DESC::Buffer(Capacity),
					D3D12_HEAP_TYPE_DEFAULT, 0, true);
				attempt.stage = "page_reservation";
				auto fresh = std::make_unique<Page>(m_Generation, std::move(resource), plan.unit);
#ifdef CA_SHADER_LIFETIME_PROBES
				fresh->constraint = m_Group;
#endif
				auto [owner, inserted] = m_Classes.try_emplace(plan.unit);
				auto& pages = owner->second;
				try
				{
					if (pages.size() == pages.capacity()) pages.reserve(pages.size() * 2 + 1);
					ThrowIfFailed(fresh->block->Allocate(&request, &lease->allocation, &lease->index));
				}
				catch (...)
				{
					if (inserted) m_Classes.erase(owner);
					throw;
				}
				lease->page = fresh.get();
				++lease->page->reservations;
				pages.push_back(std::move(fresh));
#ifdef CA_SHADER_LIFETIME_PROBES
				if (std::exchange(m_FailGrowth, false)) throw std::bad_alloc();
#endif
			}
			attempt.stage = "slice";
			auto& page = *lease->page;
			if (lease->index > Capacity / plan.unit - plan.units || lease->index % plan.alignment)
				throw std::logic_error("Invalid virtual buffer allocation");
			BufferRange range{lease->index * plan.unit, length, plan.units * plan.unit};
			range.FirstElement(descriptor);
			auto object = castl::make_shared<D3DBufferObject>(&app, descriptor,
				std::shared_ptr<BufferStorage>(lease, &page.storage), range, true);
			auto& ledger = app.GetMemoryDiagnostics();
			if (ledger.Enabled())
				lease->receipt = ledger.Track({gpu_memory::Purpose::Buffer, length, std::nullopt, std::nullopt,
					"d3d12-structured-slice", "local", 1, 0, false, false, "shared-physical-page"});
			page.slices.emplace(lease->index, gpu_memory::PersistentSlice{object->SliceGeneration(),
				range.base, length, range.reserved, descriptor.stride, descriptor.count, plan.alignment, false});
			return object;
		}
		catch (HrException const& error)
		{
			if (error.Error() != E_OUTOFMEMORY) throw;
			nativeError = unsigned(error.Error());
		}
		catch (std::bad_alloc const&) {}
		reason = "allocation_failure";
		GS_EVENT("pool_fallback reason=%s stage=%s hr=%u", growth ? "growth" : "reservation", attempt.stage, nativeError);
#ifdef CA_SHADER_LIFETIME_PROBES
		if (m_Audit) std::fprintf(m_Audit, "fallback %llu %s %u\n", m_Request, attempt.stage, nativeError);
#endif
		return nullptr;
	}

	void PersistentBufferPool::Return(Lease& lease) noexcept
	{
#ifdef CA_SHADER_LIFETIME_PROBES
		auto const start = buffer_audit::Now();
		auto const id = lease.page->storage.identity;
		uint64_t slice = 0;
#endif
		auto mutation = lease.receipt.Mutate();
		std::lock_guard lock(m_Mutex);
		auto& page = *lease.page;
		if (auto entry = page.slices.find(lease.index); entry != page.slices.end())
		{
			GS_EVENT("pool_free page=%llu slice=%llu offset=%llu", gs_trace::id(page.storage.identity),
				gs_trace::id(entry->second.id), gs_trace::id(entry->second.offset));
#ifdef CA_SHADER_LIFETIME_PROBES
			slice = entry->second.id;
			if (buffer_audit::Get().run)
				buffer_audit::Get().Add({"free", buffer_audit::Now(), 0, id, slice});
#endif
			page.slices.erase(entry);
		}
		page.block->FreeAllocation(lease.allocation);
		lease.receipt.Reset();
		if (--page.reservations == 0)
		{
			auto owner = m_Classes.find(page.unit);
			std::erase_if(owner->second, [&](auto const& p) { return p.get() == lease.page; });
			if (owner->second.empty()) m_Classes.erase(owner);
		}
#ifdef CA_SHADER_LIFETIME_PROBES
		if (buffer_audit::Get().run)
		{
			auto const end = buffer_audit::Now();
			buffer_audit::Get().Add({"return", end, 0, id, slice, 0, 0, 0, 0, 0, 0, 0, 0, 0, end-start});
		}
#endif
	}

	void PersistentBufferPool::Seal()
	{
		std::lock_guard lock(m_Mutex);
		m_Sealed = true;
		for (auto const& [unit, pages] : m_Classes)
			for (auto const& page : pages)
				GS_EVENT("pool_seal page=%llu", gs_trace::id(page->storage.identity));
	}

	void PersistentBufferPool::Capture(gpu_memory::Snapshot& snapshot) const
	{
		std::lock_guard lock(m_Mutex);
		snapshot.bufferGeneration = m_Generation;
		snapshot.bufferPooling = m_Enabled;
		GS_EVENT("pool_snapshot pool=%llu gen=%llu", gs_trace::id(this), m_Generation);
		std::unordered_set<uint64_t> retained;
		for (auto const& slot : snapshot.contexts)
			retained.insert(slot.retainedSlices.begin(), slot.retainedSlices.end());
		for (auto const& [unit, pages] : m_Classes)
		for (auto const& page : pages)
		{
			auto& row = snapshot.persistentPages.emplace_back();
			row.id = page->storage.identity;
			row.generation = m_Generation;
			row.capacity = Capacity;
			row.allocated = page->storage.resource.GetAllocation()->GetSize();
			row.unit = unit;
			row.tail = Capacity % unit;
			row.sealed = m_Sealed;
			row.slices.reserve(page->slices.size());
			uint64_t end = 0;
			auto gap = [&](uint64_t bytes) {
				if (row.sealed) row.frozen += bytes;
				else
				{
					row.free += bytes;
					row.largest = std::max(row.largest, bytes);
				}
			};
			for (auto const& [index, stored] : page->slices)
			{
				auto& slice = row.slices.emplace_back(stored);
				gap(slice.offset - end);
				end = slice.offset + slice.reserved;
				slice.pending = retained.contains(slice.id);
				(slice.pending ? row.pending : row.live) += slice.bytes;
				row.padding += slice.reserved - slice.bytes;
			}
			gap(Capacity - row.tail - end);
		}
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	// Exercise the production arithmetic even when the public SRV has no extra constraint.
	static_assert(!Plan(12, 2730 * 12, 64).fits && Plan(12, 2720 * 12, 64).fits);
	static_assert(Plan(12, 12, 5).unit == 15 && Plan(12, 12, 5).units == 1);
	static_assert(!Plan(12, 12, UINT64_MAX).fits);

	uint64_t PersistentBufferPool::Begin(GPUBufferDescriptor desc, EBufferUsageFlags usage)
	{
		auto request = ++m_Request;
		m_Group = buffer_audit::Get().Match(request, desc.count, desc.stride,
			unsigned(static_cast<EBufferUsageFlags::MaskType>(usage)));
		GS_EVENT("pool_request pool=%llu gen=%llu request=%llu count=%llu stride=%llu usage=%u",
			gs_trace::id(this), m_Generation, request, desc.count, desc.stride,
			unsigned(static_cast<EBufferUsageFlags::MaskType>(usage)));
		if (m_Audit)
			std::fprintf(m_Audit, "request %llu %llu %llu %llu %llu %u\n", gs_trace::id(this), m_Generation,
				request, desc.count, desc.stride, unsigned(static_cast<EBufferUsageFlags::MaskType>(usage)));
		return request;
	}

	void PersistentBufferPool::BeforeNativeAllocation(uint64_t request, bool shared)
	{
		if (!std::exchange(shared ? m_FailPage : m_FailDedicated, false)) return;
		GS_EVENT("pool_inject pool=%llu gen=%llu request=%llu shared=%u", gs_trace::id(this),
			m_Generation, request, unsigned(shared));
		ThrowIfFailed(E_FAIL);
	}

	void PersistentBufferPool::Failed(uint64_t request, Attempt const& attempt, long long elapsed)
	{
		// Preserve the decision even if the selected storage subsequently failed.
		char const* failure = "exception";
		unsigned code = 0;
		try { throw; }
		catch (HrException const& error) { failure = "hresult"; code = unsigned(error.Error()); }
		catch (std::invalid_argument const&) { failure = "invalid"; }
		catch (std::bad_alloc const&) { failure = "out_of_memory"; }
		catch (...) {}
		GS_EVENT("pool_error pool=%llu gen=%llu request=%llu decision=%s stage=%s reason=%s hr=%u ns=%lld",
			gs_trace::id(this), m_Generation, request, attempt.reason, attempt.stage, failure, code, elapsed);
		if (m_Audit)
			std::fprintf(m_Audit, "error %llu %s %s %s %u %lld\n", request, attempt.reason,
				attempt.stage, failure, code, elapsed);
	}

	void PersistentBufferPool::Observe(uint64_t request, D3DBufferObject const& object, EBufferUsageFlags usage,
		char const* reason, long long elapsed)
	{
		auto& storage = object.Storage();
		auto* allocation = storage.resource.GetAllocation();
		auto const desc = object.GetDescriptor();
		if (buffer_audit::Get().run)
			buffer_audit::Get().Add({"alloc", buffer_audit::Now(), request, storage.identity, object.SliceGeneration(),
				object.Range().base, object.Range().length, object.Range().reserved, allocation->GetSize(),
				gs_trace::id(allocation->GetHeap()), allocation->GetOffset(), gs_trace::id(storage.resource.GetResource()),
				gs_trace::id(&object), m_Group, static_cast<uint64_t>(elapsed), reason});
		GS_EVENT("pool_buffer obj=%llu res=%llu page=%llu slice=%llu offset=%llu size=%llu gen=%llu pooled=%u usage=%u heap=%llu start=%llu allocated=%llu pool=%llu request=%llu count=%llu stride=%llu reserved=%llu reason=%s ns=%lld",
			gs_trace::id(&object), gs_trace::id(storage.resource.GetResource()), storage.identity,
			object.SliceGeneration(), object.Range().base, object.Range().length,
			m_Generation, unsigned(object.IsPooled()), unsigned(static_cast<EBufferUsageFlags::MaskType>(usage)),
			gs_trace::id(allocation->GetHeap()), allocation->GetOffset(), allocation->GetSize(),
			gs_trace::id(this), request, desc.count, desc.stride, object.Range().reserved, reason, elapsed);
		if (m_Audit)
			std::fprintf(m_Audit, "result %llu %llu %llu %llu %llu %llu %llu %u %s %lld %llu %llu\n", request,
				object.SliceGeneration(), storage.identity, object.Range().base, object.Range().length, object.Range().reserved,
				allocation->GetSize(), unsigned(object.IsPooled()), reason, elapsed, desc.count, desc.stride);
	}
#endif
}
