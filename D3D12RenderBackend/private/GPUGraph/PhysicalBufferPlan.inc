// Included by GPUGraphExecutor.cpp. The map lives only through compilation.
// A logical handle remains the binding owner even if another slice supplies the sync key.
namespace physical_buffer
{
	struct Location
	{
		uintptr_t native = 0, heap = 0;
		uint64_t begin = 0, end = 0;
	};

	static Location Locate(ID3D12Resource* native, GraphPlacement const& placement)
	{
		return { reinterpret_cast<uintptr_t>(native), reinterpret_cast<uintptr_t>(placement.heap),
			placement.begin, placement.end };
	}

	static bool Compatible(Location a, bool writesA, Location b, bool writesB)
	{
		if (a.native == b.native) return !writesA && !writesB;
		return !a.heap || a.heap != b.heap || a.end <= b.begin || b.end <= a.begin;
	}

	static bool Current(uint64_t generation, uint64_t expected) { return generation && generation == expected; }

	struct Binding
	{
		BufferHandle handle;
		ResourceState state;
		uint32_t slot;
		uint32_t index;
		Location location{};
	};

	struct Command
	{
		CommandPosition position;
		std::vector<Binding> bindings;

		void Shader(GPUResourceBindingInstance const& instance, EShaderTypeFlags mask, EGPUQueueType queue)
		{
			for (auto const& element : instance.GetBindingInfo().bufferBindings)
			{
				auto const& info = element.bindingInfo;
				auto stages = element.usingStages & mask;
				ResourceState state{ info.accessType, stages, element.resourceUsages, queue, false };
				if (state.NotUsed()) continue;
				Expand(element, state);
			}
		}

		void Expand(GPUResourceBindingInstance::BufferBindingElement const& element, ResourceState const& state)
		{
			for (uint32_t i = 0; i < element.bindings.size(); ++i)
			{
				uint32_t const index = element.offset + i;
				bindings.push_back({element.bindings[i], state, element.bindingInfo.descTableID + index, index});
			}
		}

		bool Validate(bool report = true) const
		{
			for (size_t i = 0; i < bindings.size(); ++i)
			{
				auto const& a = bindings[i];
				if (!a.location.native) continue;
				for (size_t j = i + 1; j < bindings.size(); ++j)
				{
					auto const& b = bindings[j];
					if (!b.location.native || Compatible(a.location, a.state.Write(), b.location, b.state.Write())) continue;
					if (!report) return false;
					CA_LOG_ERR("D3D12 {} pass {} command {} conflicting Buffer slots {}[{}] usage {} write {} and {}[{}] usage {} write {}",
						position.stage == Stage::eComputePass ? "Dispatch" : "Draw", position.pass, position.command,
						a.slot, a.index, unsigned(a.state.resourceUsage), a.state.Write(),
						b.slot, b.index, unsigned(b.state.resourceUsage), b.state.Write());
					GS_EVENT("physical_conflict pass=%u command=%u left=%u right=%u write_a=%u write_b=%u",
						position.pass, position.command, a.slot, b.slot, unsigned(a.state.Write()), unsigned(b.state.Write()));
					return false;
				}
			}
			return true;
		}
	};

