#include "MemoryManager.h"
#include <cstring>
#include "../../../Tools/GpuSyncTrace.h"
#include "../../../Tools/TransientIntervalTrace.h"
#include <algorithm>
#include <atomic>
#include <D3D12Debug.h>
#include "MemoryDiagnostics.inl"
#include <RenderBackend_D3D12.h>
#include <codecvt>
#include <CACore/CAFormat.h>
#include <iostream>   // 旧头删掉之后要自己带（本文件用了 castl::cout / std::cerr）
#include <stdexcept>

namespace graphics_backend
{
	MemoryManager::MemoryManager(RenderBackend_D3D12* app) : D3D12SubobjectBase(app)
	{
		app->OnDeviceInit([this]()
		{
			D3D12MA::ALLOCATOR_DESC allocatorDesc = {};
			allocatorDesc.pDevice = GetDevice<ID3D12Device>().Get();
			allocatorDesc.pAdapter = GetAdapter<IDXGIAdapter>().Get();
			allocatorDesc.Flags = PrimaryFlags;

			ThrowIfFailed(D3D12MA::CreateAllocator(&allocatorDesc, m_Allocator.ReleaseAndGetAddressOf()));
		});
	}

	void MemoryManager::Release()
	{
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		m_Allocator.Reset();
	}

	D3D12MA::Allocation* MemoryManager::AllocMemory(D3D12_RESOURCE_ALLOCATION_INFO const& allocationInfo, D3D12_HEAP_TYPE heapType)
	{
		D3D12MA::Allocation* allocation;
		D3D12MA::ALLOCATION_DESC allocationDesc = {};
		allocationDesc.HeapType = D3D12_HEAP_TYPE_DEFAULT;
		ThrowIfFailed(m_Allocator->AllocateMemory(&allocationDesc, &allocationInfo, &allocation));
		return allocation;
	}

	GPUResource MemoryManager::AllocGPUResource(D3D12_RESOURCE_DESC const& resourceDesc, D3D12_HEAP_TYPE heapType,
		gpu_memory::Measurement requested, bool structuredPage)
	{
		auto& memory = GetApp()->GetMemoryDiagnostics();
		auto mutation = memory.Mutate();
		D3D12_RESOURCE_ALLOCATION_INFO allocationInfo = GetDevice()->GetResourceAllocationInfo(0, 1, &resourceDesc);
		D3D12MA::ALLOCATION_DESC allocationDesc = {};
		allocationDesc.HeapType = D3D12_HEAP_TYPE_DEFAULT;

		D3D12MA::Allocation* allocation = nullptr;
		HRESULT hr = m_Allocator->CreateResource(
			&allocationDesc,
			&resourceDesc,
			D3D12_RESOURCE_STATE_COMMON,
			NULL,
			&allocation,
			IID_NULL, NULL);

		ThrowIfFailed(hr);
		GPUResource result(this);
		const bool isBuffer = resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER;
		result.SetAllocation(allocation, m_Allocator.Get(), d3d12_memory::TrackAllocation(memory,
			*m_Allocator.Get(), *allocation, allocationDesc.HeapType,
			isBuffer ? gpu_memory::Purpose::Buffer : gpu_memory::Purpose::Texture, requested,
			structuredPage ? "d3d12ma-structured-page" : "d3d12ma-resource", structuredPage ? 0 : 1, isBuffer ? "buffer-request-overflow" : "texture-logical-bytes-unavailable"));
		return result;
	}

	GPUResource MemoryManager::AllocUploadStagingBuffer(uint64_t bufferSize)
	{
		auto& memory = GetApp()->GetMemoryDiagnostics();
		auto mutation = memory.Mutate();
		D3D12_RESOURCE_DESC resourceDesc = CD3DX12_RESOURCE_DESC::Buffer(bufferSize, D3D12_RESOURCE_FLAG_NONE);
		D3D12MA::ALLOCATION_DESC allocationDesc = {};
		allocationDesc.HeapType = D3D12_HEAP_TYPE_UPLOAD;

		D3D12MA::Allocation* allocation = nullptr;
		ThrowIfFailed(m_Allocator->CreateResource(
			&allocationDesc,
			&resourceDesc,
			D3D12_RESOURCE_STATE_COMMON,
			NULL,
			&allocation,
			IID_NULL, NULL));

		GPUResource result(this);
		result.SetAllocation(allocation, m_Allocator.Get(), d3d12_memory::TrackAllocation(memory,
			*m_Allocator.Get(), *allocation, allocationDesc.HeapType, gpu_memory::Purpose::Upload,
			bufferSize, "d3d12ma-upload"));
		return result;
	}

	GPUResource MemoryManager::AllocReadbackStagingBuffer(uint64_t bufferSize)
	{
		auto& memory = GetApp()->GetMemoryDiagnostics();
		auto mutation = memory.Mutate();
		D3D12_RESOURCE_DESC resourceDesc = CD3DX12_RESOURCE_DESC::Buffer(bufferSize, D3D12_RESOURCE_FLAG_NONE);
		D3D12MA::ALLOCATION_DESC allocationDesc = {};
		allocationDesc.HeapType = D3D12_HEAP_TYPE_READBACK;

		D3D12MA::Allocation* allocation = nullptr;
		ThrowIfFailed(m_Allocator->CreateResource(
			&allocationDesc,
			&resourceDesc,
			D3D12_RESOURCE_STATE_COPY_DEST,
			NULL,
			&allocation,
			IID_NULL, NULL));

		GPUResource result(this);
		result.SetAllocation(allocation, m_Allocator.Get(), d3d12_memory::TrackAllocation(memory,
			*m_Allocator.Get(), *allocation, allocationDesc.HeapType, gpu_memory::Purpose::Readback,
			bufferSize, "d3d12ma-readback"));
		return result;
	}

	LinearMemoryManager::LinearMemoryManager(RenderBackend_D3D12* app) : D3D12SubobjectBase(app) 
	{
		app->OnDeviceInit([this]()
		{
			D3D12MA::ALLOCATOR_DESC allocatorDesc = {};
			allocatorDesc.pDevice = GetDevice<ID3D12Device>().Get();
			allocatorDesc.pAdapter = GetAdapter<IDXGIAdapter>().Get();
			// These flags are optional but recommended.
			allocatorDesc.Flags = D3D12MA::ALLOCATOR_FLAG_MSAA_TEXTURES_ALWAYS_COMMITTED |
				D3D12MA::ALLOCATOR_FLAG_DEFAULT_POOLS_NOT_ZEROED;

			ThrowIfFailed(D3D12MA::CreateAllocator(&allocatorDesc, m_Allocator.ReleaseAndGetAddressOf()));
		});
	}

