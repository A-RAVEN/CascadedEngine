// Included by the graph executor. All edges refer to the current slot only.
namespace graph_alias
{
	static EGPUQueueType AcquisitionQueue(EGPUQueueTypeFlags queues)
	{
		return queues == EGPUQueueType::eCompute ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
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

	// Attachment access bits alone cannot distinguish Load from Clear.
	static bool AttachmentsValid(GPUGraph const& graph, castl::vector<GPUExecutionBatch> const& batches)
	{
		castl::unordered_map<ImageHandle, bool> stored;
		for (auto const& batch : batches)
		{
			for (auto id : batch.transferPassRefs)
				for (auto const& entry : graph.GetDataTransfers()[id].m_ImageDataUploads)
					if (entry.first.IsIntternal()) stored[entry.first] = true;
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
					valid = config.storeOp == EAttachmentStoreOp::eStore;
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
			manager.AllocateAliasedResources(static_cast<uint32_t>(batches.size()), images, buffers, cbuffers, constants, reuse);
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
				auto desc = GetDescriptor(graph, image);
				use.supported = desc.layers == 1 && desc.mipLevels == 1;
				if (life.states.front().state.ReadOnly()) return false;
			}
			for (auto const& [buffer, life] : buffers)
			{
				if (!buffer.IsIntternal()) continue;
				append(manager.Placement(buffer), manager.GetBufferD3D12Resource(buffer), Kind::Buffer, life);
				if (life.states.front().state.ReadOnly()) return false;
			}
			for (auto const& [source, life] : cbuffers)
			{
				auto const handle = constants.GetConstantBufferHandle(source);
				Use use{manager.Placement(handle), manager.GetBufferD3D12Resource(handle), Kind::Constant,
					life.lifeTime.head(), AcquisitionQueue(life.queueTypes)};
				use.Touch(use.first, use.acquire);
				for (auto i = use.first; i <= life.lifeTime.end(); ++i)
				{
					auto const& readers = batches[i].batchRWStates.cBufferUsageStates;
					auto it = readers.find(source);
					if (it != readers.end()) use.Touch(i, it->second);
				}
				uses.push_back(use);
			}

			std::vector<Edge> edges;
			bool safe = Build(uses, edges);
#ifdef CA_SHADER_LIFETIME_PROBES
			if (reuse && safe && !edges.empty() && (alias_probe::Mode("fallback") || alias_probe::Mode("allocation")))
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
