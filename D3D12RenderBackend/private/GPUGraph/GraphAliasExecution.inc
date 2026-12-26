// Included by the graph executor. All edges refer to the current slot only.
namespace graph_alias
{
	// One physical history per page. Walk actual accesses once so a late
	// reader of any slice delays reuse on both queues, including on retry.
	static void AppendConstantUses(std::vector<Use>& uses, GPUConstantBufferManager const& constants,
		castl::vector<GPUExecutionBatch> const& batches, auto const& resolve)
	{
		auto const firstPage = uses.size();
		for (auto const& page : constants.Pages())
		{
			auto const [placement, resource] = resolve(page.handle);
			Use use{ placement, resource, Kind::Constant, page.first, page.acquire };
			use.identity = page.handle.GetKey().GetHash();
			use.Touch(page.first, page.acquire);
			uses.push_back(use);
		}
		if (firstPage == uses.size()) return;
		for (uint32_t batch = 0; batch < batches.size(); ++batch)
			for (auto const& [source, queues] : batches[batch].batchRWStates.cBufferUsageStates)
				uses[firstPage + constants.GetSlice(source).page].Touch(batch, queues);
	}

	static bool HasPackedBuffer(std::vector<Use> const& uses)
	{
		return std::any_of(uses.begin(), uses.end(), [](Use const& u) { return u.sharedBuffer; });
	}

	static bool NeedsPageIsolation(bool packed, Use const& old, Use const& next)
	{
		// Packing changes which holes are available even to unrelated resources.
		// Avoid adding a queue dependency anywhere in the changed layout.
		if (!packed) return false;
		return next.acquire == EGPUQueueType::eCompute ? old.direct != 0 : old.compute != 0;
	}

	static void Order(std::vector<Use> const& uses, std::vector<Edge> const& edges,
		castl::vector<GPUExecutionBatch>& batches)
	{
		for (auto const& edge : edges)
		{
			auto const& old = uses[edge.before];
			auto const& next = uses[edge.after];
			auto& consumer = batches[next.first];
			bool const compute = next.acquire == EGPUQueueType::eCompute;
			uint32_t const producer = compute ? old.direct : old.compute;
			if (producer)
			{
				auto const queue = compute ? EGPUQueueType::eDirect : EGPUQueueType::eCompute;
				batches[producer].releaseBarriersEmitFenceQueues |= queue;
				auto& waits = compute ? consumer.computeWaitingDirectBatches : consumer.directWaitingComputeBatches;
				waits.insert(producer);
			}
			if (compute ? old.compute : old.direct)
			{
				// Do not combine a texture activation with writes to its former
				// owner. Separate ExecuteCommandLists also completes prior reads.
				if (old.kind == Kind::Texture || next.kind == Kind::Texture)
					consumer.aliasBoundary = true;
				else
					(compute ? consumer.computeHandoff : consumer.directHandoff).AddGlobalBarrier();
			}
		}
	}

	// The uploader copies subresource zero from a tightly packed CPU source.
	// It does not initialize a second plane (notably D32S8 stencil).
	enum class UploadCoverage { Invalid, Partial, Complete };
	static UploadCoverage CheckUpload(GPUTextureDescriptor const& desc, GPUDataTransfers::DataReference const& data,
		size_t copiedBytes)
	{
		if (data.dstOffset || desc.samples != EMultiSampleCount::e1) return UploadCoverage::Invalid;
		if (data.copied ? (data.dataIndex > copiedBytes || data.dataSize > copiedBytes - data.dataIndex)
						: data.pData == nullptr) return UploadCoverage::Invalid;
		size_t row = 0, slice = 0;
		if (FAILED(DirectX::ComputePitch(ETextureFormatToDXGIFotmat(desc.format), desc.width,
			desc.height, row, slice, DirectX::CP_FLAGS_NONE)) || !slice ||
			data.dataSize / slice < (desc.textureType == ETextureType::e3D ? desc.layers : 1u))
			return UploadCoverage::Invalid;
		return desc.textureType == ETextureType::e2D && desc.layers == 1 && desc.mipLevels == 1 &&
			!FormatHasStencil(desc.format) ? UploadCoverage::Complete : UploadCoverage::Partial;
	}

	// Attachment access bits alone cannot distinguish Load from Clear.
	static bool AttachmentsValid(GPUGraph const& graph, castl::vector<GPUExecutionBatch> const& batches)
	{
		castl::unordered_map<ImageHandle, bool> stored;
		for (auto const& batch : batches)
		{
			for (auto id : batch.transferPassRefs)
				for (auto const& entry : graph.GetDataTransfers()[id].m_ImageDataUploads)
					if (entry.first.IsIntternal())
					{
						auto desc = GetDescriptor(graph, entry.first);
						auto const coverage = CheckUpload(desc, entry.second, graph.GetUploadDataHolder().m_Data.size());
						if (coverage == UploadCoverage::Invalid) return false;
						if (coverage == UploadCoverage::Complete) stored[entry.first] = true;
					}
			for (auto id : batch.rasterPassRefs)
			{
				auto const& pass = graph.GetRenderPasses()[id];
				for (uint32_t i = 0; i < pass.GetAttachments().size(); ++i)
				{
					auto const& image = pass.GetAttachments()[i];
					if (!image.IsIntternal()) continue;
					auto const& config = pass.GetAttachmentConfig(i);
					auto& valid = stored[image];
					if (config.loadOp == EAttachmentLoadOp::eLoad && !valid) return false;
					// Draws need not cover any pixels. A discarded attachment has no
					// defined contents for a later Load, even when the pass stores it.
					valid = config.storeOp == EAttachmentStoreOp::eStore &&
						config.loadOp != EAttachmentLoadOp::eDontCare;
				}
			}
		}
		return true;
	}

