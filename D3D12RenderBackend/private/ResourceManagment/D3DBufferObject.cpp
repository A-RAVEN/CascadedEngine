#include <ResourceManagment/D3DBufferObject.h>
#include <RenderBackend_D3D12.h>
#include "../../../Tools/TransientIntervalTrace.h"
#include <algorithm>
#include <stdexcept>
#include <utility>
#ifdef CA_SHADER_LIFETIME_PROBES
#include "BufferAudit.h"
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#endif

namespace graphics_backend
{
#ifdef CA_SHADER_LIFETIME_PROBES
	namespace
	{
		std::mutex viewProbeMutex;
		uint64_t nextViewSequence = 1;

		bool ViewProbeEnabled()
		{
			static bool const enabled = [] {
				auto const* mode = std::getenv("CASCADED_VIEW_CASE");
				return mode && *mode;
			}();
			return enabled;
		}

		std::unique_lock<std::mutex> LockViewProbe()
		{
			std::unique_lock lock(viewProbeMutex, std::defer_lock);
			if (ViewProbeEnabled()) lock.lock();
			return lock;
		}

		FILE* ViewProbeFile() noexcept
		{
			static std::unique_ptr<FILE, decltype(&std::fclose)> const report = [] {
				FILE* file = nullptr;
				if (fopen_s(&file, "views.log", "wb") == 0)
				{
					auto const* run = std::getenv("CASCADED_VIEW_RUN");
					std::fprintf(file, "run %s\n", run && *run ? run : "-");
				}
				return std::unique_ptr<FILE, decltype(&std::fclose)>(file, &std::fclose);
			}();
			return report.get();
		}

		// Probe callers hold the lock across allocation or free and its recorded event.
		template<class... Args>
		bool ViewProbeLog(char const* format, Args... args) noexcept
		{
			if (!ViewProbeEnabled()) return false;
			auto* file = ViewProbeFile();
			return file && std::fprintf(file, format, args...) >= 0 && std::fflush(file) == 0;
		}

		char const* ProbeViewType(EResourceViewType type)
		{
			switch (type)
			{
			case EResourceViewType::eSRV: return "SRV";
			case EResourceViewType::eUAV: return "UAV";
			case EResourceViewType::eCBV: return "CBV";
			default: return "Invalid";
			}
		}

		struct ViewPublicationFailure {};
	}
#endif

	namespace
	{
		uint64_t NextBufferIdentity()
		{
			static std::atomic<uint64_t> next{1};
			auto value = next.load(std::memory_order_relaxed);
			while (value != UINT64_MAX)
			{
				if (next.compare_exchange_weak(value, value + 1, std::memory_order_relaxed)) return value;
			}
			throw std::overflow_error("D3D12 buffer identity exhausted");
		}
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	BufferStorage::AfterResource::~AfterResource()
	{
		if (buffer_audit::Get().run)
			buffer_audit::Get().Add({"release", buffer_audit::Now(), 0, page});
	}
#endif

	BufferStorage::BufferStorage(uint64_t generation, GPUResource&& allocation)
		: deviceGeneration(generation), identity(NextBufferIdentity()), resource(std::move(allocation))
	{
	}

	D3DBufferObject::D3DBufferObject(RenderBackend_D3D12* app, GPUBufferDescriptor desc,
		std::shared_ptr<BufferStorage> storage, BufferRange range, bool pooled)
		: D3D12SubobjectBase(app), m_Storage(std::move(storage)), m_Range(range),
		  m_SliceGeneration(NextBufferIdentity()), m_Descriptor(desc), m_Pooled(pooled)
	{
		if (!m_Storage || !m_Storage->deviceGeneration || m_Storage->resource.GetApp() != app ||
			CheckedBufferBytes(desc) != range.length || !GetGPUResource().GetResource() ||
			!range.Resolve(GetGPUResource().GetResource()->GetDesc().Width, 0, range.length))
			throw std::invalid_argument("Invalid D3D12 buffer storage");
	}

	GPUBufferDescriptor const& D3DBufferObject::GetDescriptor() const
	{
		return m_Descriptor;
	}

	void D3DBufferObject::SetName(castl::string const& name)
	{
		m_Name = name;
	}

	castl::string const& D3DBufferObject::GetName() const
	{
		return m_Name;
	}

	void D3DBufferObject::CopyResourceView(EResourceViewType viewType, D3D12_CPU_DESCRIPTOR_HANDLE destination)
	{
		m_CachedResourceViews.Copy(*this, viewType, destination);
	}

	D3DBufferObject::PersistentViews::Entry const& D3DBufferObject::PersistentViews::Ensure(
		D3DBufferObject const& buffer, EResourceViewType type)
	{
		if (buffer.IsPooled() && type != EResourceViewType::eSRV)
			throw std::invalid_argument("Shared structured buffer requires an SRV");
		auto found = std::find_if(m_Entries.begin(), m_Entries.end(),
			[type](Entry const& entry) { return entry.type == type; });
		if (found == m_Entries.end()) throw std::invalid_argument("Incompatible persistent buffer view");
#ifdef CA_SHADER_LIFETIME_PROBES
		auto probe = LockViewProbe();
#endif
		if (found->allocation.IsValid())
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			Trace("hit", *found);
#endif
			return *found;
		}