	// Scheduling is already fixed by logical dependencies. Project only the
	// participating records onto physical keys, leaving all other histories intact.
	static void ProjectPages(GPUGraph const& graph, D3D12GraphLocalResourceManager const& resources,
		castl::vector<GPUExecutionBatch>& batches,
		castl::unordered_map<BufferHandle, ResourceUsageRangeData>& lifetimes)
	{
		std::vector<BufferHandle> members;
		for (auto const& [handle, life] : lifetimes)
			if (handle.IsIntternal() && resources.BufferOwner(handle) != handle)
				members.push_back(handle);
		if (members.empty()) return;
		for (auto const& handle : members)
		{
			auto const owner = resources.BufferOwner(handle);
			auto const& life = lifetimes.at(handle);
			for (auto const& step : life.states)
			{
				auto& pass = batches[step.batchID].batchRWStates;
				pass.bufferRWStates.erase(handle);
				pass.orderedBuffers.erase(handle);
				if (!step.state.ReadOnly()) continue;
				if (step.batchID == life.lifeTime.head())
					throw std::invalid_argument("Concurrent page initialization and read");
				pass.AddBufferUse(owner, step.state, {});
			}
			lifetimes.erase(handle);
		}
		using Access = ShaderCompilerSlang::EShaderResourceAccess;
		ResourceState upload{Access::eWriteOnly, EShaderTypeMask::eNone, EResourceUsage::eCopy, EGPUQueueType::eDirect, false};
		for (uint32_t i = 0; i < batches.size(); ++i)
		{
			auto& pass = batches[i].batchRWStates;
			castl::unordered_set<BufferHandle> written;
			for (uint32_t id : batches[i].transferPassRefs)
			{
				uint32_t ordinal = 0;
				for (auto const& item : graph.GetDataTransfers()[id].m_BufferDataUploads)
				{
					auto const pos = CommandPosition{Stage::eTransferPass, id, ordinal++};
					auto const& target = item.first;
					if (!target.IsIntternal()) continue;
					auto const owner = resources.BufferOwner(target);
					if (owner == target) continue;
					// Distinct slices are disjoint. A repeated write of the same
					// logical buffer retains its command boundary, even for A/B/A.
					bool const first = written.insert(target).second;
					if (!first || !pass.bufferRWStates.count(owner))
						pass.AddBufferUse(owner, upload, pos);
				}
			}
			for (auto const& [key, state] : pass.bufferRWStates)
			{
				if (!key.IsIntternal() || !resources.IsBufferPage(key)) continue;
				auto& physical = lifetimes[key];
				auto const it = pass.orderedBuffers.find(key);
				if (it == pass.orderedBuffers.end()) physical.Expand(i, state);
				else for (auto const& step : it->second) physical.Expand(i, step.state);
			}
		}
	}

	// Validate CPU-known input fetches against the logical view, before moving
	// the layout into the PSO. Indexed vertex IDs are GPU data; their hardware
	// fetch bounds are provided by the sliced VBV, never the parent page.
	static bool ValidateInputAssembly(GPUGraph const& graph, D3D12GraphLocalResourceManager const& resources,
		castl::vector<RenderPassGPUData> const& draws)
	{
		for (uint32_t p = 0; p < draws.size(); ++p)
		{
			auto const& batches = graph.GetRenderPasses()[p].GetDrawCallBatches();
			for (size_t b = 0; b < batches.size(); ++b)
			{
				auto const& batch = draws[p].drawcallBatchs[b];
				for (size_t i = 0; i < batch.drawcalls.size(); ++i)
				{
					auto const& draw = batches[b].m_DrawCalls[i];
					auto const& args = draw.GetDrawInfo();
					if (args.drawIndexed)
					{
						auto const& ib = draw.GetIndexBuffer();
						auto const width = BoundRange(resources, ib.indexBufferHandle,
							resources.GetBufferD3D12Resource(ib.indexBufferHandle)).length;
						auto const stride = ib.indexBufferType == EIndexBufferType::e16 ? 2u : 4u;
						auto const start = ib.indexBufferOffset;
						if (start % stride || start >= width || width - start > UINT_MAX ||
							uint64_t(args.indexOffset) + args.indexCount > (width - start) / stride)
						{
							GS_EVENT("gindexbounds obj=%llu offset=%llu stride=%u start=%u count=%u",
								gs_trace::id(ib.indexBufferHandle.GetKey().GetHash()), uint64_t(start), stride,
								unsigned(args.indexOffset), unsigned(args.indexCount));
							return false;
						}
					}
					auto const& streams = batch.drawcalls[i].inputAssemblyBindingBuffers;
					for (auto const& attribute : batch.inputs.outVertexAttributes)
					{
						auto const& [desc, handle] = streams.at(attribute.InputSlot);
						auto const width = BoundRange(resources, handle, resources.GetBufferD3D12Resource(handle)).length;
						if (width > UINT_MAX) return false;
						if (!desc.perInstance && args.drawIndexed) continue;
						auto const count = desc.perInstance ? args.instanceCount : args.vertexCount;
						if (!count) continue;
						auto const start = desc.perInstance ? args.firstInstanceID : args.vertexOffset;
						auto const end = uint64_t(attribute.AlignedByteOffset) + DirectX::BitsPerPixel(attribute.Format) / 8;
						if (end > width || (desc.stride && uint64_t(start) + count - 1 > (width - end) / desc.stride))
							return false;
					}
				}
			}
		}
		return true;
	}

