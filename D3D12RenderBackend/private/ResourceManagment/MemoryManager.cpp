#include "MemoryManager.h"
#include <cstring>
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
		m_UploadPages.clear();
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
		return ReserveUpload(bytes, payload.value_or(bytes), true).resource;
	}

	LinearMemoryManager::UploadRange LinearMemoryManager::ReserveUpload(uint64_t bytes, uint64_t payload, bool exclusive)
	{
		if (!bytes) ThrowIfFailed(E_INVALIDARG);
		auto& memory = GetApp()->GetMemoryDiagnostics();
		auto mutation = memory.Mutate();
		// CopyBufferRegion addresses byte ranges. An exclusive footprint or
		// constant consumes a whole page and cannot accept a later slice.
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
		uint64_t const offset = (firstUse || temporary) ? 0 : m_Ends[page];
		if (temporary || createdPage)
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			if (!exclusive && uploadFault.Consume(1)) ThrowIfFailed(E_OUTOFMEMORY);
#endif
			auto& pool = temporary ? m_Allocations : m_UploadPages;
			pool.push_back(CreateUpload(CD3DX12_RESOURCE_DESC::Buffer(temporary ? bytes : PageBytes)));
		}
		auto& allocation = temporary ? m_Allocations.back() : m_UploadPages[page];
		auto* resource = allocation ? allocation->GetResource() : nullptr;
		if (!resource) ThrowIfFailed(E_FAIL);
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
				d3d12_memory::Add(memory, m_MemoryCycle.temporaryBytes, allocation->GetSize());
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
			if (temporary || createdPage)
			{
				try
				{
					auto& receipts = temporary ? m_TemporaryReceipts : m_PageReceipts;
					if (!receipts) receipts.emplace();
					receipts->emplace_back(d3d12_memory::TrackAllocation(memory, *m_Allocator.Get(), *allocation.Get(),
						D3D12_HEAP_TYPE_UPLOAD, gpu_memory::Purpose::Upload, temporary ? bytes : PageBytes,
						temporary ? "d3d12ma-slot-upload-temporary" : "d3d12ma-slot-upload-page"));
				}
				catch (...)
				{
					memory.Fail();
				}
			}
		}
		return {resource, offset, bytes};
	}

	LinearMemoryManager::UploadRange LinearMemoryManager::StageBufferUpload(void const* source, uint64_t bytes)
	{
		if (!source || bytes > SIZE_MAX) ThrowIfFailed(E_INVALIDARG);
		auto const range = ReserveUpload(bytes, bytes, false);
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
		m_Allocations.clear();
		if (m_TemporaryReceipts) m_TemporaryReceipts->clear();
		m_MemoryCycle = {};
	}

	void AliasedGPUResource::FreeVirtualMemmories()
	{
		p_OwningBlock->FreeAllocation(m_Allocation);
	}

	ResourceInfo const& AliasedGPUResource::GetResourceInfo() const
	{
		return p_OwningAllocator->GetResourceInfo(m_HeapType, m_BlockID, m_ResourceID);
	}

	ID3D12Resource* AliasedGPUResource::GetResource() const
	{
		return p_OwningAllocator->GetResource(m_HeapType, m_BlockID, m_ResourceID);
	}

	AliasedMemoryAllocator::AliasedMemoryAllocator(RenderBackend_D3D12* app, ComPtr<D3D12MA::Allocator> allocator, uint64_t virtualBlockSize)
		: D3D12SubobjectBase(app), m_Allocator(allocator), m_VirtualBlockSize(virtualBlockSize)
	{
	}

	AliasedMemoryAllocator::AliasedMemoryAllocator(RenderBackend_D3D12* app, uint64_t virtualBlockSize)
		: D3D12SubobjectBase(app), m_Allocator(app->GetMemoryManager().GetAllocator()), m_VirtualBlockSize(virtualBlockSize)
	{
	}

	static bool ValidRequirement(UINT64 size, UINT64 alignment)
	{
		return size && alignment && !(alignment & (alignment - 1)) &&
			size != UINT64_MAX && size <= UINT64_MAX - (alignment - 1);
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
	extern "C" __declspec(dllexport) void GraphAllocationFault(unsigned fault)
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
				throw std::runtime_error("D3D12 allocation classification mismatch");
			printf("[alloc-values] checked=1\n");
		}
	}