	void LinearMemoryManager::Release()
	{
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		Reset();
		while (HasCachedPage()) TrimCachedPage();
		m_PageReceipts.reset();
		m_Allocator.Reset();
	}

	ComPtr<D3D12MA::Allocation> LinearMemoryManager::CreateUpload(D3D12_RESOURCE_DESC const& resourceDesc)
	{
		D3D12MA::ALLOCATION_DESC allocationDesc = {};
		allocationDesc.HeapType = D3D12_HEAP_TYPE_UPLOAD;

		ComPtr<D3D12MA::Allocation> allocation;
		ThrowIfFailed(m_Allocator->CreateResource(&allocationDesc, &resourceDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, allocation.GetAddressOf(), IID_NULL, nullptr));
		return allocation;
	}

	void LinearMemoryManager::BeginMemoryCycle() noexcept
	{
		auto& memory = GetApp()->GetMemoryDiagnostics();
		if (memory.Enabled()) m_MemoryCycle.sequence = memory.NextCycle();
	}

	void LinearMemoryManager::ReadMemoryUsage(gpu_memory::Context& context) const noexcept
	{
		context.pages = m_UploadPages.size();
		context.capacity = context.pages * PageBytes; // At most 32 retained pages.
		context.temporaryBytes = m_MemoryCycle.temporaryBytes;
		context.current = m_MemoryCycle;
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	// Faults only affect the issuing thread after one successful ordinary write.
	namespace
	{
		struct UploadFault
		{
			unsigned stage = 0;
			bool ready = false, hit = false;

			bool Consume(unsigned at) noexcept
			{
				if (!ready || stage != at || hit) return false;
				hit = true;
				return true;
			}
		};
		thread_local UploadFault uploadFault;
	}
	extern "C" __declspec(dllexport) bool TestUploadFailure(unsigned action) noexcept
	{
		if (action == 3)
		{
			bool hit = uploadFault.hit;
			uploadFault = {};
			return hit;
		}
		if (uploadFault.stage || (action != 1 && action != 2)) return false;
		uploadFault.stage = action;
		return true;
	}
#endif

	ID3D12Resource* LinearMemoryManager::AllocUploadStagingBuffer(uint64_t bytes, gpu_memory::Measurement payload)
	{
		return ReserveUpload(bytes, payload.value_or(bytes), UploadKind::Exclusive).resource;
	}

	LinearMemoryManager::UploadRange LinearMemoryManager::ReserveConstantUpload(uint64_t bytes)
	{
		return ReserveUpload(bytes, bytes, UploadKind::Constant);
	}

	LinearMemoryManager::UploadRange LinearMemoryManager::ReserveUpload(uint64_t bytes, uint64_t payload, UploadKind kind)
	{
		if (!bytes) ThrowIfFailed(E_INVALIDARG);
		auto& memory = GetApp()->GetMemoryDiagnostics();
		auto mutation = memory.Mutate();
		// CopyBufferRegion uses byte offsets, even when the destination CBV
		// is aligned. Texture footprints still own their entire resource.
		bool const exclusive = kind == UploadKind::Exclusive;
		size_t page = m_BorrowedPages;
		if (!exclusive && bytes <= PageBytes)
		{
			for (size_t i = 0; i < m_BorrowedPages; ++i)
				if (bytes <= PageBytes - m_Ends[i])
				{
					page = i;
					break;
				}
		}
		bool const temporary = bytes > PageBytes || page == MaxPages;
		bool const firstUse = !temporary && page == m_BorrowedPages;
		bool const createdPage = firstUse && page == m_UploadPages.size();
		// The retained search is bounded by MaxPages. Overflow has no fixed
		// page count, so use best fit instead of rescanning every old page.
		bool const packedOverflow = temporary && kind == UploadKind::Constant && bytes <= PageBytes;
		auto const tail = packedOverflow ? m_ConstantTails.lower_bound(bytes) : m_ConstantTails.end();
		bool const reuseTail = tail != m_ConstantTails.end();
		bool const created = createdPage || (temporary && !reuseTail);
		uint64_t const capacity = temporary && !packedOverflow ? bytes : PageBytes;
		uint64_t const offset = temporary ? (reuseTail ? PageBytes - tail->first : 0) :
			(firstUse ? 0 : m_Ends[page]);
		auto& pool = temporary ? m_Allocations : m_UploadPages;
		auto const index = temporary ? (reuseTail ? tail->second : pool.size()) : page;
		if (created)
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			if (kind == UploadKind::Buffer && uploadFault.Consume(1)) ThrowIfFailed(E_OUTOFMEMORY);
			if (kind == UploadKind::Constant)
			{
				static std::atomic_bool failOnce{[] {
					auto const* fault = std::getenv("CA_CONSTANT_FAULT");
					return fault && std::strcmp(fault, "create") == 0;
				}()};
				if (failOnce.exchange(false))
				{
					GS_EVENT("cfault stage=1");
					ThrowIfFailed(E_OUTOFMEMORY);
				}
			}
#endif
			pool.push_back(CreateUpload(CD3DX12_RESOURCE_DESC::Buffer(capacity)));
		}
		auto& allocation = pool[index];
		auto* resource = allocation ? allocation->GetResource() : nullptr;
		if (!resource) ThrowIfFailed(E_FAIL);
		if (created)
			GS_EVENT("dupload owner=%llu alloc=%llu res=%llu bytes=%llu temporary=%u",
				gs_trace::id(this), gs_trace::id(allocation.Get()), gs_trace::id(resource),
				gs_trace::id(allocation->GetSize()), unsigned(temporary));
		if (packedOverflow)
		{
			auto const remaining = PageBytes - offset - bytes;
			if (reuseTail)
			{
				auto node = m_ConstantTails.extract(tail);
				if (remaining)
				{
					node.key() = remaining;
					m_ConstantTails.insert(std::move(node));
				}
			}
			else if (remaining)
			{
				try { m_ConstantTails.emplace(remaining, index); }
				catch (...) { pool.pop_back(); throw; }
			}
		}
		if (firstUse) ++m_BorrowedPages;
		if (!temporary) m_Ends[page] = exclusive ? PageBytes : offset + bytes;
		if (memory.Enabled())
		{
			d3d12_memory::Add(memory, m_MemoryCycle.requests, 1);
			d3d12_memory::Add(memory, m_MemoryCycle.payload, payload);
			if (temporary)
			{
				d3d12_memory::Add(memory, m_MemoryCycle.temporaryRequests, 1);
				d3d12_memory::Add(memory, m_MemoryCycle.temporaryRequested, bytes);
				// Logical requests include every slice. Count physical pages once.
				if (created) d3d12_memory::Add(memory, m_MemoryCycle.temporaryBytes, allocation->GetSize());
			}
			else
			{
				d3d12_memory::Add(memory, m_MemoryCycle.occupied, exclusive ? PageBytes : bytes);
				if (firstUse)
				{
					d3d12_memory::Add(memory, m_MemoryCycle.pagesUsed, 1);
					d3d12_memory::Add(memory, createdPage ? m_MemoryCycle.createdPages : m_MemoryCycle.reusedPages, 1);
				}
			}
			if (created)
			{
				try
				{
					auto& receipts = temporary ? m_TemporaryReceipts : m_PageReceipts;
					if (!receipts) receipts.emplace();
					receipts->emplace_back(d3d12_memory::TrackAllocation(memory, *m_Allocator.Get(), *allocation.Get(),
						D3D12_HEAP_TYPE_UPLOAD, gpu_memory::Purpose::Upload, capacity,
						temporary ? "d3d12ma-slot-upload-temporary" : "d3d12ma-slot-upload-page"));
				}
				catch (...)
				{
					memory.Fail();
				}
			}
		}
		GS_EVENT("cstage res=%llu offset=%llu size=%llu capacity=%llu temporary=%u created=%u bytes=%llu",
			gs_trace::id(resource), gs_trace::id(offset), gs_trace::id(bytes), gs_trace::id(resource->GetDesc().Width),
			unsigned(temporary), unsigned(created), gs_trace::id(allocation->GetSize()));
		return {resource, offset, bytes};
	}

