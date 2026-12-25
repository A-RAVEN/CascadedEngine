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
				auto stages = info.usageMask == UINT32_MAX ? element.usingStages & mask : element.usingStages;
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
			if (checkAfterPlacement && command.bindings.size() > 1) pending.push_back(std::move(command));
			return true;
		}

		bool CheckPlacements(D3D12GraphLocalResourceManager& resources)
		{
			for (auto& command : pending)
			{
				for (auto& use : command.bindings)
				{
					if (!use.handle.IsIntternal()) continue;
					use.location = Locate(resources.GetBufferD3D12Resource(use.handle), resources.Placement(use.handle));
					if (!use.location.native) return false;
				}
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