	static bool Prepare(GPUGraph const& graph, D3D12GraphLocalResourceManager& manager,
		GPUConstantBufferManager& constants, castl::vector<GPUExecutionBatch>& batches,
		castl::unordered_map<ImageHandle, ResourceUsageRangeData> const& images,
		castl::unordered_map<BufferHandle, ResourceUsageRangeData> const& buffers,
		castl::unordered_map<D3D12ConstantSource const*, CBufferUsageData> const& cbuffers)
	{
		if (!AttachmentsValid(graph, batches)) return false;
		constants.Plan(cbuffers);
		bool reuse = true;
#ifdef CA_SHADER_LIFETIME_PROBES
		if (alias_probe::Mode("independent")) reuse = false;
#endif
		for (;;)
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			if (!reuse && alias_probe::Mode("allocation"))
			{
				printf("[alias] allocation attempt=2 bad_alloc=1\n");
				throw std::bad_alloc();
			}
#endif
			manager.AllocateAliasedResources(static_cast<uint32_t>(batches.size()), images, buffers, constants, reuse);
#ifdef CA_SHADER_LIFETIME_PROBES
			if (!reuse && alias_probe::Mode("commitFailure"))
			{
				printf("[alias] allocation attempt=2 bad_alloc=1 virtualComplete=1\n");
				throw std::bad_alloc();
			}
#endif
			manager.CommitAliasedResources();
			std::vector<Use> uses;
			auto append = [&](GraphPlacement const& p, ID3D12Resource* resource, Kind kind,
				ResourceUsageRangeData const& life) -> Use& {
				auto const& first = life.states.front();
				Use use{p, resource, kind, first.batchID, AcquisitionQueue(first.state.queueTypes)};
				for (auto const& state : life.states) use.Touch(state.batchID, state.state.queueTypes);
				uses.push_back(use);
				return uses.back();
			};
			for (auto const& [image, life] : images)
			{
				if (!image.IsIntternal()) continue;
				auto& use = append(manager.Placement(image), manager.GetImageD3D12Resource(image), Kind::Texture, life);
				use.identity = image.GetKey().GetHash();
				auto desc = GetDescriptor(graph, image);
				use.supported = desc.textureType == ETextureType::e2D && desc.layers == 1 &&
					desc.mipLevels == 1 && !FormatHasStencil(desc.format);
				if (life.states.front().state.ReadOnly()) return false;
			}
			for (auto const& [buffer, life] : buffers)
			{
				if (!buffer.IsIntternal()) continue;
				auto& use = append(manager.Placement(buffer), manager.GetBufferD3D12Resource(buffer), Kind::Buffer, life);
				use.identity = buffer.GetKey().GetHash();
				use.sharedBuffer = manager.IsBufferPage(buffer);
				if (life.states.front().state.ReadOnly()) return false;
			}
			AppendConstantUses(uses, constants, batches, [&](BufferHandle const& handle) {
				return std::pair{manager.Placement(handle), manager.GetBufferD3D12Resource(handle)};
			});

			std::vector<Edge> edges;
			bool safe = Build(uses, edges);
			if (safe && reuse)
			{
				bool const packed = HasPackedBuffer(uses);
				std::unordered_set<uint64_t> conflicts;
				for (auto const& e : edges)
				{
					auto const& old = uses[e.before];
					auto const& next = uses[e.after];
					if (!NeedsPageIsolation(packed, old, next)) continue;
					if (manager.AliasPinned(old.identity)) return false;
					GS_EVENT("gpin obj=%llu next=%llu", gs_trace::id(old.identity), gs_trace::id(next.identity));
					conflicts.insert(old.identity);
				}
				if (!conflicts.empty())
				{
					for (auto id : conflicts) manager.PinAlias(id);
					// Replan before Order writes any barriers or waits. Each retry
					// excludes at least one more predecessor from virtual recycling.
					manager.DiscardUnboundPlacements();
					continue;
				}
			}
#ifdef CA_SHADER_LIFETIME_PROBES
			if (reuse && safe && !edges.empty() && (alias_probe::Mode("fallback") || alias_probe::Mode("allocation") ||
				alias_probe::Mode("commitFailure")))
				safe = false;
			alias_probe::Plan(uses, edges, reuse, safe);
#endif
			if (safe && (reuse || edges.empty()))
			{
				Order(uses, edges, batches);
				return true;
			}
			if (!reuse) return false;
			// No views, descriptors or command lists exist yet. Retry once with
			// every virtual allocation reserved for the entire graph.
			manager.DiscardUnboundPlacements();
			reuse = false;
		}
	}
}