	LinearMemoryManager::UploadRange LinearMemoryManager::StageBufferUpload(void const* source, uint64_t bytes)
	{
		if (!source || bytes > SIZE_MAX) ThrowIfFailed(E_INVALIDARG);
		auto const range = ReserveUpload(bytes, bytes, UploadKind::Buffer);
		auto const width = range.resource->GetDesc().Width;
		if (range.offset > width || bytes > width - range.offset || range.offset > SIZE_MAX - bytes)
			ThrowIfFailed(E_BOUNDS);

		D3D12_RANGE const noRead{0, 0};
		void* mapped = nullptr;
#ifdef CA_SHADER_LIFETIME_PROBES
		if (uploadFault.Consume(2)) ThrowIfFailed(E_FAIL);
#endif
		ThrowIfFailed(range.resource->Map(0, &noRead, &mapped));
		if (!mapped)
		{
			range.resource->Unmap(0, &noRead);
			ThrowIfFailed(E_POINTER);
		}
		// Only non-throwing operations between Map and Unmap.
		auto const begin = static_cast<SIZE_T>(range.offset);
		auto const size = static_cast<SIZE_T>(bytes);
		std::memcpy(static_cast<BYTE*>(mapped) + begin, source, size);
		D3D12_RANGE const written{begin, begin + size};
		range.resource->Unmap(0, &written);
#ifdef CA_SHADER_LIFETIME_PROBES
		if (uploadFault.stage) uploadFault.ready = true;
#endif
		return range;
	}

	void LinearMemoryManager::Reset()
	{
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		m_BorrowedPages = 0;
		m_ConstantTails.clear();
#ifdef CA_SHADER_LIFETIME_PROBES
		if (gs_trace::enabled())
			for (auto const& allocation : m_Allocations)
				GS_EVENT("duploadfree owner=%llu alloc=%llu res=%llu bytes=%llu temporary=1",
					gs_trace::id(this), gs_trace::id(allocation.Get()),
					gs_trace::id(allocation->GetResource()), gs_trace::id(allocation->GetSize()));
#endif
		m_Allocations.clear();
		if (m_TemporaryReceipts) m_TemporaryReceipts->clear();
		m_MemoryCycle = {};
	}

	void LinearMemoryManager::TrimCachedPage()
	{
		// Only a retired slot or teardown calls this. No command can refer to
		// the page, and the next recording starts with an empty borrowed prefix.
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		GS_EVENT("duploadfree owner=%llu alloc=%llu res=%llu bytes=%llu temporary=0",
			gs_trace::id(this), gs_trace::id(m_UploadPages.back().Get()),
			gs_trace::id(m_UploadPages.back()->GetResource()), gs_trace::id(m_UploadPages.back()->GetSize()));
		m_UploadPages.pop_back();
		if (m_PageReceipts && !m_PageReceipts->empty()) m_PageReceipts->pop_back();
	}

	bool AliasedGPUResource::IsValid() const
	{
		return p_OwningAllocator && m_Cycle && m_Cycle == p_OwningAllocator->m_PlacementCycle;
	}

	AliasedMemoryAllocator::VirtualBlock& AliasedMemoryAllocator::Resolve(AliasedGPUResource const& handle)
	{
		if (handle.p_OwningAllocator != this || !handle.IsValid() || handle.m_BlockID >= m_ActiveBlocks ||
			handle.m_ResourceID >= m_Blocks[handle.m_BlockID]->m_Resources.size())
			throw std::invalid_argument("Expired graph allocation");
		return *m_Blocks[handle.m_BlockID];
	}

	void AliasedGPUResource::FreeVirtualMemmories()
	{
		auto& block = p_OwningAllocator->Resolve(*this);
		auto& allocation = block.m_Resources[m_ResourceID].m_Allocation;
		block.m_Block->FreeAllocation(allocation);
		IV_EVENT("iv_free epoch=%llu block=%llu slot=%llu", m_Cycle,
			gs_trace::id(m_BlockID), gs_trace::id(m_ResourceID));
		allocation = {};
	}

	ResourceInfo const& AliasedGPUResource::GetResourceInfo() const
	{
		return p_OwningAllocator->Resolve(*this).m_Resources[m_ResourceID];
	}

	ID3D12Resource* AliasedGPUResource::GetResource() const
	{
		auto& block = p_OwningAllocator->Resolve(*this);
		if (m_ResourceID >= block.m_BlockPlacedResources.size())
			throw std::invalid_argument("Uncommitted graph allocation");
		return block.m_BlockPlacedResources[m_ResourceID].Get();
	}

	AliasedMemoryAllocator::AliasedMemoryAllocator(RenderBackend_D3D12* app, ComPtr<D3D12MA::Allocator> allocator, uint64_t virtualBlockSize)
		: D3D12SubobjectBase(app), m_Allocator(allocator), m_VirtualBlockSize(virtualBlockSize)
	{
		if (!virtualBlockSize || virtualBlockSize == UINT64_MAX)
			throw std::invalid_argument("Invalid initial graph block size");
	}