#endif

	AliasedGPUResource AliasedMemoryAllocator::AllocateGPUResource(D3D12_RESOURCE_DESC const& resourceDesc,
		D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_STATES initialState, GraphRequest request)
	{
		AliasedGPUResource result{};
		result.m_HeapType = heapType;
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
		auto& blocks = m_Blocks[heapType];
		for (uint32_t i = 0; i < blocks.size(); ++i)
		{
			if (!blocks[i].TryAllocateGPUResource(info, result)) continue;
			result.m_BlockID = i;
			result.p_OwningAllocator = this;
			return result;
		}
		try
		{
			blocks.emplace_back(m_VirtualBlockSize);
		}
		catch (HrException const& e)
		{
			AllocationDiagnostic("virtual-create", info, e.Error());
			throw;
		}
		if (!blocks.back().TryAllocateGPUResource(info, result))
		{
			AllocationDiagnostic("virtual", info, E_OUTOFMEMORY, blocks.back().m_Block, m_VirtualBlockSize);
			throw std::bad_alloc();
		}
		result.m_BlockID = static_cast<uint32_t>(blocks.size() - 1);
		result.p_OwningAllocator = this;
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
		for (auto& pair : m_Blocks)
		{
			D3D12MA::Statistics heapStats;
			for (VirtualBlock& block : pair.second)
			{
				if (block.m_MaxSize == 0)
					continue;
				castl::cout << "block Bytes:" << block.m_MaxSize << castl::endl;
				int id = 0;
				for (auto& resourceInfo : block.m_Resources)
				{
					castl::cout << "resource" << id << " offset:" << resourceInfo.m_Offset << ";resource size:" << resourceInfo.m_Size << castl::endl;
					++id;
				}
			}
		}
	}

	void AliasedMemoryAllocator::CommitAllocations()
	{
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		for (auto& pair : m_Blocks)
		{
			for (VirtualBlock& block : pair.second)
			{
				block.CommitBlock(pair.first, *this);
			}
		}
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	void AliasedMemoryAllocator::ReservePlacementRegion(std::vector<PlacementCandidate> const& candidates, uint64_t bytes)
	{
		if (candidates.empty()) return;
		auto const& first = *candidates.front().resource;
		if (first.p_OwningAllocator != this)
			throw std::runtime_error("Invalid placement region owner");
		auto& block = m_Blocks.at(first.m_HeapType)[first.m_BlockID];
		if (block.p_BlockAllocation || !bytes || !block.m_MaxAlignment ||
			block.m_MaxSize > UINT64_MAX - (block.m_MaxAlignment - 1))
			throw std::runtime_error("Invalid placement region");
		auto const base = castl::alignto<uint64_t>(block.m_MaxSize, block.m_MaxAlignment);
		if (base > m_VirtualBlockSize || bytes > m_VirtualBlockSize - base)
			throw std::runtime_error("Placement region exceeds block capacity");

		for (size_t i = 0; i < candidates.size(); ++i)
		{
			auto const& candidate = candidates[i];
			auto const& resource = *candidate.resource;
			if (resource.p_OwningAllocator != this || resource.m_HeapType != first.m_HeapType ||
				resource.m_BlockID != first.m_BlockID || resource.m_ResourceID >= block.m_Resources.size())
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
		++m_PlacementCycle;
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		for (auto& pair : m_Blocks)
		{
			for (VirtualBlock& block : pair.second)
			{
				block.Reset();
			}
		}
		m_MemoryCycle = {};
	}

	void AliasedMemoryAllocator::Release()
	{
		auto mutation = GetApp()->GetMemoryDiagnostics().Mutate();
		for (auto& pair : m_Blocks)
		{
			for (VirtualBlock& block : pair.second)
			{
				block.Release();
			}
			pair.second.clear();
		}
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

	ResourceInfo const& AliasedMemoryAllocator::GetResourceInfo(D3D12_HEAP_TYPE, uint32_t virtualBlockID, uint32_t resourceID) const
	{
		return m_Blocks.find(D3D12_HEAP_TYPE_DEFAULT)->second[virtualBlockID].m_Resources[resourceID];
	}

	ID3D12Resource* AliasedMemoryAllocator::GetResource(D3D12_HEAP_TYPE, uint32_t virtualBlockID, uint32_t resourceID) const
	{
		return m_Blocks.find(D3D12_HEAP_TYPE_DEFAULT)->second[virtualBlockID].m_BlockPlacedResources[resourceID].Get();
	}

	AliasedMemoryAllocator::VirtualBlock::VirtualBlock(uint64_t virtualBlockSize) : m_MaxAlignment(0), m_MaxSize(0)
	{
		D3D12MA::VIRTUAL_BLOCK_DESC blockDesc = {};
		blockDesc.Size = virtualBlockSize;
		ThrowIfFailed(CreateVirtualBlock(&blockDesc, &m_Block));
	}

	void AliasedMemoryAllocator::VirtualBlock::FreeMemory()
	{
		m_BlockPlacedResources.clear();
		if (m_BindingReceipts) m_BindingReceipts->clear();
		if (p_BlockAllocation != nullptr)
		{
			p_BlockAllocation->Release();
			p_BlockAllocation = nullptr;
		}
		m_PhysicalReceipt.Reset();
	}

	void AliasedMemoryAllocator::VirtualBlock::Reset()
	{
		FreeMemory();
		m_Resources.clear();
		// A retry or a later graph must not commit unused historical blocks.
		m_MaxSize = 0;
		m_MaxAlignment = 0;
		m_Block->Clear();
	}

	void AliasedMemoryAllocator::VirtualBlock::Release()
	{
		Reset();
		m_Block->Release();
	}

	bool AliasedMemoryAllocator::VirtualBlock::TryAllocateGPUResource(ResourceInfo const& info, AliasedGPUResource& result)
	{
		D3D12MA::VIRTUAL_ALLOCATION_DESC desc{};
		desc.Size = info.m_Size;
		desc.Alignment = info.m_Alignment;
		ResourceInfo placed = info;
#ifdef CA_SHADER_LIFETIME_PROBES
		if (allocation_probe::Consume(2))
		{
			AllocationDiagnostic("virtual", info, E_OUTOFMEMORY, m_Block);
			throw std::bad_alloc();
		}
#endif
		auto hr = m_Block->Allocate(&desc, &placed.m_Allocation, &placed.m_Offset);
		if (hr == E_OUTOFMEMORY) return false;
		if (FAILED(hr))
		{
			AllocationDiagnostic("virtual", info, hr, m_Block);
			throw HrException(hr);
		}
		m_MaxAlignment = std::max(m_MaxAlignment, desc.Alignment);
		m_MaxSize = std::max(m_MaxSize, placed.m_Offset + desc.Size);
		m_Resources.push_back(placed);
		result.m_Allocation = placed.m_Allocation;
		result.p_OwningBlock = m_Block;
		result.m_ResourceID = m_Resources.size() - 1;
		return true;
	}

	void AliasedMemoryAllocator::VirtualBlock::CommitBlock(D3D12_HEAP_TYPE heapType, AliasedMemoryAllocator& owner)
	{
		if (m_MaxSize > 0)
		{
			auto* allocator = owner.m_Allocator.Get();
			auto device = owner.GetDevice();
			auto& memory = owner.GetApp()->GetMemoryDiagnostics();
			auto& cycle = owner.m_MemoryCycle;
			D3D12MA::ALLOCATION_DESC
				allocationDesc = {};
			allocationDesc.HeapType = heapType;
			allocationDesc.Flags = D3D12MA::ALLOCATION_FLAG_CAN_ALIAS;
			allocationDesc.ExtraHeapFlags = D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES;
			D3D12_RESOURCE_ALLOCATION_INFO resourceAllocationInfo = {};
			resourceAllocationInfo.Alignment = m_MaxAlignment;
			resourceAllocationInfo.SizeInBytes = castl::alignto<UINT64>(m_MaxSize, 64 * 1024);
			HRESULT allocationResult =
#ifdef CA_SHADER_LIFETIME_PROBES
				allocation_probe::Consume(3) ? E_OUTOFMEMORY :
#endif
				allocator->AllocateMemory(&allocationDesc, &resourceAllocationInfo, &p_BlockAllocation);
			if (FAILED(allocationResult))
			{
				AllocationDiagnostic("physical", m_Resources.front(), allocationResult, m_Block, resourceAllocationInfo.SizeInBytes);
				throw HrException(allocationResult);
			}
			if (memory.Enabled())
			{
				m_PhysicalReceipt = d3d12_memory::TrackAllocation(memory, *allocator, *p_BlockAllocation,
					heapType, gpu_memory::Purpose::Graph, std::nullopt, "d3d12ma-alias-block", 0,
					"shared-physical-block", resourceAllocationInfo.Alignment);
				d3d12_memory::Add(memory, cycle.aliasAllocations, 1);
				d3d12_memory::Add(memory, cycle.aliasBytes, p_BlockAllocation->GetSize());
				d3d12_memory::Add(memory, cycle.aliasVirtualBytes, owner.m_VirtualBlockSize);
			}

			//CA_LOG("Block Offset:{}", p_BlockAllocation->GetOffset());
			//D3D12_HEAP_DESC heapDesc = {};
			//heapDesc.SizeInBytes = m_MaxSize; // 1MB 堆
			//heapDesc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
			//heapDesc.Alignment = m_MaxAlignment;
			//heapDesc.Flags = D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES;
			//ThrowIfFailed(device->CreateHeap(&heapDesc, IID_PPV_ARGS(&m_Heap)));
			//castl::wstring_convert<castl::codecvt_utf8<wchar_t>> converter;
			//castl::string str = cacore::format("AliasedResourceHeap[{}]", 0);
			//m_Heap->SetName(converter.from_bytes(str.data()).c_str());

			m_BlockPlacedResources.reserve(m_Resources.size());
			m_BlockPlacedResources.clear();
			// Merge covered ranges within this allocation so a later binding is
			// counted once, even if it overlaps several earlier bindings.
			std::optional<std::map<uint64_t, uint64_t>> boundRanges;
			auto* heap = p_BlockAllocation->GetHeap();
			auto const base = p_BlockAllocation->GetOffset();
			auto const bytes = p_BlockAllocation->GetSize();
			if (!heap || bytes > UINT64_MAX - base || base + bytes > heap->GetDesc().SizeInBytes)
			{
				AllocationDiagnostic("heap-range", m_Resources.front(), E_INVALIDARG, m_Block, bytes);
				throw std::bad_alloc();
			}
			for (auto& resourceInfo : m_Resources)
			{
				if (resourceInfo.m_Offset > bytes || resourceInfo.m_Size > bytes - resourceInfo.m_Offset ||
					(base + resourceInfo.m_Offset) % resourceInfo.m_Alignment)
				{
					AllocationDiagnostic("placement-range", resourceInfo, E_INVALIDARG, m_Block, bytes);
					throw std::bad_alloc();
				}
				auto const begin = base + resourceInfo.m_Offset;
				resourceInfo.placement = { &owner, owner.m_PlacementCycle, heap, base, bytes,
					begin, begin + resourceInfo.m_Size };
				ComPtr<ID3D12Resource> resource;
				HRESULT placementResult =
#ifdef CA_SHADER_LIFETIME_PROBES
					(allocation_probe::fault == 4 && ++allocation_probe::placements == 2 &&
					 allocation_probe::Consume(4)) ? E_OUTOFMEMORY :
#endif
					device->CreatePlacedResource(heap, begin, &resourceInfo.m_Desc,
						resourceInfo.m_InitialState, nullptr, IID_PPV_ARGS(&resource));
				if (FAILED(placementResult))
				{
					AllocationDiagnostic("placement", resourceInfo, placementResult, m_Block, bytes);
					throw HrException(placementResult);
				}
#ifdef CA_SHADER_LIFETIME_PROBES
				if (allocation_probe::tracing)
				{
					auto actual = resource->GetDesc();
					printf("[alloc-place] id=%llu resource=%p format=%u flags=%u width=%llu height=%u usage=%u\n",
						resourceInfo.request.identity, static_cast<void*>(resource.Get()), UINT(actual.Format), UINT(actual.Flags),
						actual.Width, actual.Height, resourceInfo.request.usage);
				}
#endif
				//CA_LOG("Resource Offset:[{}];Size:[{}];Width:[{}];Virtual Address[{}]"
				//	, p_BlockAllocation->GetOffset() + resourceInfo.m_Offset
				//	, resourceInfo.m_Size, resourceInfo.m_Desc.Width, resource->GetGPUVirtualAddress());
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