		if (!m_Owner) m_Owner = buffer.GetApp()->RetainCommonDescriptorAllocatorSet();
		Entry pending{type, m_Owner->m_SRV_UAV_CBV_Allocator.AllocDescriptors(1)};
		if (!pending.allocation.IsValid()) throw std::runtime_error("Cannot allocate a persistent buffer view");
		try
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			if (probe.owns_lock())
			{
				pending.sequence = nextViewSequence++;
				auto const& name = buffer.GetName();
				size_t length = (std::min<size_t>)(name.size(), pending.object.size() - 1);
				for (size_t i = 0; i < length; ++i)
					pending.object[i] = name[i] > ' ' && name[i] <= '~' ? name[i] : '_';
				if (length == 0) pending.object[0] = '-';
				Trace("acquire", pending);
				if (std::exchange(m_FailNextPublication, false)) throw ViewPublicationFailure{};
			}
#endif
			WriteBufferDescriptor(type, buffer.GetDevice().Get(), buffer.GetGPUResource().GetResource(),
				buffer.m_Descriptor, buffer.Range(), pending.allocation.CPUHandle());
		}
		catch (...)
		{
			Return(pending);
			throw;
		}
		*found = pending;
		return *found;
	}

	void D3DBufferObject::PersistentViews::Copy(D3DBufferObject const& buffer, EResourceViewType type,
		D3D12_CPU_DESCRIPTOR_HANDLE destination)
	{
		auto const& view = Ensure(buffer, type);
		buffer.GetDevice()->CopyDescriptorsSimple(1, destination, view.allocation.CPUHandle(),
			D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		IV_EVENT("external_view_copy obj=%llu res=%llu srv=%u source=%llu dest=%llu",
			gs_trace::id(&buffer), gs_trace::id(buffer.GetGPUResource().GetResource()), unsigned(type == EResourceViewType::eSRV),
			gs_trace::id(view.allocation.CPUHandle().ptr), gs_trace::id(destination.ptr));
#ifdef CA_SHADER_LIFETIME_PROBES
		auto probe = LockViewProbe();
		Trace("copy", view);
#endif
	}

	void D3DBufferObject::PersistentViews::Return(Entry& entry)
	{
		if (!entry.allocation.IsValid()) return;
#ifdef CA_SHADER_LIFETIME_PROBES
		auto const returned = entry;
#endif
		entry.allocation.Release();
#ifdef CA_SHADER_LIFETIME_PROBES
		Trace("free", returned);
#endif
	}

	void D3DBufferObject::PersistentViews::Clear()
	{
		if (!m_Owner) return;
#ifdef CA_SHADER_LIFETIME_PROBES
		auto probe = LockViewProbe();
#endif
		for (auto& entry : m_Entries) Return(entry);
		m_Owner.reset();
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	void D3DBufferObject::PersistentViews::Trace(char const* event, Entry const& entry) const noexcept
	{
		if (entry.sequence == 0) return;
		ViewProbeLog("%s %" PRIu64 " %" PRIu64 " %u %" PRIu64 " %s %s\n", event,
			m_Owner->Generation(), entry.allocation.PageId(), entry.allocation.FirstSlot(), entry.sequence,
			ProbeViewType(entry.type), entry.object.data());
	}

	bool D3DBufferObject::ProbeViewInventory(CPUDescriptorAllocatorSet const& owner)
	{
		auto probe = LockViewProbe();
		if (!probe.owns_lock()) return false;
		auto inventory = owner.m_SRV_UAV_CBV_Allocator.ReadInventory();
		return ViewProbeLog("inventory %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
			owner.Generation(), inventory.pages, inventory.free, inventory.total);
	}

	bool D3DBufferObject::ProbeViewCleanup()
	{
		return ViewProbeEnabled() && m_CachedResourceViews.ProbeCleanup(*this);
	}

	bool D3DBufferObject::PersistentViews::ProbeCleanup(D3DBufferObject const& buffer)
	{
		using enum EResourceViewType;
		auto const owner = buffer.GetApp()->RetainCommonDescriptorAllocatorSet();
		auto occupied = [&] {
			auto inventory = owner->m_SRV_UAV_CBV_Allocator.ReadInventory();
			return inventory.total - inventory.free;
		};
		auto const initial = occupied();
		auto const srv = Ensure(buffer, eSRV).allocation.CPUHandle().ptr;
		m_FailNextPublication = true;
		try
		{
			Ensure(buffer, eUAV);
			return false;
		}
		catch (ViewPublicationFailure const&) {}
		if (occupied() != initial + 1 || Ensure(buffer, eSRV).allocation.CPUHandle().ptr != srv) return false;
		auto const uav = Ensure(buffer, eUAV).allocation.CPUHandle().ptr;
		auto const cbv = Ensure(buffer, eCBV).allocation.CPUHandle().ptr;
		if (srv == uav || srv == cbv || uav == cbv || occupied() != initial + 3) return false;
		Clear();
		if (occupied() != initial) return false;
		Clear();
		if (occupied() != initial) return false;
		auto probe = LockViewProbe();
		return ViewProbeLog("probe %" PRIu64 " ok\n", owner->Generation());
	}
#endif
}