	AliasedMemoryAllocator::AliasedMemoryAllocator(RenderBackend_D3D12* app, uint64_t virtualBlockSize)
		: AliasedMemoryAllocator(app, app->GetMemoryManager().GetAllocator(), virtualBlockSize)
	{
	}

	static bool ValidRequirement(UINT64 size, UINT64 alignment)
	{
		return size && alignment && !(alignment & (alignment - 1)) &&
			size != UINT64_MAX && size <= UINT64_MAX - (alignment - 1);
	}

	static uint64_t AlignedBytes(uint64_t size, uint64_t alignment)
	{
		if (!ValidRequirement(size, alignment))
			throw std::invalid_argument("Invalid graph block size or alignment");
		return (size + (alignment - 1)) & ~(alignment - 1);
	}

	static GraphHeapGroup SelectGraphHeap(D3D12_RESOURCE_HEAP_TIER tier, D3D12_HEAP_TYPE type,
		D3D12_RESOURCE_DESC const& desc)
	{
		if (type != D3D12_HEAP_TYPE_DEFAULT)
		{
			if ((type != D3D12_HEAP_TYPE_UPLOAD && type != D3D12_HEAP_TYPE_READBACK &&
				type != D3D12_HEAP_TYPE_GPU_UPLOAD) || desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER)
				throw std::invalid_argument("Graph CPU-visible heaps require buffers and standard heap properties");
			return {type, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS};
		}
		if (tier >= D3D12_RESOURCE_HEAP_TIER_2)
			return {type, D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES};
		if (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
			return {type, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS};
		if (desc.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL))
			return {type, D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES};
		return {type, D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES};
	}

	static void AllocationDiagnostic(char const* stage, ResourceInfo const& info, HRESULT error,
		void const* block = nullptr, UINT64 bytes = 0)
	{
		auto const& desc = info.m_Desc;
		auto const& r = info.request;
		CA_LOG_ERR("D3D12 graph stage={} id={} cycle={} batch={} usage={} dimension={} format={} flags={} "
			"width={} height={} layers={} mips={} samples={} size={} alignment={} block={} bytes={} hr={}",
			stage, r.identity, r.cycle, r.batch, r.usage, UINT(desc.Dimension), UINT(desc.Format), UINT(desc.Flags),
			desc.Width, desc.Height, desc.DepthOrArraySize, desc.MipLevels, desc.SampleDesc.Count,
			info.m_Size, info.m_Alignment, block, bytes, UINT(error));
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	namespace block_probe
	{
		static thread_local unsigned fault = 0;
		static thread_local size_t bindings = 0;

		static bool Inject(unsigned mode)
		{
			if (fault != mode) return false;
			fault = 0;
			printf("[block] fault mode=%u\n", mode);
			return true;
		}

		struct FreeSpace
		{
			uint64_t total = 0, largest = 0;

			void Add(uint64_t capacity, castl::vector<ResourceInfo> const& resources, uint64_t alignment)
			{
				std::vector<std::pair<uint64_t, uint64_t>> live;
				for (auto const& resource : resources)
					if (resource.m_Allocation.AllocHandle)
						live.emplace_back(resource.m_Offset, resource.m_Offset + resource.m_Size);
				std::sort(live.begin(), live.end());
				uint64_t cursor = 0;
				auto gap = [&](uint64_t end) {
					auto const size = end - cursor;
					auto const padding = (alignment - cursor % alignment) % alignment;
					if (size > UINT64_MAX - total) throw std::invalid_argument("Graph free space overflow");
					total += size;
					if (size > padding) largest = (std::max)(largest, size - padding);
				};
				for (auto const& [begin, end] : live)
				{
					gap(begin);
					cursor = end;
				}
				gap(capacity);
			}
		};
	}

	extern "C" __declspec(dllexport) bool GraphBlockProbe(unsigned mode) noexcept try
	{
		auto const heap = D3D12_HEAP_TYPE_DEFAULT;
		auto const tier1 = D3D12_RESOURCE_HEAP_TIER_1, tier2 = D3D12_RESOURCE_HEAP_TIER_2;
		auto const buffer = CD3DX12_RESOURCE_DESC::Buffer(128);
		auto texture = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM, 7, 5);
		auto target = texture;
		target.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		auto depth = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_D32_FLOAT, 7, 5);
		depth.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
		bool overflow = false;
		try { AlignedBytes(UINT64_MAX - 1, 8); }
		catch (std::invalid_argument const&) { overflow = true; }
		if (!overflow || AlignedBytes(1025, 256) != 1280 || AlignedBytes(1024, 256) != 1024 ||
			ValidRequirement(1024, 6) || ValidRequirement(1024, 0) ||
			SelectGraphHeap(tier1, heap, buffer).flags != D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS ||
			SelectGraphHeap(tier1, heap, texture).flags != D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES ||
			SelectGraphHeap(tier1, heap, target).flags != D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES ||
			SelectGraphHeap(tier1, heap, depth) != SelectGraphHeap(tier1, heap, target) ||
			SelectGraphHeap(tier2, heap, texture) != SelectGraphHeap(tier2, heap, buffer) ||
			SelectGraphHeap(tier2, heap, target).flags != D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES ||
			SelectGraphHeap(tier2, D3D12_HEAP_TYPE_UPLOAD, buffer) == SelectGraphHeap(tier2, heap, buffer))
			return false;
		printf("[block] values ok=1\n");
		block_probe::fault = mode;
		block_probe::bindings = 0;
		block_probe::tracing = true;
		return true;
	}
	catch (...) { return false; }

	extern "C" __declspec(dllexport) bool GraphAllocationFault(unsigned fault) noexcept
	{
		using namespace allocation_probe;
		tracing = true;
		allocation_probe::fault = fault;
		placements = 0;
		if (!fault)
		{
			if (ValidRequirement(0, 1) || ValidRequirement(UINT64_MAX, 1) || ValidRequirement(1, 0) ||
				ValidRequirement(4, 3) || ValidRequirement(UINT64_MAX - 1, 4) || !ValidRequirement(65536, 65536) ||
				GraphAllocationError(DXGI_ERROR_DEVICE_REMOVED) != GraphError::DeviceLost ||
				GraphAllocationError(DXGI_ERROR_DEVICE_RESET) != GraphError::DeviceLost ||
				GraphAllocationError(E_OUTOFMEMORY) != GraphError::Acquire)
				return false;
			printf("[alloc-values] checked=1\n");
		}
		return true;
	}