	struct Plan
	{
		FrameContext& frame;
		uint64_t generation;
		std::unordered_map<uint64_t, BufferHandle> representatives;
		std::unordered_set<uint64_t> retained;
		std::vector<Command> pending;

		bool Resolve(Binding& binding)
		{
			auto const& handle = binding.handle;
			if (handle.IsIntternal()) return true;
			if (handle.GetType() != BufferHandle::BufferType::External) return false;
			auto* object = handle.GetBufferPtr<D3DBufferObject>();
			if (!object || object->GetApp() != frame.GetApp() ||
				!Current(object->Storage().deviceGeneration, generation)) return false;
			if (object->IsPooled() && binding.state.Write() && binding.state.resourceUsage != EResourceUsage::eCopy)
			{
				GS_EVENT("pool_denied slice=%llu", gs_trace::id(object->SliceGeneration()));
				return false;
			}
			if (retained.emplace(object->SliceGeneration()).second) frame.RetainBuffer(handle);
			auto const& storage = object->Storage();
			auto* allocation = storage.resource.GetAllocation();
			if (!allocation || !storage.resource.GetResource()) return false;
			GraphPlacement placement{};
			placement.heap = allocation->GetHeap();
			placement.begin = allocation->GetOffset();
			if (allocation->GetSize() > UINT64_MAX - placement.begin) return false;
			placement.end = placement.begin + allocation->GetSize();
			binding.location = Locate(storage.resource.GetResource(), placement);
			representatives.try_emplace(storage.identity, handle);
			return true;
		}

		void Add(PassRWState& pass, Binding const& binding, CommandPosition position)
		{
			auto const& handle = binding.handle;
			auto const& key = handle.IsIntternal() ? handle :
				representatives.at(handle.GetBufferPtr<D3DBufferObject>()->Storage().identity);
			pass.AddBufferUse(key, binding.state, position);
		}

		bool Accumulate(PassRWState& pass, Command&& command)
		{
			bool checkAfterPlacement = false;
			for (auto& binding : command.bindings)
			{
				if (!Resolve(binding)) return false;
				checkAfterPlacement |= binding.handle.IsIntternal();
			}
			if (!command.Validate()) return false;
			for (auto const& binding : command.bindings) Add(pass, binding, command.position);
			if (checkAfterPlacement) pending.push_back(std::move(command));
			return true;
		}

		bool CheckOwners(D3D12GraphLocalResourceManager const& resources) const
		{
			// Reject incompatible simultaneous bindings before allocating memory.
			for (auto const& cmd : pending)
				for (size_t i = 0; i < cmd.bindings.size(); ++i)
				{
					auto const& a = cmd.bindings[i];
					if (!a.handle.IsIntternal() || !a.state.Write()) continue;
					auto const owner = resources.BufferOwner(a.handle);
					if (owner != a.handle) return false;
					for (size_t j = 0; j < cmd.bindings.size(); ++j)
						if (i != j && cmd.bindings[j].handle.IsIntternal() &&
							resources.BufferOwner(cmd.bindings[j].handle) == owner)
							return false;
				}
			return true;
		}

