	// Included by GPUResourceStates.cpp inside graphics_backend. No command submission
	// or synchronization is performed here. The executor consumes the page keys.
	namespace
	{
		constexpr uint64_t GraphPageBytes = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;

		// Direct-only reads can be combined across different batches. If Compute
		// participates, require exactly the same sequence of consumer batches and
		// queues. A different signature gets its own candidate set, so combining
		// readers cannot move a wait earlier or change its producer.
		using GraphPageKey = std::pair<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>>;

		uint64_t GraphAlignment(GPUBufferDescriptor const& desc, EResourceUsageFlags usage)
		{
			// Structured FirstElement counts elements. A copy uses byte offsets.
			// IA supports word and DWORD indices, and up to DWORD component alignment.
			uint64_t const structured = (usage & EResourceUsage::eShaderResource) ? desc.stride : 1;
			uint64_t const ia = (usage & (EResourceUsage::eVertexInput | EResourceUsage::eIndexInput)) ?
				sizeof(uint32_t) : 1;
			// GetResourceDescFromGPUBufferDescriptor validated structured strides.
			return std::lcm(structured, ia);
		}

		GraphBufferStorage ClassifyGraphBuffer(ResourceUsageRangeData const& life, uint64_t size, GraphPageKey& key)
		{
			if (life.allUsages & EResourceUsage::eShaderUnorderedAccess)
				return GraphBufferStorage::ShaderWrite;
			auto const& first = life.states.front();
			key.first = first.batchID;
			bool asynchronous = false;
			for (auto const& step : life.states)
			{
				auto const& state = step.state;
				if (step.batchID == first.batchID)
				{
					if (!state.isDirectQueueLocal() || state.resourceUsage != EResourceUsage::eCopy ||
						!state.Write() || state.Read())
						return GraphBufferStorage::Initialization;
					continue;
				}
				if (state.Write()) return GraphBufferStorage::Initialization;
				constexpr auto supported = EResourceUsage::eShaderResource |
					EResourceUsage::eVertexInput | EResourceUsage::eIndexInput;
				if (!state.ReadOnly() || !state.resourceUsage || (state.resourceUsage & ~supported) ||
					(!state.isDirectQueueLocal() && !state.isComputeQueueLocal() && !state.isSharedBetweenQueues()))
					return GraphBufferStorage::IncompatibleRead;
				asynchronous |= state.hasComputeQueue();
			}
			if (size > GraphPageBytes) return GraphBufferStorage::TooLarge;
#ifdef CA_SHADER_LIFETIME_PROBES
			static const bool exclusive = [] {
				auto const* mode = std::getenv("CA_GRAPH_BUFFER_EXCLUSIVE");
				return mode && std::strcmp(mode, "1") == 0;
			}();
			if (exclusive) return GraphBufferStorage::ExclusiveControl;
#endif
			if (asynchronous)
				for (auto const& step : life.states)
					if (step.batchID != key.first)
						key.second.emplace_back(step.batchID, static_cast<uint32_t>(step.state.queueTypes));
			return GraphBufferStorage::NoFit;
		}

#ifdef CA_SHADER_LIFETIME_PROBES
		void InjectGraphBufferOverlap(BufferRange& range)
		{
			static std::atomic_bool pending{[] {
				auto const* mode = std::getenv("CA_GRAPH_BUFFER_FAULT");
				return mode && std::strcmp(mode, "overlap") == 0;
			}()};
			if (range.base && pending.exchange(false))
			{
				range.base = 0;
				GS_EVENT("gbfault kind=1");
			}
		}
#endif
	}

	void D3D12GraphLocalResourceManager::PlanBufferPages(
		castl::unordered_map<BufferHandle, ResourceUsageRangeData> const& lifetimes)
	{
		if (logicalBufferCount) throw std::invalid_argument("Duplicate graph buffer plan");
		std::map<GraphPageKey, std::vector<BufferResourceAllocationInfo*>> groups;
		for (auto const& [handle, life] : lifetimes)
		{
			if (!handle.IsIntternal()) continue;
			auto* binding = GetBufferResource(handle);
			if (!binding || life.states.empty() || !life.states.front().batchID)
				throw std::invalid_argument("Missing D3D12 logical buffer or lifetime");
			auto const& desc = binding->resourceDesc;
			// Validate the actual logical shape before converting any page to bytes.
			auto& memory = GetApp()->GetMemoryDiagnostics();
			if (memory.Enabled() && !gpu_memory::Product(desc.count, desc.stride)) memory.Fail();
			auto const bytes = GetResourceDescFromGPUBufferDescriptor(desc, life.allUsages, handle.GetKey().GetHash()).Width;
			++logicalBufferCount;
			binding->first = life.states.front().batchID;
			binding->last = life.states.back().batchID;
			binding->usages = life.allUsages;
			binding->alignment = GraphAlignment(desc, life.allUsages);
			binding->range = BufferRange::Whole(bytes);
			GraphPageKey key;
			binding->storage = ClassifyGraphBuffer(life, bytes, key);
			if (binding->storage == GraphBufferStorage::NoFit)
				groups[std::move(key)].push_back(binding);
		}

		struct Page
		{
			uint64_t width = 0;
			std::vector<BufferResourceAllocationInfo*> members;
		};
		std::vector<Page> pages;
		for (auto& [key, candidates] : groups)
		{
			if (candidates.size() < 2) continue;
			std::stable_sort(candidates.begin(), candidates.end(), [](auto* a, auto* b) {
				return a->range.length == b->range.length ? a->alignment > b->alignment :
					a->range.length > b->range.length;
			});
			// Best fit by remaining capacity, not by size class or stride.
			std::multimap<uint64_t, size_t> free;
			for (auto* binding : candidates)
			{
				auto const bytes = binding->range.length;
				auto const alignment = binding->alignment;
				auto fit = free.lower_bound(bytes);
				uint64_t offset = 0;
				while (fit != free.end())
				{
					auto const end = GraphPageBytes - fit->first;
					auto const padding = (alignment - end % alignment) % alignment;
					if (padding <= fit->first - bytes)
					{
						offset = end + padding;
						break;
					}
					// Equal tails have exactly the same alignment loss.
					fit = free.upper_bound(fit->first);
				}

				auto const index = fit == free.end() ? pages.size() : fit->second;
				if (fit == free.end()) pages.emplace_back();
				else free.erase(fit);
				auto& page = pages[index];
				binding->range.base = offset;
				page.members.push_back(binding);
				page.width = offset + bytes;
				if (page.width < GraphPageBytes)
					free.emplace(GraphPageBytes - page.width, index);
			}
		}

		// Keep singletons on the normal descriptor and lifetime path. The synthetic
		// key is internal and unique even when the caller chose an identical name.
		for (auto const& page : pages)
		{
			if (page.members.size() < 2) continue;
			BufferHandle const owner(CANAME("D3D12.GraphBufferPage"), true);
			auto [it, inserted] = bufferHandleToResource.try_emplace(owner);
			if (!inserted) throw std::invalid_argument("Duplicate D3D12 graph buffer page");
			auto& native = it->second;
			native.resourceDesc = GPUBufferDescriptor::Create(page.width, 1);
			native.storage = GraphBufferStorage::PhysicalPage;
			for (auto* member : page.members)
			{
				member->owner = owner;
				member->storage = GraphBufferStorage::Slice;
			}
		}
	}

	BufferHandle D3D12GraphLocalResourceManager::BufferOwner(BufferHandle const& handle) const
	{
		auto const* info = handle.IsIntternal() ? GetBufferResource(handle) : nullptr;
		return info && info->storage == GraphBufferStorage::Slice ? info->owner : handle;
	}

	BufferRange D3D12GraphLocalResourceManager::InternalRange(BufferHandle const& handle) const
	{
		auto const* info = GetBufferResource(handle);
		if (!handle.IsIntternal() || !info) throw std::invalid_argument("Missing internal D3D12 buffer");
		return info->storage == GraphBufferStorage::Slice ? info->range :
			BufferRange::Whole(CheckedBufferBytes(info->resourceDesc));
	}

	bool D3D12GraphLocalResourceManager::IsBufferPage(BufferHandle const& handle) const
	{
		auto const* info = handle.IsIntternal() ? GetBufferResource(handle) : nullptr;
		return info && info->storage == GraphBufferStorage::PhysicalPage;
	}

	bool D3D12GraphLocalResourceManager::CheckBufferPages() const
	{
		struct Page
		{
			uint64_t width;
			uint32_t first = UINT32_MAX, last = 0;
			EResourceUsageFlags usages = EResourceUsage::eNone;
			std::vector<BufferRange> slices;
		};
		std::unordered_map<ID3D12Resource*, Page> pages;
		size_t checked = 0;
		for (auto const& [handle, info] : bufferHandleToResource)
		{
			if (info.storage == GraphBufferStorage::Unplanned) continue;
			if (!info.gpuResource.IsValid() || !info.pResource ||
				info.pResource != info.gpuResource.GetResource()) return false;
			auto const& actual = info.gpuResource.GetResourceInfo();
			auto const& request = actual.request;
			auto const& placement = actual.placement;
			auto const width = actual.m_Desc.Width;
			if (!placement.heap || !placement.slot || placement.slot != p_AliasedAllocator ||
				!placement.cycle || placement.cycle != request.cycle || placement.begin >= placement.end ||
				width > placement.end - placement.begin) return false;
			auto const& owner = info.storage == GraphBufferStorage::Slice ? info.owner : handle;
			if (request.identity != owner.GetKey().GetHash()) return false;
			if (info.storage == GraphBufferStorage::PhysicalPage)
			{
				if (width > GraphPageBytes || width != CheckedBufferBytes(info.resourceDesc) ||
					width != info.pResource->GetDesc().Width ||
					(actual.m_Desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) return false;
				continue;
			}

			++checked;
			auto const& desc = info.resourceDesc;
			auto const& range = info.range;
			if (range.length != CheckedBufferBytes(desc) || !range.Resolve(width, 0, range.length) ||
				!info.alignment || info.alignment != GraphAlignment(desc, info.usages) || range.base % info.alignment)
				return false;
			if (info.storage == GraphBufferStorage::Slice)
			{
				auto const* physical = GetBufferResource(owner);
				if (!physical || physical->storage != GraphBufferStorage::PhysicalPage ||
					physical->pResource != info.pResource || (info.usages & EResourceUsage::eShaderUnorderedAccess))
					return false;
			}
			else if (range.base || range.length != width || width != info.pResource->GetDesc().Width)
				return false;

			auto& page = pages.try_emplace(info.pResource, Page{width}).first->second;
			page.first = (std::min)(page.first, info.first);
			page.last = (std::max)(page.last, info.last);
			page.usages |= info.usages;
			page.slices.push_back(range);
			GS_EVENT("gbuffer obj=%llu owner=%llu res=%llu base=%llu size=%llu reserved=%llu alignment=%llu "
				"count=%llu stride=%llu width=%llu va=%llu usage=%u reason=%u first=%u last=%u "
				"cycle=%llu heap=%llu begin=%llu end=%llu",
				gs_trace::id(handle.GetKey().GetHash()), gs_trace::id(owner.GetKey().GetHash()), gs_trace::id(info.pResource),
				range.base, range.length, range.reserved, info.alignment, desc.count, desc.stride, width,
				gs_trace::id(info.pResource->GetGPUVirtualAddress()), unsigned(info.usages), unsigned(info.storage),
				info.first, info.last, placement.cycle, gs_trace::id(placement.heap), placement.begin, placement.end);
		}
		if (checked != logicalBufferCount) return false;

		// Grouping by actual native identity also catches accidental sharing between
		// distinct owners, even for read/read pairs and uses in different commands.
		for (auto const& [handle, info] : bufferHandleToResource)
		{
			if (info.storage == GraphBufferStorage::Unplanned || info.storage == GraphBufferStorage::Slice) continue;
			auto const it = pages.find(info.pResource);
			if (it == pages.end()) return false;
			auto& page = it->second;
			auto const& request = info.gpuResource.GetResourceInfo().request;
			if (page.first != request.batch || page.last != request.lastBatch ||
				uint32_t(page.usages) != request.usage) return false;
			if (info.storage == GraphBufferStorage::PhysicalPage)
			{
				if (page.slices.size() < 2) return false;
				std::sort(page.slices.begin(), page.slices.end(), [](auto const& a, auto const& b) { return a.base < b.base; });
				uint64_t end = 0;
				for (auto const& slice : page.slices)
				{
					if (slice.base < end) return false;
					end = slice.base + slice.reserved;
				}
				if (page.slices.front().base || end != page.width) return false;
			}
			else if (page.slices.size() != 1) return false;
			pages.erase(it);
		}
		return pages.empty();
	}