#endif

	AliasedGPUResource AliasedMemoryAllocator::AllocateGPUResource(D3D12_RESOURCE_DESC const& resourceDesc,
		D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_STATES initialState, GraphRequest request)
	{
		AliasedGPUResource result{};
		if (!m_PlacementCycle)
		{
			static std::atomic<uint64_t> nextCycle{1};
			m_PlacementCycle = nextCycle.fetch_add(1, std::memory_order_relaxed);
			if (!m_PlacementCycle) throw std::bad_alloc();
		}
		result.p_OwningAllocator = this;
		result.m_Cycle = m_PlacementCycle;
		request.cycle = m_PlacementCycle;
		ResourceInfo info{};
		info.m_Desc = resourceDesc;
		info.request = request;
		info.m_InitialState = initialState;
		auto device = GetDevice();
		if (resourceDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER)
		{
			auto const format = resourceDesc.Format;
			auto view = format;
			auto srv = format;
			switch (format)
			{
			case DXGI_FORMAT_R32_TYPELESS: view = DXGI_FORMAT_D32_FLOAT; srv = DXGI_FORMAT_R32_FLOAT; break;
			case DXGI_FORMAT_R32G8X24_TYPELESS: view = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; srv = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS; break;
			case DXGI_FORMAT_R16_TYPELESS: view = DXGI_FORMAT_D16_UNORM; srv = DXGI_FORMAT_R16_UNORM; break;
			case DXGI_FORMAT_R24G8_TYPELESS: view = DXGI_FORMAT_D24_UNORM_S8_UINT; srv = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; break;
			}
			if (!(resourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) view = srv;
			D3D12_FEATURE_DATA_FORMAT_SUPPORT support{view};
			auto hr = device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support));
			UINT required = resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D ? D3D12_FORMAT_SUPPORT1_TEXTURE1D :
				resourceDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? D3D12_FORMAT_SUPPORT1_TEXTURE3D : D3D12_FORMAT_SUPPORT1_TEXTURE2D;
			if (resourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) required |= D3D12_FORMAT_SUPPORT1_RENDER_TARGET;
			if (resourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) required |= D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL;
			if (resourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) required |= D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW;
			auto read = support;
			UINT readable = 0;
			if (SUCCEEDED(hr) && (request.usage & UINT(EResourceUsage::eShaderResource)))
			{
				readable = resourceDesc.SampleDesc.Count > 1 ? D3D12_FORMAT_SUPPORT1_MULTISAMPLE_LOAD :
					D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE;
				if (srv != view)
				{
					read = {srv};
					hr = device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &read, sizeof(read));
				}
			}
			if (SUCCEEDED(hr) && resourceDesc.SampleDesc.Count > 1)
			{
				D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS samples{view, resourceDesc.SampleDesc.Count};
				hr = device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &samples, sizeof(samples));
				if (SUCCEEDED(hr) && samples.NumQualityLevels <= resourceDesc.SampleDesc.Quality) hr = E_INVALIDARG;
			}
			if (FAILED(hr) || (support.Support1 & required) != required || (readable && !(read.Support1 & readable)))
			{
				CA_LOG_ERR("D3D12 format support view={} available={} required={} srv={} available={} any={}",
					UINT(view), UINT(support.Support1), required, UINT(srv), UINT(read.Support1), readable);
				AllocationDiagnostic("support", info, hr);
				if (GraphAllocationError(hr) == GraphError::DeviceLost) throw HrException(hr);
				throw std::invalid_argument("Unsupported graph format or sample count");
			}
		}

		auto const needs = device->GetResourceAllocationInfo(0, 1, &resourceDesc);
		info.m_Size = needs.SizeInBytes;
		info.m_Alignment = needs.Alignment;
#ifdef CA_SHADER_LIFETIME_PROBES
		if (allocation_probe::Consume(1)) info.m_Size = UINT64_MAX;
#endif
		if (!ValidRequirement(info.m_Size, info.m_Alignment))
		{
			auto hr = device->GetDeviceRemovedReason();
			AllocationDiagnostic("requirements", info, hr);
			ThrowIfFailed(hr);
			throw std::invalid_argument("Invalid graph resource requirements");
		}
		auto const group = SelectGraphHeap(m_Allocator->GetD3D12Options().ResourceHeapTier, heapType, resourceDesc);
		IV_EVENT("iv_request epoch=%llu group=%u size=%llu align=%llu first=%u last=%u",
			m_PlacementCycle, group.Id(), info.m_Size, info.m_Alignment, request.batch, request.lastBatch);
		for (size_t i = 0; i < m_ActiveBlocks; ++i)
		{
			auto& block = *m_Blocks[i];
			if (block.m_Group == group && block.TryAllocateGPUResource(info, result)) return result;
		}

		auto const capacity = (std::max)(m_VirtualBlockSize, AlignedBytes(info.m_Size, info.m_Alignment));
#ifdef CA_SHADER_LIFETIME_PROBES
		if (block_probe::tracing)
		{
			block_probe::FreeSpace space;
			for (size_t i = 0; i < m_ActiveBlocks; ++i)
			{
				auto const& block = *m_Blocks[i];
				if (block.m_Group == group) space.Add(block.m_Capacity, block.m_Resources, info.m_Alignment);
			}
			printf("[block] grow group=%u block=%zu capacity=%llu need=%llu free=%llu largest=%llu\n",
				group.Id(), m_ActiveBlocks, capacity, info.m_Size, space.total, space.largest);
		}