		bool CheckPlacements(D3D12GraphLocalResourceManager& resources)
		{
			if (!resources.CheckBufferPages()) return false;
			for (auto& command : pending)
			{
				for (auto& use : command.bindings)
				{
					if (!use.handle.IsIntternal()) continue;
					auto* native = resources.GetBufferD3D12Resource(use.handle);
					if (!native) return false;
					auto const range = resources.InternalRange(use.handle);
					if (!range.Resolve(native->GetDesc().Width, 0, range.length)) return false;
					use.location = Locate(native, resources.Placement(use.handle));
				}
#ifdef CA_SHADER_LIFETIME_PROBES
				static std::atomic<bool> misbind{[] {
					auto const* mode = std::getenv("CA_GRAPH_BUFFER_FAULT");
					return mode && std::strcmp(mode, "aliaswrite") == 0;
				}()};
				if (misbind.load())
				{
					Binding* writer = nullptr;
					Binding const* reader = nullptr;
					for (auto& b : command.bindings)
						if (b.handle.IsIntternal())
						{
							if (b.state.Write()) writer = &b;
							else reader = &b;
						}
					if (writer && reader && misbind.exchange(false))
					{
						writer->location = reader->location;
						GS_EVENT("gbfault kind=2");
					}
				}
#endif
				if (!command.Validate()) return false;
			}
			return true;
		}

		bool Collect(GPUGraph const& graph, castl::vector<PassRWState>& raster,
			castl::vector<PassRWState>& compute, castl::vector<PassRWState>& transfer,
			castl::vector<RenderPassGPUData>& draws, castl::vector<ComputePassGPUData> const& kernels)
		{
			using Access = ShaderCompilerSlang::EShaderResourceAccess;
			constexpr auto direct = EGPUQueueType::eDirect;
			for (uint32_t p = 0; p < draws.size(); ++p)
			{
				uint32_t ordinal = 0;
				auto const& batches = graph.GetRenderPasses()[p].GetDrawCallBatches();
				for (uint32_t b = 0; b < batches.size(); ++b)
				{
					auto const& batch = draws[p].drawcallBatchs[b];
					for (uint32_t d = 0; d < batch.drawcalls.size(); ++d)
					{
						Command cmd{{Stage::eRenderPass, p, ordinal++}};
						cmd.Shader(*batch.pResourceBindingInstance, EShaderTypeFlags(EShaderTypeMask::eAllVertex) | EShaderTypeMask::eFrag, direct);
						for (auto const& binding : cmd.bindings) draws[p].writesUav |= binding.state.Write();
						auto const& draw = batches[b].m_DrawCalls[d];
						uint32_t slot = 0x80000000u;
						for (auto const& stream : batch.drawcalls[d].inputAssemblyBindingBuffers)
							cmd.bindings.push_back({stream.second, {Access::eReadOnly, EShaderTypeMask::eNone,
								EResourceUsage::eVertexInput, direct, false}, slot++, 0});
						if (draw.GetDrawInfo().drawIndexed)
							cmd.bindings.push_back({draw.GetIndexBuffer().indexBufferHandle, {Access::eReadOnly,
								EShaderTypeMask::eNone, EResourceUsage::eIndexInput, direct, false}, UINT32_MAX, 0});
						if (!Accumulate(raster[p], std::move(cmd))) return false;
					}
				}
			}
			for (uint32_t p = 0; p < kernels.size(); ++p)
			{
				auto queue = graph.GetComputePasses()[p].asyncCompute ? EGPUQueueType::eCompute : direct;
				for (uint32_t i = 0; i < kernels[p].dispatchs.size(); ++i)
				{
					Command cmd{{Stage::eComputePass, p, i}};
					cmd.Shader(*kernels[p].dispatchs[i].pResourceBindingInstance, EShaderTypeMask::eComp, queue);
					if (!Accumulate(compute[p], std::move(cmd))) return false;
				}
			}
			for (uint32_t p = 0; p < transfer.size(); ++p)
			{
				uint32_t i = 0;
				for (auto const& upload : graph.GetDataTransfers()[p].m_BufferDataUploads)
				{
					Binding target{upload.first, {Access::eWriteOnly, EShaderTypeMask::eNone, EResourceUsage::eCopy, direct, false}, 0, 0};
					if (!Resolve(target)) return false;
					Add(transfer[p], target, {Stage::eTransferPass, p, i++});
				}
			}
			return true;
		}
	};
}