#endif
		try
		{
			if (m_ActiveBlocks == m_Blocks.size())
				m_Blocks.push_back(std::make_unique<VirtualBlock>(group, m_ActiveBlocks, capacity));
			else if (m_Blocks[m_ActiveBlocks]->m_Capacity != capacity || m_Blocks[m_ActiveBlocks]->m_Group != group)
				m_Blocks[m_ActiveBlocks] = std::make_unique<VirtualBlock>(group, m_ActiveBlocks, capacity);
		}
		catch (HrException const& e)
		{
			AllocationDiagnostic("virtual-create", info, e.Error());
			throw;
		}
		auto& block = *m_Blocks[m_ActiveBlocks++];
		IV_EVENT("iv_open epoch=%llu group=%u block=%llu capacity=%llu", m_PlacementCycle,
			group.Id(), gs_trace::id(block.m_Index), capacity);
		if (!block.TryAllocateGPUResource(info, result))
		{
			AllocationDiagnostic("virtual", info, E_OUTOFMEMORY, block.m_Block.Get(), capacity);
			throw std::bad_alloc();
		}
		return result;
	}

	// Latest physical owner per byte. Preserve both tails when replacing part
	// of a segment, even if the old virtual allocation has already been freed.
	bool AliasedMemoryAllocator::FindPredecessors(std::vector<GraphPlacement> const& placements,
		std::vector<GraphOverlap>& edges)
	{
		edges.clear();
		if (placements.empty()) return true;
		struct Segment { uint64_t end; size_t index; };
		std::map<ID3D12Heap*, std::map<uint64_t, Segment>> heaps;
		auto const& cycle = placements.front();
		for (size_t i = 0; i < placements.size(); ++i)
		{
			auto const& p = placements[i];
			if (!p.heap || !p.slot || p.slot != cycle.slot || p.cycle != cycle.cycle || !p.cycle ||
				p.begin < p.base || p.bytes > UINT64_MAX - p.base || p.begin >= p.end || p.end > p.base + p.bytes)
				return false;
			auto& ranges = heaps[p.heap];
			auto it = ranges.lower_bound(p.begin);
			if (it != ranges.begin() && std::prev(it)->second.end > p.begin) --it;
			while (it != ranges.end() && it->first < p.end)
			{
				auto const [begin, segment] = *it;
				edges.push_back({segment.index, i, (std::max)(p.begin, begin), (std::min)(p.end, segment.end)});
				it = ranges.erase(it);
				if (begin < p.begin) ranges.emplace(begin, Segment{p.begin, segment.index});
				if (segment.end > p.end) ranges.emplace(p.end, segment);
			}
			ranges.emplace(p.begin, Segment{p.end, i});
		}
		return true;
	}

	void AliasedMemoryAllocator::LogAllocatorStates()
	{
		for (size_t i = 0; i < m_ActiveBlocks; ++i)
		{
			auto const& block = *m_Blocks[i];
			castl::cout << "block " << i << " bytes:" << block.m_MaxSize << " capacity:" << block.m_Capacity << castl::endl;
			for (auto const& info : block.m_Resources)
				castl::cout << "resource " << info.request.identity << " offset:" << info.m_Offset << " size:" << info.m_Size << castl::endl;
		}
	}

	void AliasedMemoryAllocator::CommitAllocations()
	{
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		for (size_t i = 0; i < m_ActiveBlocks; ++i)
			m_Blocks[i]->CommitBlock(*this);
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	void AliasedMemoryAllocator::ReservePlacementRegion(std::vector<PlacementCandidate> const& candidates, uint64_t bytes)
	{
		if (candidates.empty()) return;
		auto const& first = *candidates.front().resource;
		auto& block = Resolve(first);
		if (block.p_BlockAllocation || !bytes || !block.m_MaxAlignment ||
			block.m_MaxSize > UINT64_MAX - (block.m_MaxAlignment - 1))
			throw std::runtime_error("Invalid placement region");
		auto const base = castl::alignto<uint64_t>(block.m_MaxSize, block.m_MaxAlignment);
		if (base > block.m_Capacity || bytes > block.m_Capacity - base)
			throw std::runtime_error("Placement region exceeds block capacity");

		for (size_t i = 0; i < candidates.size(); ++i)
		{
			auto const& candidate = candidates[i];
			auto const& resource = *candidate.resource;
			if (&Resolve(resource) != &block)
				throw std::runtime_error("Placement candidate belongs to a different block");
			auto const& info = block.m_Resources[resource.m_ResourceID];
			if (candidate.offset > bytes || info.m_Size > bytes - candidate.offset ||
				(base + candidate.offset) % info.m_Alignment || candidate.firstBatch > candidate.lastBatch)
				throw std::runtime_error("Invalid placement candidate range");

			for (size_t j = 0; j < i; ++j)
			{
				auto const& prior = candidates[j];
				auto const& priorInfo = block.m_Resources[prior.resource->m_ResourceID];
				if (resource.m_ResourceID == prior.resource->m_ResourceID ||
					(candidate.firstBatch <= prior.lastBatch && prior.firstBatch <= candidate.lastBatch &&
					 candidate.offset < prior.offset + priorInfo.m_Size && prior.offset < candidate.offset + info.m_Size))
					throw std::runtime_error("Overlapping live placement candidates");
			}
		}
		for (auto const& candidate : candidates)
			block.m_Resources[candidate.resource->m_ResourceID].m_Offset = base + candidate.offset;
		block.m_MaxSize = base + bytes;
	}
#endif

	void AliasedMemoryAllocator::Reset()
	{
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		m_PlacementCycle = 0;
		for (size_t i = 0; i < m_ActiveBlocks; ++i)
			m_Blocks[i]->Reset();
		m_ActiveBlocks = 0;
		m_MemoryCycle = {};
	}

	void AliasedMemoryAllocator::Release()
	{
		Reset();
		m_Blocks.clear();
	}

	void AliasedMemoryAllocator::ReadMemoryUsage(gpu_memory::Cycle& cycle) const noexcept
	{
		cycle.aliasBindings = m_MemoryCycle.aliasBindings;
		cycle.aliasAllocations = m_MemoryCycle.aliasAllocations;
		cycle.aliasBytes = m_MemoryCycle.aliasBytes;
		cycle.aliasVirtualBytes = m_MemoryCycle.aliasVirtualBytes;
		cycle.aliasRequested = m_MemoryCycle.aliasRequested;
		cycle.aliasUnknown = m_MemoryCycle.aliasUnknown;
		cycle.aliasReusedBindings = m_MemoryCycle.aliasReusedBindings;
	}

	AliasedMemoryAllocator::VirtualBlock::VirtualBlock(GraphHeapGroup group, size_t index, uint64_t capacity)
		: m_Group(group), m_Index(index), m_Capacity(capacity)
	{
		D3D12MA::VIRTUAL_BLOCK_DESC blockDesc = {};
		blockDesc.Size = capacity;
		ThrowIfFailed(CreateVirtualBlock(&blockDesc, m_Block.GetAddressOf()));
	}

	void AliasedMemoryAllocator::VirtualBlock::Reset()
	{
		m_BlockPlacedResources.clear();
		if (m_BindingReceipts) m_BindingReceipts->clear();
#ifdef CA_SHADER_LIFETIME_PROBES
		if (p_BlockAllocation)
			GS_EVENT("dphysicalfree cycle=%llu block=%llu alloc=%llu heap=%llu base=%llu bytes=%llu",
				m_PhysicalCycle, gs_trace::id(m_Index), gs_trace::id(p_BlockAllocation.Get()),
				gs_trace::id(p_BlockAllocation->GetHeap()), p_BlockAllocation->GetOffset(), p_BlockAllocation->GetSize());
		m_PhysicalCycle = 0;
		if (m_TracedCycle && p_BlockAllocation)
		{
			auto const memory = reinterpret_cast<uintptr_t>(p_BlockAllocation->GetHeap());
			auto const base = p_BlockAllocation->GetOffset();
			auto const bytes = p_BlockAllocation->GetSize();
			p_BlockAllocation.Reset();
			printf("[block] release epoch=%llu block=%zu memory=%zu base=%llu bytes=%llu\n",
				m_TracedCycle, m_Index, memory, base, bytes);
			m_TracedCycle = 0;
		}
		else
#endif
			p_BlockAllocation.Reset();
		m_PhysicalReceipt.Reset();
		m_Resources.clear();
		m_MaxSize = 0;
		m_MaxAlignment = 0;
		m_HasMSAA = false;
		m_Block->Clear();
	}

	bool AliasedMemoryAllocator::VirtualBlock::TryAllocateGPUResource(ResourceInfo const& info, AliasedGPUResource& result)
	{
		D3D12MA::VIRTUAL_ALLOCATION_DESC desc{};
		// Search a fitting hole before extending the tail. Exact-size holes are
		// common when a whole buffer page retires between graph batches.
		desc.Flags = D3D12MA::VIRTUAL_ALLOCATION_FLAG_STRATEGY_MIN_MEMORY;
		desc.Size = info.m_Size;
		desc.Alignment = info.m_Alignment;
		ResourceInfo placed = info;
#ifdef CA_SHADER_LIFETIME_PROBES
		if (allocation_probe::Consume(2))
		{
			AllocationDiagnostic("virtual", info, E_OUTOFMEMORY, m_Block.Get());
			throw std::bad_alloc();
		}
#endif
		auto hr = m_Block->Allocate(&desc, &placed.m_Allocation, &placed.m_Offset);
		if (hr == E_OUTOFMEMORY) return false;
		if (FAILED(hr))
		{
			AllocationDiagnostic("virtual", info, hr, m_Block.Get());
			throw HrException(hr);
		}
		if (placed.m_Offset > m_Capacity || desc.Size > m_Capacity - placed.m_Offset ||
			placed.m_Offset % desc.Alignment)
		{
			AllocationDiagnostic("virtual-range", info, E_INVALIDARG, m_Block.Get(), m_Capacity);
			throw std::bad_alloc();
		}
		m_MaxAlignment = (std::max)(m_MaxAlignment, desc.Alignment);
		m_MaxSize = (std::max)(m_MaxSize, placed.m_Offset + desc.Size);
		m_HasMSAA |= info.m_Desc.SampleDesc.Count > 1;
		m_Resources.push_back(placed);
		result.m_BlockID = m_Index;
		result.m_ResourceID = m_Resources.size() - 1;
		IV_EVENT("iv_reserve epoch=%llu block=%llu slot=%llu offset=%llu size=%llu align=%llu",
			info.request.cycle, gs_trace::id(m_Index), gs_trace::id(result.m_ResourceID),
			placed.m_Offset, desc.Size, desc.Alignment);
		return true;
	}

	void AliasedMemoryAllocator::VirtualBlock::CommitBlock(AliasedMemoryAllocator& owner)
	{
		if (m_MaxSize > 0)
		{
			auto* allocator = owner.m_Allocator.Get();
			auto device = owner.GetDevice();
			auto& memory = owner.GetApp()->GetMemoryDiagnostics();
			auto& cycle = owner.m_MemoryCycle;
			if (p_BlockAllocation || m_MaxSize > m_Capacity)
				throw std::invalid_argument("Invalid graph block at commit");
			auto const heapType = m_Group.type;
			D3D12MA::ALLOCATION_DESC allocationDesc = {};
			allocationDesc.HeapType = heapType;
			allocationDesc.Flags = D3D12MA::ALLOCATION_FLAG_CAN_ALIAS;
			allocationDesc.ExtraHeapFlags = m_Group.flags;
			// PrimaryFlags allows the default pools to use non-MSAA heaps.
			// A block containing MSAA needs a separate MSAA-capable heap.
			if (m_HasMSAA) allocationDesc.Flags |= D3D12MA::ALLOCATION_FLAG_COMMITTED;
			D3D12_RESOURCE_ALLOCATION_INFO resourceAllocationInfo = {};
			resourceAllocationInfo.Alignment = (std::max<uint64_t>)(m_MaxAlignment, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
			resourceAllocationInfo.SizeInBytes = AlignedBytes(m_MaxSize, resourceAllocationInfo.Alignment);
			HRESULT allocationResult =
#ifdef CA_SHADER_LIFETIME_PROBES
				(block_probe::fault == 1 && std::any_of(owner.m_Blocks.begin(), owner.m_Blocks.begin() + m_Index,
					[this](auto const& prior) { return prior->m_Group == m_Group && prior->p_BlockAllocation; }) &&
					block_probe::Inject(1)) ? E_OUTOFMEMORY :
				allocation_probe::Consume(3) ? E_OUTOFMEMORY :
#endif
				allocator->AllocateMemory(&allocationDesc, &resourceAllocationInfo, p_BlockAllocation.GetAddressOf());
			if (FAILED(allocationResult))
			{
				AllocationDiagnostic("physical", m_Resources.front(), allocationResult, m_Block.Get(), resourceAllocationInfo.SizeInBytes);
				throw HrException(allocationResult);
			}
			auto* heap = p_BlockAllocation->GetHeap();
			auto const base = p_BlockAllocation->GetOffset();
			auto const bytes = p_BlockAllocation->GetSize();
			IV_EVENT("iv_backing epoch=%llu block=%llu heap=%llu base=%llu bytes=%llu",
				owner.m_PlacementCycle, gs_trace::id(m_Index), gs_trace::id(heap), base, bytes);
#ifdef CA_SHADER_LIFETIME_PROBES
			m_PhysicalCycle = owner.m_PlacementCycle;
			GS_EVENT("dphysical owner=%llu cycle=%llu block=%llu alloc=%llu heap=%llu base=%llu bytes=%llu",
				gs_trace::id(&owner), owner.m_PlacementCycle, gs_trace::id(m_Index),
				gs_trace::id(p_BlockAllocation.Get()), gs_trace::id(heap), base, bytes);
			GS_EVENT("gphysical heap=%llu base=%llu peak=%llu align=%llu bytes=%llu cycle=%llu",
				gs_trace::id(heap), base, m_MaxSize, resourceAllocationInfo.Alignment, bytes, owner.m_PlacementCycle);
			if (block_probe::tracing)
			{
				m_TracedCycle = owner.m_PlacementCycle;
				printf("[block] pool epoch=%llu group=%u block=%zu capacity=%llu peak=%llu align=%llu memory=%zu base=%llu bytes=%llu\n",
					m_TracedCycle, m_Group.Id(), m_Index, m_Capacity, m_MaxSize, resourceAllocationInfo.Alignment,
					reinterpret_cast<uintptr_t>(heap), base, bytes);
			}
#endif
			if (memory.Enabled())
			{
				m_PhysicalReceipt = d3d12_memory::TrackAllocation(memory, *allocator, *p_BlockAllocation.Get(),
					heapType, gpu_memory::Purpose::Graph, std::nullopt, "d3d12ma-alias-block", 0,
					"shared-physical-block", resourceAllocationInfo.Alignment);
				d3d12_memory::Add(memory, cycle.aliasAllocations, 1);
				d3d12_memory::Add(memory, cycle.aliasBytes, p_BlockAllocation->GetSize());
				d3d12_memory::Add(memory, cycle.aliasVirtualBytes, m_Capacity);
			}

			m_BlockPlacedResources.reserve(m_Resources.size());
			m_BlockPlacedResources.clear();
			// Merge covered ranges within this allocation so a later binding is
			// counted once, even if it overlaps several earlier bindings.
			std::optional<std::map<uint64_t, uint64_t>> boundRanges;
			if (!heap || bytes < resourceAllocationInfo.SizeInBytes || base % resourceAllocationInfo.Alignment ||
				bytes > UINT64_MAX - base || base + bytes > heap->GetDesc().SizeInBytes)
			{
				AllocationDiagnostic("heap-range", m_Resources.front(), E_INVALIDARG, m_Block.Get(), bytes);
				throw std::bad_alloc();
			}
			for (auto& resourceInfo : m_Resources)
			{
				if (resourceInfo.request.cycle != owner.m_PlacementCycle ||
					resourceInfo.m_Offset > m_MaxSize || resourceInfo.m_Size > m_MaxSize - resourceInfo.m_Offset ||
					(base + resourceInfo.m_Offset) % resourceInfo.m_Alignment)
				{
					AllocationDiagnostic("placement-range", resourceInfo, E_INVALIDARG, m_Block.Get(), bytes);
					throw std::bad_alloc();
				}
				auto const begin = base + resourceInfo.m_Offset;
				resourceInfo.placement = { &owner, owner.m_PlacementCycle, heap, base, bytes,
					begin, begin + resourceInfo.m_Size, m_Group.Id(), m_Index };
				ComPtr<ID3D12Resource> resource;
				HRESULT placementResult =
#ifdef CA_SHADER_LIFETIME_PROBES
					(block_probe::bindings == 1 && block_probe::Inject(2)) ? E_OUTOFMEMORY :
					(allocation_probe::fault == 4 && ++allocation_probe::placements == 2 &&
					 allocation_probe::Consume(4)) ? E_OUTOFMEMORY :
#endif
					device->CreatePlacedResource(heap, begin, &resourceInfo.m_Desc,
						resourceInfo.m_InitialState, nullptr, IID_PPV_ARGS(&resource));
				if (FAILED(placementResult))
				{
					AllocationDiagnostic("placement", resourceInfo, placementResult, m_Block.Get(), bytes);
					throw HrException(placementResult);
				}
				IV_EVENT("iv_bind epoch=%llu block=%llu slot=%llu heap=%llu start=%llu size=%llu res=%llu",
					owner.m_PlacementCycle, gs_trace::id(m_Index), gs_trace::id(&resourceInfo - m_Resources.data()),
					gs_trace::id(heap), begin, resourceInfo.m_Size, gs_trace::id(resource.Get()));
#ifdef CA_SHADER_LIFETIME_PROBES
				if (block_probe::tracing)
				{
					++block_probe::bindings;
					auto const& r = resourceInfo.request;
					bool const buffer = resourceInfo.m_Desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER;
					printf("[block] bind epoch=%llu group=%u block=%zu memory=%zu base=%llu offset=%llu size=%llu align=%llu "
						"obj=%zu buffer=%u first=%u last=%u sampled=%u\n",
						r.cycle, m_Group.Id(), m_Index, reinterpret_cast<uintptr_t>(heap), base, resourceInfo.m_Offset,
						resourceInfo.m_Size, resourceInfo.m_Alignment, reinterpret_cast<uintptr_t>(resource.Get()), unsigned(buffer),
						r.batch, r.lastBatch, unsigned(!buffer && (r.usage & UINT(EResourceUsage::eShaderResource))));
				}
				if (allocation_probe::tracing)
				{
					auto actual = resource->GetDesc();
					printf("[alloc-place] id=%llu resource=%p format=%u flags=%u width=%llu height=%u usage=%u\n",
						resourceInfo.request.identity, static_cast<void*>(resource.Get()), UINT(actual.Format), UINT(actual.Flags),
						actual.Width, actual.Height, resourceInfo.request.usage);
				}
#endif
				m_BlockPlacedResources.push_back(resource);
				if (memory.Enabled())
				{
					gpu_memory::Measurement requested;
					if (resourceInfo.m_Desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
						requested = resourceInfo.m_Desc.Width;
					d3d12_memory::Add(memory, cycle.aliasBindings, 1);
					if (requested) d3d12_memory::Add(memory, cycle.aliasRequested, *requested);
					else d3d12_memory::Add(memory, cycle.aliasUnknown, 1);
					try
					{
						auto begin = resourceInfo.m_Offset;
						auto end = begin;
						if (!gpu_memory::Add(end, resourceInfo.m_Size))
						{
							memory.Fail();
							continue;
						}
						if (!boundRanges) boundRanges.emplace();
						auto range = boundRanges->lower_bound(begin);
						if (range != boundRanges->begin() && std::prev(range)->second > begin) --range;
						if (range != boundRanges->end() && range->first < end)
							d3d12_memory::Add(memory, cycle.aliasReusedBindings, 1);
						for (; range != boundRanges->end() && range->first < end; range = boundRanges->erase(range))
						{
							begin = (std::min)(begin, range->first);
							end = (std::max)(end, range->second);
						}
						boundRanges->emplace(begin, end);
						if (!m_BindingReceipts) m_BindingReceipts.emplace();
						const auto alignment = resourceInfo.m_Alignment
							? gpu_memory::Measurement(resourceInfo.m_Alignment) : std::nullopt;
						m_BindingReceipts->emplace_back(memory.Track({ gpu_memory::Purpose::Graph, requested,
							std::nullopt, alignment, "d3d12ma-alias-binding",
							d3d12_memory::Segment(*allocator, heapType), 1, 0, false, false,
							requested ? "shared-alias-binding" : "shared-alias-binding-texture-bytes-unavailable" }));
					}
					catch (...)
					{
						memory.Fail();
					}
				}
			}
		}
	}
}
