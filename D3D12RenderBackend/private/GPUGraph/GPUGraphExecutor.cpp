#ifdef CA_SHADER_LIFETIME_PROBES
static thread_local bool failAfterShaderSubmission = false;
extern "C" __declspec(dllexport) void FailAfterShaderSubmissionForTest()
{
	failAfterShaderSubmission = true;
}
#endif
#include "../../../Tools/GpuSyncTrace.h"
#include "../../../Tools/TransientIntervalTrace.h"
#include "../ResourceManagment/BufferAudit.h"
#ifdef CA_SHADER_LIFETIME_PROBES
bool ConsumeGraphSyncFault(unsigned stage) noexcept;
#endif
#include <GraphDependencyProbe.h>
#include <GraphSubmissionProbe.h>
#include <stdexcept>
#include <map>
#include <unordered_set>
#include "GPUGraphExecutor.h"
#include "GraphAliasPlan.h"
#include <GPUGraph/D3D12GPUTiming.h>
#include <ShaderLibrary/D3D12ShaderStruct.h>
#include <Utils/InterfaceTranslation.h>
#include <RenderBackend_D3D12.h>
#include <GPUGraph/GPUPipelineInstance.h>
#include <ResourceManagment/D3DImageObject.h>
#include <ResourceManagment/D3DBufferObject.h>
#include <D3D12Debug.h>
#include <CASTL/CASet.h>
#include <CASTL/CAUnorderedSet.h>

namespace graphics_backend
{

	// ===================== vulkan-gpu-queries 任务 2.1：计时的私有辅助 =====================
	// 名称规则（design D3）：渲染 pass 取 RenderPass::GetName()，无效时 render[<原始序号>]；
	// 计算 pass 没有名字，用 compute[<原始序号>]。
#ifdef CA_SHADER_LIFETIME_PROBES
	namespace constant_probe
	{
		bool exclusive = [] {
			auto const value = std::getenv("CA_CONSTANT_EXCLUSIVE");
			return value && std::strcmp(value, "1") == 0;
		}();
		static std::atomic<bool> failMap{ [] {
			auto const value = std::getenv("CA_CONSTANT_FAULT");
			return value && std::strcmp(value, "map") == 0;
		}() };
	}
	namespace
	{
		thread_local unsigned traceBatch;
		thread_local unsigned traceOrder;
		std::atomic<unsigned long long> traceSubmission{0};

		unsigned long long TraceObject(BufferHandle const& handle)
		{
			return handle.IsIntternal() ? gs_trace::id(handle.GetKey().GetHash())
				: gs_trace::id(handle.GetExternalManagedBuffer().get());
		}

		unsigned long long TraceObject(ImageHandle const& handle)
		{
			if (handle.IsIntternal()) return gs_trace::id(handle.GetKey().GetHash());
			if (handle.GetType() == ImageHandle::ImageType::Backbuffer)
				return gs_trace::id(handle.GetWindowHandle().get());
			return gs_trace::id(handle.GetExternalManagedTexture().get());
		}

		void TraceBinding(ID3D12GraphicsCommandList7* cmd, D3D12GraphLocalResourceManager& resources,
			BufferHandle const& handle, ID3D12Resource* native, EResourceUsage usage, bool write,
			uint64_t offset = 0, uint64_t size = 0, unsigned stages = 0)
		{
			if ((!gs_trace::enabled() && !buffer_audit::Get().run) || !native) return;
			if (!size)
			{
				auto const range = handle.IsIntternal() ? resources.InternalRange(handle) :
					handle.GetBufferPtr<D3DBufferObject>()->Range();
				offset += range.base;
				size = range.length;
			}
			if (buffer_audit::Get().run && !handle.IsIntternal())
				buffer_audit::Get().Record({gs_trace::execution.load(), gs_trace::id(cmd), 0, 0,
					gs_trace::id(usage), TraceObject(handle), gs_trace::id(native), offset, size, unsigned(write)});
			if (!gs_trace::enabled()) return;
			auto placement = handle.IsIntternal() ? resources.Placement(handle) : GraphPlacement{};
			if (!handle.IsIntternal())
				if (auto* allocation = handle.GetBufferPtr<D3DBufferObject>()->GetGPUResource().GetAllocation())
				{
					placement.heap = allocation->GetHeap();
					placement.begin = allocation->GetOffset();
					placement.end = placement.begin + allocation->GetSize();
				}
			GS_EVENT("bind cmd=%llu res=%llu obj=%llu batch=%u seq=%u kind=1 internal=%u cycle=%llu heap=%llu begin=%llu end=%llu usage=%u write=%u offset=%llu size=%llu stages=%u",
				gs_trace::id(cmd), gs_trace::id(native), TraceObject(handle), traceBatch, ++traceOrder,
				unsigned(handle.IsIntternal()), gs_trace::id(placement.cycle), gs_trace::id(placement.heap),
				gs_trace::id(placement.begin), gs_trace::id(placement.end), static_cast<unsigned>(usage), unsigned(write),
				gs_trace::id(offset), gs_trace::id(size ? size : native->GetDesc().Width - offset), stages);
		}

		void TraceBinding(ID3D12GraphicsCommandList7* cmd, D3D12GraphLocalResourceManager& resources,
			ImageHandle const& handle, ID3D12Resource* native, EResourceUsage usage, bool write,
			GPUTextureView const& view, unsigned stages = 0)
		{
			if (!gs_trace::enabled() || !native) return;
			auto const placement = handle.IsIntternal() ? resources.Placement(handle) : GraphPlacement{};
			GS_EVENT("bind cmd=%llu res=%llu obj=%llu batch=%u seq=%u kind=2 internal=%u cycle=%llu heap=%llu begin=%llu end=%llu usage=%u write=%u mip=%u mips=%u layer=%u layers=%u aspect=%u stages=%u",
				gs_trace::id(cmd), gs_trace::id(native), TraceObject(handle), traceBatch, ++traceOrder,
				unsigned(handle.IsIntternal()), gs_trace::id(placement.cycle), gs_trace::id(placement.heap),
				gs_trace::id(placement.begin), gs_trace::id(placement.end), static_cast<unsigned>(usage), unsigned(write),
				view.baseMip, view.mipCount, view.baseLayer, view.layerCount, static_cast<unsigned>(view.aspect), stages);
		}

		void TraceShaderBindings(ID3D12GraphicsCommandList7* cmd, D3D12GraphLocalResourceManager& resources,
			GPUResourceBindingInstance const& instance, EShaderTypeFlags stages)
		{
			if (!gs_trace::enabled() && !buffer_audit::Get().run) return;
			auto const& info = instance.GetBindingInfo();
			for (auto const& cb : info.cbufferBindings)
			{
				if ((cb.usingStages & stages) == 0) continue;
				GS_EVENT("cbread cmd=%llu batch=%u snap=%llu table=%llu index=%u",
					gs_trace::id(cmd), traceBatch, gs_trace::id(cb.pCBufferStruct),
					gs_trace::id(info.descriptorAllocation.GPUHandle().ptr),
					unsigned(cb.bindingInfo.descTableID + cb.offset));
			}
			for (auto const& element : info.bufferBindings)
				for (auto const& handle : element.bindings)
					if (handle.IsValid() && (element.usingStages & stages) != 0)
						TraceBinding(cmd, resources, handle, resources.GetBufferD3D12Resource(handle),
							element.bindingInfo.isUAV() ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource,
							element.bindingInfo.isUAV(), 0, 0,
							static_cast<unsigned>(element.usingStages));
			for (auto const& element : info.imageBindings)
				for (auto const& binding : element.bindings)
					if (binding.image.IsValid())
						TraceBinding(cmd, resources, binding.image, resources.GetImageD3D12Resource(binding.image),
							element.bindingInfo.isUAV() ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource,
							element.bindingInfo.isUAV(), binding.textureView,
							static_cast<unsigned>(element.usingStages));
		}

		void TraceBarrier(ID3D12GraphicsCommandList7* cmd, D3D12_BUFFER_BARRIER const& b)
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			if (gs_trace::persistentCounters()) ++gs_trace::bufferBarriers;
#endif
			GS_EVENT("barrier cmd=%llu res=%llu src=%llu dst=%llu before=%llu after=%llu batch=%u seq=%u kind=1 offset=%llu size=%llu",
				gs_trace::id(cmd), gs_trace::id(b.pResource), gs_trace::id(uint32_t(b.SyncBefore)), gs_trace::id(uint32_t(b.SyncAfter)),
				gs_trace::id(uint32_t(b.AccessBefore)), gs_trace::id(uint32_t(b.AccessAfter)), traceBatch, ++traceOrder,
				gs_trace::id(b.Offset), gs_trace::id(b.Size));
		}
	}
#define GS_BIND(...) TraceBinding(__VA_ARGS__)
#define GS_SHADER_BIND(...) TraceShaderBindings(__VA_ARGS__)
#else
#define GS_BIND(...) ((void)0)
#define GS_SHADER_BIND(...) ((void)0)
#endif

	namespace
	{
		class BufferUploadRecordingError : public std::runtime_error
		{
		public:
			using std::runtime_error::runtime_error;
		};

		BufferRange BoundRange(D3D12GraphLocalResourceManager const& resources,
			BufferHandle const& handle, ID3D12Resource* resource)
		{
			if (!resource) throw BufferUploadRecordingError("Missing D3D12 buffer");
			return handle.GetType() == BufferHandle::BufferType::External ?
				handle.GetBufferPtr<D3DBufferObject>()->Range() : resources.InternalRange(handle);
		}

		uint64_t ResolveBytes(BufferRange range, ID3D12Resource* resource, uint64_t relative, uint64_t bytes)
		{
			auto const offset = range.Resolve(resource->GetDesc().Width, relative, bytes);
			if (!offset)
			{
				GS_EVENT("gbounds res=%llu base=%llu offset=%llu size=%llu",
					gs_trace::id(resource), range.base, relative, bytes);
				throw BufferUploadRecordingError("Invalid D3D12 buffer range");
			}
			return *offset;
		}

		uint64_t ViewAddress(ID3D12Resource* resource, BufferRange range, uint64_t offset, uint64_t bytes)
		{
			auto const base = ResolveBytes(range, resource, offset, bytes);
			auto const address = resource->GetGPUVirtualAddress();
			if (bytes > UINT_MAX || base > UINT64_MAX - address)
				throw BufferUploadRecordingError("Unrepresentable D3D12 vertex or index view");
			return address + base;
		}

		template<class Record>
		void RecordCommands(ID3D12GraphicsCommandList7* commandList, Record record)
		{
			try { record(commandList); }
			catch (...)
			{
				commandList->Close();
				throw;
			}
			ThrowIfFailed(commandList->Close());
		}

		// 把设备 tick 换算成纳秒：先除后乘，避免 ticks * 1e9 溢出。frequency 是"每秒 tick 数"。
		uint64_t TimingTicksToNanoseconds(uint64_t ticks, uint64_t frequency)
		{
			if (frequency == 0)
			{
				return 0;
			}
			uint64_t const wholeSeconds = ticks / frequency;
			uint64_t const remainder = ticks % frequency;
			return wholeSeconds * 1000000000ull + (remainder * 1000000000ull) / frequency;
		}

		castl::string GetRenderPassTimingName(GPUGraph const& graph, uint32_t rasterPassID)
		{
			auto const& name = graph.GetRenderPasses()[rasterPassID].GetName();
			if (!name.Get().empty())
			{
				return name.string();
			}
			return castl::string("render[") + std::to_string(rasterPassID) + "]";
		}

		castl::string GetComputePassTimingName(uint32_t computePassID)
		{
			return castl::string("compute[") + std::to_string(computePassID) + "]";
		}

	}

	// Finalization cannot grant a pre-existing texture new permissions.
	static void ValidateFinalAccess(ImageHandle const& image, ETextureAccessType access, GPUTextureDescriptor const& desc)
	{
		using Type = ETextureAccessType;
		if (image.IsIntternal()) return;
		auto* object = image.GetType() == ImageHandle::ImageType::External ? image.GetTexturePtr<D3DImageObject>() : nullptr;
		auto* native = object ? object->GetGPUResource().GetResource()
			: image.GetWindowPtr<WindowContext>()->GetCurrentBackBufferResource().Get();
		auto const declared = object ? ResourceOwnership(*object).Usage()
			: ResourceOwnership(*image.GetWindowHandle()).Usage();
		auto const flags = native ? native->GetDesc().Flags : D3D12_RESOURCE_FLAG_NONE;
		auto const depth = IsDepthStencilFormat(desc.format);
		auto compatible = [&]() -> bool {
			switch (access)
			{
			case Type::eSampled:
			case Type::eSubpassInput:
				return declared.HasAny(Type::eSampled | Type::eSubpassInput) &&
					!(flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
			case Type::eUnorderedAccess:
				return !depth && declared.HasAny(access) && (flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
			case Type::eRT:
				if (!depth) return declared.HasAny(access) && (flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
				[[fallthrough]];
			case Type::eDepthStencil:
				return depth && declared.HasAny(Type::eRT | Type::eDepthStencil) &&
					(flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
			case Type::eTransferSrc:
			case Type::eTransferDst:
				return declared.HasAny(access);
			default:
				return false;
			}
		};
		if (!native || !compatible())
		{
			CA_LOG_ERR("D3D12 graph final texture={} format={} requested={} declared={} flags={}",
				static_cast<void*>(native), int(desc.format), UINT(access), UINT(uint8_t(declared)), UINT(flags));
			throw std::invalid_argument("Incompatible external texture final access");
		}
	}

	GPUTextureDescriptor GetDescriptor(GPUGraph const& graph, ImageHandle const& image)
	{
		switch (image.GetType())
		{
		case ImageHandle::ImageType::External:
			return image.GetTexturePtr<D3DImageObject>()->GetDescriptor();
		case ImageHandle::ImageType::Backbuffer:
			return image.GetWindowPtr<WindowContext>()->GetBackbufferDescriptor();
		case ImageHandle::ImageType::Internal:
		{
			GPUTextureDescriptor const* pdesc = graph.GetImageManager().GetDescriptor(image.GetKey());
			if (!pdesc)
			{
				CA_LOG_ERR("D3D12 graph missing image={}", image.GetKey().GetHash());
				throw std::invalid_argument("Unregistered graph image");
			}
			return *pdesc;
		}
		default:
			throw std::invalid_argument("Invalid image handle");
		}
	}

	GPUBufferDescriptor GetDescriptor(GPUGraph const& graph, BufferHandle const& buffer)
	{
		switch (buffer.GetType())
		{
		case BufferHandle::BufferType::External:
			return buffer.GetBufferPtr<D3DBufferObject>()->GetDescriptor();
		case BufferHandle::BufferType::Internal:
		{
			GPUBufferDescriptor const* pdesc = graph.GetBufferManager().GetDescriptor(buffer.GetKey());
			if (!pdesc)
			{
				CA_LOG_ERR("D3D12 graph missing buffer={}", buffer.GetKey().GetHash());
				throw std::invalid_argument("Unregistered graph buffer");
			}
			return *pdesc;
		}
		default:
			throw std::invalid_argument("Invalid buffer handle");
		}
	}


	void CollectInputAssemblyBindings(VertexInputBindingData const& bindingData
		, DrawCallBatch::VertexInputDescMap const& vertexBufferDescs
		, castl::unordered_map<cacore::NameHash, BufferHandle> const& boundVertexBuffers
		, castl::vector<castl::pair<VertexInputsDescriptor, BufferHandle>>& outVertexBufferBindings
	)
	{
		outVertexBufferBindings.resize(bindingData.inoutBindingNameToIndex.size());
		for (int bindingIndex = 0; bindingIndex < bindingData.inoutBindingNameToIndex.size(); ++bindingIndex)
		{
			cacore::NameHash const& vertexBufferDescName = bindingData.inoutBindingNameToIndex[bindingIndex];
			auto foundDesc = vertexBufferDescs.find(vertexBufferDescName);
			auto foundBuffer = boundVertexBuffers.find(vertexBufferDescName);
			if (foundDesc != vertexBufferDescs.end() && foundBuffer != boundVertexBuffers.end())
			{
				outVertexBufferBindings[bindingIndex] = castl::make_pair(foundDesc->second.Get(), foundBuffer->second);
			}
		}
	}


	struct RenderPassGPUData
	{
		struct DrawCallGPUData
		{
			D3D12_VIEWPORT defaultViewport;
			D3D12_RECT defaultSissors;
			castl::vector<castl::pair<VertexInputsDescriptor, BufferHandle>> inputAssemblyBindingBuffers;
		};

		struct DrawCallBatchGPUData
		{
			//TODO: Set Topology Here
			D3D12_PRIMITIVE_TOPOLOGY topology;
			VertexInputBindingData inputs;
			GPUPipelineInstance const* pipelineInstances;
			GPUResourceBindingInstance const* pResourceBindingInstance;
			castl::vector<DrawCallGPUData> drawcalls;
		};
		castl::vector<DrawCallBatchGPUData> drawcallBatchs;
		bool writesUav = false;
	};

	struct ComputePassGPUData
	{
		struct DispatchGPUData
		{
			GPUComputePipelineInstance const* pipelineInstances;
			GPUResourceBindingInstance const* pResourceBindingInstance;
		};
		castl::vector<DispatchGPUData> dispatchs;
	};




	D3D12GPUGraphExecutor::D3D12GPUGraphExecutor(RenderBackend_D3D12* app) :
		D3D12SubobjectBase(app)
		, m_LocalResourceManager(app)
		, m_ConstantBufferManager(app)
	{
	}

	using Stage = GPUGraph::EGraphStageType;
	struct CommandPosition
	{
		Stage stage;
		uint32_t pass;
		uint32_t command;
		auto operator<=>(CommandPosition const&) const = default;
	};

	struct OrderedBufferState
	{
		ResourceState state;
		CommandPosition command;
	};

	struct PassRWState
	{
		castl::unordered_map<ImageHandle, ResourceState> imageRWStates;
		castl::unordered_map<BufferHandle, ResourceState> bufferRWStates;
		// Only commands needing an in-pass boundary have a separate sequence.
		castl::unordered_map<BufferHandle, std::vector<OrderedBufferState>> orderedBuffers;
		castl::unordered_map<D3D12ConstantSource const*, EGPUQueueTypeFlags> cBufferUsageStates;
		EGPUQueueTypeFlags batchResourceQueueTypes = 0;

		bool Depends(PassRWState const& successor) const
		{
			for (auto& pair : imageRWStates)
			{
				auto&& [img, rwState] = pair;
				auto found = successor.imageRWStates.find(img);
				if (found != successor.imageRWStates.end())
				{
					if (rwState.Write() || found->second.Write())
					{
						return true;
					}
					if (!rwState.CompatibleToCombine(found->second))
					{
						return true;
					}
				}
			}
			for (auto& pair : bufferRWStates)
			{
				auto&& [buf, rwState] = pair;
				auto found = successor.bufferRWStates.find(buf);
				if (found != successor.bufferRWStates.end())
				{
					if (rwState.Write() || found->second.Write())
					{
						return true;
					}
					if (!rwState.CompatibleToCombine(found->second))
					{
						return true;
					}
				}
			}
			return false;
		}

		void Append(PassRWState const& other)
		{
			batchResourceQueueTypes |= other.batchResourceQueueTypes;
			for (auto pair : other.imageRWStates)
			{
				auto found = imageRWStates.find(pair.first);
				if (found == imageRWStates.end())
				{
					imageRWStates.insert(pair);
				}
				else
				{
					imageRWStates[pair.first].Combine(pair.second);
				}
			}
			for (auto const& pair : other.bufferRWStates)
			{
				auto found = bufferRWStates.find(pair.first);
				if (found == bufferRWStates.end())
				{
					bufferRWStates.insert(pair);
				}
				else
				{
					bufferRWStates[pair.first].Combine(pair.second);
				}
			}
			orderedBuffers.insert(other.orderedBuffers.begin(), other.orderedBuffers.end());
			for (auto pair : other.cBufferUsageStates)
			{
				auto found = cBufferUsageStates.find(pair.first);
				if (found == cBufferUsageStates.end())
				{
					cBufferUsageStates.insert(pair);
				}
				else
				{
					cBufferUsageStates[pair.first] |= pair.second;
				}
			}
		}

		void SetImageRWState(ImageHandle const& image
			, EShaderTypeFlags stages
			, EResourceUsageFlags usages
			, ShaderCompilerSlang::EShaderResourceAccess access
			, EGPUQueueType queueType)
		{

			ResourceState newResourceState{
				access,
				stages,
				usages,
				queueType,
				true
			};
			if (newResourceState.NotUsed())
				return;

			auto found = imageRWStates.find(image);
			if (found != imageRWStates.end())
			{
				if (!found->second.CompatibleToCombine(newResourceState))
				{
					CA_LOG_ERR("D3D12 graph image conflict id={} kind={} previous={} requested={}",
						image.GetKey().GetHash(), int(image.GetType()), UINT(found->second.resourceUsage), UINT(usages));
					throw std::invalid_argument("Conflicting image usages in one pass");
				}
				found->second.Combine(newResourceState);
			}
			else
			{
				imageRWStates.insert(castl::make_pair(image, newResourceState));
			}
			batchResourceQueueTypes |= newResourceState.queueTypes;
		}
		void AddBufferUse(BufferHandle const& key, ResourceState const& state, CommandPosition command)
		{
			batchResourceQueueTypes |= state.queueTypes;
			auto [it, first] = bufferRWStates.emplace(key, state);
			if (first) return;
			auto& summary = it->second;
			auto found = orderedBuffers.find(key);
			auto& last = found == orderedBuffers.end() ? summary : found->second.back().state;
			if (last.ReadOnly() && state.ReadOnly())
			{
				last.Combine(state);
				return;
			}
			// The summary drives pass dependencies only. Preserve actual first,
			// intermediate and last uses for barriers, history and publication.
			auto& steps = orderedBuffers[key];
			if (steps.empty()) steps.push_back({ summary, {} });
			steps.push_back({ state, command });
			if (state.Write()) summary.resourceAccess = state.resourceAccess;
		}
		void SetCBufferUsageState(D3D12ConstantSource const* pCBufferStruct
			, EShaderTypeFlags stages
			, EGPUQueueType queueType)
		{
			if (stages == 0)
				return;
			auto found = cBufferUsageStates.find(pCBufferStruct);
			if (found != cBufferUsageStates.end())
			{
				found->second |= queueType;
			}
			else
			{
				cBufferUsageStates.insert(castl::make_pair(pCBufferStruct, queueType));
			}
		}
	};

	class PassDependency
	{
	public:
		PassRWState const& rwState;
		uint32_t passID;
		GPUGraph::EGraphStageType passType;
		uint32_t predecessorCount;
		bool orderedTransfer = false;
		castl::vector<PassDependency*> successors;

		PassDependency(PassRWState const& rwState, uint32_t passID, GPUGraph::EGraphStageType passType)
			: rwState(rwState), passID(passID), passType(passType), predecessorCount(0) {
		}

		bool DepsFree() const
		{
			return predecessorCount == 0;
		}

		void RemoveSelfDeps()
		{
			for (PassDependency* dep : successors)
			{
				dep->predecessorCount--;
			}
		}

		void CheckAddSuccessor(PassDependency* successor)
		{
			if (orderedTransfer || successor->orderedTransfer || rwState.Depends(successor->rwState))
			{
				successors.push_back(successor);
				successor->predecessorCount++;
			}
		}
	};

	void Prepare(GPUGraph const& owningGraph,
		//D3D12GPUGraphExecutor& executor,
		RenderBackend_D3D12* pApp,
		D3D12GraphLocalResourceManager& resourceManager,
		ShaderResourceInstanceDic& shaderResourceInstances,
		castl::vector<PassRWState>& passRWStates,
		castl::vector<PassRWState>& computePassRWStates,
		castl::vector<PassRWState>& transferPassRWStates,
		PassRWState& finalPassRWStates,
		castl::vector<RenderPassGPUData>& rasterGPUData,
		castl::vector<ComputePassGPUData>& computeGPUData
	)
	{
		//将一个pass中所有资源的读写状态注册进PassRWState中，包括CBuffer
		auto addPassShaderInstancesResourcesRWStates = [&](EGPUQueueType queueType, EShaderTypeFlags passStages, PassRWState& passRWState,
			castl::unordered_map<ShaderResourceSet, castl::shared_ptr<GPUResourceBindingInstance>> const& passLocalBindingInstances)
		{
			// Native layouts cover the whole module. A compute queue cannot
			// synchronize the graphics stages of a mixed-entry module.
			auto stages = [&](auto const& element) {
				return element.usingStages & passStages;
			};
			for (auto pair : passLocalBindingInstances)
			{
				auto resourceBindingInstance = pair.second;
				resourceBindingInstance->ActivateBindings(passStages);
				resourceBindingInstance->IterateResourceUsages(
					[&](GPUResourceBindingInstance::ImageBindingElement const& imageInfo)
				{
					for (auto& img : imageInfo.bindings)
					{
						passRWState.SetImageRWState(img.image
							, stages(imageInfo)
							, imageInfo.resourceUsages
							, imageInfo.bindingInfo.accessType
							, queueType);
					}
				},
					[](GPUResourceBindingInstance::BufferBindingElement const&) {},
					[&](GPUResourceBindingInstance::CBufferBindingElement const& cbufferInfo)
				{
					passRWState.SetCBufferUsageState(cbufferInfo.pCBufferStruct
						, stages(cbufferInfo)
						, queueType);
				});
			}
		};
		//遍历所有Pass的shader，对每种shader和shaderstruct组合创建GPUResourceBindingInstance
		CA_ASSERT_BREAK(passRWStates.size() == owningGraph.GetRenderPasses().size(), "Raster Pass RW State Size Incompatible");
		for (size_t passID = 0; passID < owningGraph.GetRenderPasses().size(); ++passID)
		{
			auto& renderPass = owningGraph.GetRenderPasses()[passID];
			auto& passRWState = passRWStates[passID];
			auto& rasterPassGPUData = rasterGPUData[passID];
			//将renderPass的attachment注册进m_LocalResourceManager中
			{
				int attachmentID = 0;
				for (auto& attachment : renderPass.GetAttachments())
				{
					auto descriptor = GetDescriptor(owningGraph, attachment);
					resourceManager.AddTexture(attachment, descriptor);
					if (attachmentID == renderPass.GetDepthAttachmentIndex())
					{
						passRWState.SetImageRWState(attachment, EShaderTypeMask::eNone
							, EResourceUsage::eDepthStencilTarget
							, ShaderCompilerSlang::EShaderResourceAccess::eWriteOnly
							, EGPUQueueType::eDirect);
					}
					else
					{
						passRWState.SetImageRWState(attachment
							, EShaderTypeMask::eNone
							, EResourceUsage::eRenderTarget
							, ShaderCompilerSlang::EShaderResourceAccess::eReadWrite
							, EGPUQueueType::eDirect);
					}
					++attachmentID;
				}
			}


			castl::unordered_map<ShaderResourceSet, castl::shared_ptr<GPUResourceBindingInstance>> passLocalBindingInstances;
			auto& drawcalBatchs = renderPass.GetDrawCallBatches();

			for (size_t batchID = 0; batchID < drawcalBatchs.size(); ++batchID)
			{
				auto& drawcallBatch = drawcalBatchs[batchID];
				if (drawcallBatch.m_DrawCalls.empty()) continue;
				auto& batchGPUData = rasterPassGPUData.drawcallBatchs[batchID];
				auto pipelineData = PipelineDescData::CombindDescData(renderPass.GetPipelineStates(), drawcallBatch.pipelineStateDesc);
				castl::vector<ShaderStructDic const*> shaderStructs;
				shaderStructs.push_back(&drawcallBatch.FrozenParameters());
				shaderStructs.push_back(&renderPass.FrozenParameters());
				ShaderResourceSet resourceSet;
				resourceSet.Init(pApp, pipelineData.m_ShaderInfo, owningGraph.ShaderVersion(pipelineData.m_ShaderInfo, drawcallBatch), shaderStructs);
				castl::shared_ptr<GPUResourceBindingInstance> resourceBindingInstance = shaderResourceInstances.get_or_create(resourceSet, [&](ShaderResourceSet const& resourceInstance) -> castl::shared_ptr<GPUResourceBindingInstance>
				{
					return pApp->NewSubObject_Shared<GPUResourceBindingInstance>(resourceInstance);
				})->second;

				batchGPUData.pResourceBindingInstance = resourceBindingInstance.get();
				// Resolve the actual IA slots before batching. Texture placements
				// and PSO creation still belong after graph alias planning.
				auto const version = owningGraph.ShaderVersion(pipelineData.m_ShaderInfo, drawcallBatch);
				auto const* shader = pApp->GetShaderFileInfo(pipelineData.m_ShaderInfo, version);
				MakeVertexInputDescriptorsNew(shader->reflectionData.m_VertexAttributes,
					drawcallBatch.m_VertexInputDescs, batchGPUData.inputs);
				for (size_t d = 0; d < drawcallBatch.m_DrawCalls.size(); ++d)
					CollectInputAssemblyBindings(batchGPUData.inputs, drawcallBatch.m_VertexInputDescs,
						drawcallBatch.m_DrawCalls[d].GetVertexBuffers(), batchGPUData.drawcalls[d].inputAssemblyBindingBuffers);

				passLocalBindingInstances.insert(castl::make_pair(resourceSet, resourceBindingInstance));
			}
			addPassShaderInstancesResourcesRWStates(EGPUQueueType::eDirect,
				EShaderTypeFlags(EShaderTypeMask::eAllVertex) | EShaderTypeMask::eFrag, passRWState, passLocalBindingInstances);
		}
		CA_ASSERT_BREAK(computePassRWStates.size() == owningGraph.GetComputePasses().size(), "Compute Pass RW State Size Incompatible");
		for (size_t passID = 0; passID < owningGraph.GetComputePasses().size(); ++passID)
		{
			auto& computePass = owningGraph.GetComputePasses()[passID];
			auto& passRWState = computePassRWStates[passID];
			auto& computePassGPUData = computeGPUData[passID];
			EGPUQueueType queueType = computePass.asyncCompute ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
			castl::unordered_map<ShaderResourceSet, castl::shared_ptr<GPUResourceBindingInstance>> passLocalBindingInstances;
			for (size_t dispatchID = 0; dispatchID < computePass.dispatchs.size(); ++dispatchID)
			{
				auto& dispatch = computePass.dispatchs[dispatchID];
				auto& dispatchGPUData = computePassGPUData.dispatchs[dispatchID];
				castl::vector<ShaderStructDic const*> shaderStructs;
				shaderStructs.push_back(&dispatch.FrozenParameters());
				shaderStructs.push_back(&computePass.FrozenParameters());
				ShaderResourceSet resourceSet;
				resourceSet.Init(pApp, dispatch.m_ShaderInfo, owningGraph.ShaderVersion(dispatch.m_ShaderInfo, dispatch), { shaderStructs });
				auto resourceBindingInstance = shaderResourceInstances.get_or_create(resourceSet, [&](ShaderResourceSet const& resourceInstance) -> castl::shared_ptr<GPUResourceBindingInstance>
				{
					return pApp->NewSubObject_Shared<GPUResourceBindingInstance>(resourceInstance);
				})->second;
				dispatchGPUData.pResourceBindingInstance = resourceBindingInstance.get();
				passLocalBindingInstances.insert(castl::make_pair(resourceSet, resourceBindingInstance));
			}
			addPassShaderInstancesResourcesRWStates(queueType, EShaderTypeMask::eComp, passRWState, passLocalBindingInstances);
		}
		CA_ASSERT_BREAK(transferPassRWStates.size() == owningGraph.GetDataTransfers().size(), "Transfer Pass RW State Size Incompatible");
		for (size_t passID = 0; passID < owningGraph.GetDataTransfers().size(); ++passID)
		{
			auto& transferPass = owningGraph.GetDataTransfers()[passID];
			auto& passRWState = transferPassRWStates[passID];
			castl::unordered_map<ShaderResourceSet, castl::shared_ptr<GPUResourceBindingInstance>> passLocalBindingInstances;
			for (auto& imgWrites : transferPass.m_ImageDataUploads)
			{
				auto descriptor = GetDescriptor(owningGraph, imgWrites.first);
				resourceManager.AddTexture(imgWrites.first, descriptor);
				passRWState.SetImageRWState(imgWrites.first
					, EShaderTypeMask::eNone
					, EResourceUsage::eCopy
					, ShaderCompilerSlang::EShaderResourceAccess::eWriteOnly
					, EGPUQueueType::eDirect
				);
			}
			for (auto const& copy : transferPass.m_ExternalTextureTransfers)
			{
				if (!copy.target.IsValid()) continue;
				resourceManager.AddTexture(copy.target, GetDescriptor(owningGraph, copy.target));
				passRWState.SetImageRWState(copy.target, EShaderTypeMask::eNone,
					EResourceUsage::eCopy, ShaderCompilerSlang::EShaderResourceAccess::eWriteOnly,
					EGPUQueueType::eDirect);
			}
		}
		if (!owningGraph.GetFinalizePass().isEmpty())
		{
			for (auto& img : owningGraph.GetFinalizePass().m_ImageUsages)
			{
				auto descriptor = GetDescriptor(owningGraph, img.first);
				ValidateFinalAccess(img.first, img.second, descriptor);
				resourceManager.AddTexture(img.first, descriptor);
				using Access = ShaderCompilerSlang::EShaderResourceAccess;
				auto finalize = [&](EResourceUsage usage, Access access, EShaderTypeMask stage = EShaderTypeMask::eNone) {
					finalPassRWStates.SetImageRWState(img.first, stage, usage, access, EGPUQueueType::eDirect);
				};
				switch (img.second)
				{
				case ETextureAccessType::eSampled:
				case ETextureAccessType::eSubpassInput:
					finalize(EResourceUsage::eShaderResource, Access::eReadOnly, EShaderTypeMask::eFrag);
					break;
				case ETextureAccessType::eUnorderedAccess:
					finalize(EResourceUsage::eShaderUnorderedAccess, Access::eReadWrite, EShaderTypeMask::eComp);
					break;
				case ETextureAccessType::eTransferSrc:
					finalize(EResourceUsage::eCopy, Access::eReadOnly);
					break;
				case ETextureAccessType::eTransferDst:
					finalize(EResourceUsage::eCopy, Access::eWriteOnly);
					break;
				case ETextureAccessType::eRT:
					if (!IsDepthStencilFormat(descriptor.format))
					{
						finalize(EResourceUsage::eRenderTarget, Access::eReadWrite);
						break;
					}
					[[fallthrough]];
				case ETextureAccessType::eDepthStencil:
					finalize(EResourceUsage::eDepthStencilTarget, Access::eWriteOnly);
					break;
				default:
					CA_LOG_ERR("D3D12 graph stage=description texture={} format={} width={} height={} invalidFinalize={}",
						img.first.GetKey().GetHash(), int(descriptor.format), descriptor.width, descriptor.height, int(img.second));
					throw std::invalid_argument("Invalid D3D12 final texture access");
				}
			}
			for (auto& backBuffer : owningGraph.GetFinalizePass().m_PresentBackBuffers)
			{
				finalPassRWStates.SetImageRWState(backBuffer
					, EShaderTypeMask::eNone
					, EResourceUsage::ePresent
					, ShaderCompilerSlang::EShaderResourceAccess::eUnknown
					, EGPUQueueType::eDirect);
			}
		}
		//将图中的资源注册到m_LocalResourceManager中
		owningGraph.GetBufferManager().Foreach([&](ResourceHandleKeyData const& handleKey
			, auto& desc)
		{
			resourceManager.AddBuffer(handleKey, desc);
		});
		owningGraph.GetImageManager().Foreach([&](ResourceHandleKeyData const& handleKey
			, auto& desc)
		{
			resourceManager.AddTexture(handleKey, desc);
		});

	}

	struct RenderStateBarrier
	{
		ResourceState before;
		ResourceState after;
	};

#ifdef CA_SHADER_LIFETIME_PROBES
#include "AliasProbe.inc"
#endif
	struct CBufferInitializeBarriers
	{
		struct Copy
		{
			BufferHandle page;
			uint64_t offset;
			D3D12ConstantSource const* source;
		};
		castl::vector<Copy> cbufferData;

		void AddCBuffer(BufferHandle const& page, uint64_t offset, D3D12ConstantSource const* source)
		{
			cbufferData.push_back({page, offset, source});
		}

		bool AnyBarrier() const
		{
			return !cbufferData.empty();
		}

		void CbufferInitializeBarriers(ID3D12GraphicsCommandList7* pCommandList
			, D3D12GraphLocalResourceManager& resourceManager
			, castl::vector<D3D12_BUFFER_BARRIER>& beforeBarriers
			, castl::vector<D3D12_BUFFER_BARRIER>& afterBarriers) const
		{
			//CBuffer Barriers
			for (auto const& copy : cbufferData)
			{
				// Each page starts at zero and all its slices have the same acquisition.
				// Only its first slice owns the two whole-resource transitions.
				if (copy.offset) continue;
				BufferHandle const& bufferHandle = copy.page;
				ID3D12Resource* targetBuffer = resourceManager.GetBufferD3D12Resource(bufferHandle);

				D3D12_BUFFER_BARRIER beforeBarrier{};
				beforeBarrier.AccessBefore = D3D12_BARRIER_ACCESS_NO_ACCESS;
				beforeBarrier.AccessAfter = D3D12_BARRIER_ACCESS_COPY_DEST;
				beforeBarrier.SyncBefore = D3D12_BARRIER_SYNC_NONE;
				beforeBarrier.SyncAfter = D3D12_BARRIER_SYNC_COPY;
				beforeBarrier.pResource = targetBuffer;
				beforeBarrier.Offset = 0;
				beforeBarrier.Size = ULLONG_MAX;
				beforeBarriers.push_back(beforeBarrier);

				D3D12_BUFFER_BARRIER afterBarrier{};
				afterBarrier.AccessBefore = D3D12_BARRIER_ACCESS_COPY_DEST;
				afterBarrier.AccessAfter = D3D12_BARRIER_ACCESS_CONSTANT_BUFFER;
				afterBarrier.SyncBefore = D3D12_BARRIER_SYNC_COPY;
				afterBarrier.SyncAfter = D3D12_BARRIER_SYNC_ALL;
				afterBarrier.pResource = targetBuffer;
				afterBarrier.Offset = 0;
				afterBarrier.Size = ULLONG_MAX;
				afterBarriers.push_back(afterBarrier);
			}
		}


		void CBufferCopyInitialize(ID3D12GraphicsCommandList7* pCommandList
			, LinearMemoryManager& linearMemoryManager
			, D3D12GraphLocalResourceManager& resourceManager) const
		{
			//CBuffer Barriers
			for (auto const& copy : cbufferData)
			{
				auto const size = copy.source->GetCBufferSize();
				auto* target = resourceManager.GetBufferD3D12Resource(copy.page);
				auto const destination = ResolveBytes(BoundRange(resourceManager, copy.page, target), target, copy.offset, size);
				LinearMemoryManager::UploadRange upload{};
#ifdef CA_SHADER_LIFETIME_PROBES
				if (constant_probe::exclusive)
					upload = {linearMemoryManager.AllocUploadStagingBuffer(size), 0, size};
				else
#endif
					upload = linearMemoryManager.ReserveConstantUpload(size);
				if (!upload.resource || size != upload.size)
					throw BufferUploadRecordingError("Could not allocate constant buffer staging memory");
				auto const width = upload.resource->GetDesc().Width;
				if (upload.offset > width || size > width - upload.offset || upload.offset + size > SIZE_MAX)
					throw BufferUploadRecordingError("Constant staging range exceeds page");

				D3D12_RANGE const empty{0, 0};
				D3D12_RANGE const written{SIZE_T(upload.offset), SIZE_T(upload.offset + size)};
				void* mapped = nullptr;
#ifdef CA_SHADER_LIFETIME_PROBES
				if (constant_probe::failMap.exchange(false))
				{
					GS_EVENT("cfault stage=2");
					ThrowIfFailed(E_FAIL);
				}
#endif
				ThrowIfFailed(upload.resource->Map(0, &empty, &mapped));
				try
				{
					if (!mapped) throw BufferUploadRecordingError("Could not map constant buffer staging memory");
					copy.source->Upload({static_cast<unsigned char*>(mapped) + written.Begin, SIZE_T(size)});
				}
				catch (...)
				{
					upload.resource->Unmap(0, &written);
					throw;
				}
				upload.resource->Unmap(0, &written);
				GS_EVENT("cbmap snap=%llu src=%llu begin=%llu end=%llu",
					gs_trace::id(copy.source), gs_trace::id(upload.resource), gs_trace::id(written.Begin), gs_trace::id(written.End));
				pCommandList->CopyBufferRegion(target, destination, upload.resource, upload.offset, size);
				GS_BIND(pCommandList, resourceManager, copy.page, target, EResourceUsage::eCopy, true, destination, size);
#ifdef CA_SHADER_LIFETIME_PROBES
				GS_EVENT("cbcopy cmd=%llu batch=%u snap=%llu src=%llu offset=%llu res=%llu dst=%llu size=%llu width=%llu base=%llu",
					gs_trace::id(pCommandList), traceBatch, gs_trace::id(copy.source), gs_trace::id(upload.resource),
					gs_trace::id(upload.offset), gs_trace::id(target), gs_trace::id(destination), gs_trace::id(size),
					gs_trace::id(target->GetDesc().Width), gs_trace::id(target->GetGPUVirtualAddress()));
				alias_probe::Record(pCommandList, "ccopy", target, copy.source, destination, size);
				if (alias_probe::Mode("record")) throw BufferUploadRecordingError("Injected alias recording failure");
#endif
			}
		}


		void ExecuteCBufferInitializationBarriers(ID3D12GraphicsCommandList7* pCommandList
			, LinearMemoryManager& linearMemoryManager
			, D3D12GraphLocalResourceManager& resourceManager) const
		{
			//CBuffer Barriers
			if (!cbufferData.empty())
			{
				castl::vector<D3D12_BUFFER_BARRIER> toCopyDestBarriers;
				castl::vector<D3D12_BUFFER_BARRIER> toCBufferBarriers;
				CbufferInitializeBarriers(pCommandList, resourceManager, toCopyDestBarriers, toCBufferBarriers);

				//none->copyDest
				CD3DX12_BARRIER_GROUP toCopyDestBarrierGroup(toCopyDestBarriers.size(), toCopyDestBarriers.data());
				pCommandList->Barrier(1, &toCopyDestBarrierGroup);
#ifdef CA_SHADER_LIFETIME_PROBES
				for (auto const& b : toCopyDestBarriers)
				{
					TraceBarrier(pCommandList, b);
					alias_probe::Record(pCommandList, "cbegin", b.pResource);
				}
#endif

				CBufferCopyInitialize(pCommandList, linearMemoryManager, resourceManager);

				//copyDest->CBuffer
				CD3DX12_BARRIER_GROUP toCBufferBarrierGroup(toCBufferBarriers.size(), toCBufferBarriers.data());
				pCommandList->Barrier(1, &toCBufferBarrierGroup);
#ifdef CA_SHADER_LIFETIME_PROBES
				for (auto const& b : toCBufferBarriers)
				{
					TraceBarrier(pCommandList, b);
					alias_probe::Record(pCommandList, "cend", b.pResource);
				}
#endif
			}
		}


	};

#ifdef CA_SHADER_LIFETIME_PROBES
#include "BufferSplitProbe.inc"
#endif
	struct RenderStateBarriers
	{
		// One full memory dependency covers all buffer handoffs at this point.
		bool global = false;
		void AddGlobalBarrier() { global = true; }
		castl::vector<castl::pair<ImageHandle, D3D12_TEXTURE_BARRIER>> imageBarriers;
		castl::vector<castl::pair<BufferHandle, D3D12_BUFFER_BARRIER>> bufferBarriers;
		void AddImageBarrier(ImageHandle const& handle, D3D12_TEXTURE_BARRIER const& barrier)
		{
			imageBarriers.push_back(castl::make_pair(handle, barrier));
		}
		void AddBufferBarrier(BufferHandle const& handle, D3D12_BUFFER_BARRIER const& barrier)
		{
			bufferBarriers.push_back(castl::make_pair(handle, barrier));
		}
		bool IsEmpty() const
		{
			return !global && imageBarriers.empty() && bufferBarriers.empty();
		}
		bool AnyBarrier() const
		{
			return !IsEmpty();
		}

		void ExecuteBarriers(ID3D12GraphicsCommandList7* pCommandList) const
		{
			if (!global && imageBarriers.empty() && bufferBarriers.size() == 1)
			{
				auto barrier = bufferBarriers.front().second;
				CD3DX12_BARRIER_GROUP group(1, &barrier);
				pCommandList->Barrier(1, &group);
#ifdef CA_SHADER_LIFETIME_PROBES
				TraceBarrier(pCommandList, barrier);
				split_probe::Record(pCommandList, split_probe::Kind::Barrier, barrier.pResource, barrier);
				alias_probe::Record(pCommandList, "buffer", barrier.pResource);
#endif
				return;
			}
			if (global)
			{
				D3D12_GLOBAL_BARRIER flush{D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_ALL,
					D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_COMMON};
				CD3DX12_BARRIER_GROUP group(1, &flush);
				pCommandList->Barrier(1, &group);
#ifdef CA_SHADER_LIFETIME_PROBES
				GS_EVENT("barrier cmd=%llu res=0 src=%llu dst=%llu before=%llu after=%llu batch=%u seq=%u kind=0",
					gs_trace::id(pCommandList), gs_trace::id(flush.SyncBefore), gs_trace::id(flush.SyncAfter),
					gs_trace::id(flush.AccessBefore), gs_trace::id(flush.AccessAfter), traceBatch, ++traceOrder);
				alias_probe::Record(pCommandList, "global");
#endif
			}
			castl::vector<D3D12_BARRIER_GROUP> barrierGroups;
			castl::vector<D3D12_TEXTURE_BARRIER> images;
			for (auto& aquireImageBarriers : imageBarriers)
			{
				images.push_back(aquireImageBarriers.second);
			}
			if (!images.empty())
			{
				CD3DX12_BARRIER_GROUP imageBarrierGroup(images.size(), images.data());
				barrierGroups.push_back(imageBarrierGroup);
			}
			castl::vector<D3D12_BUFFER_BARRIER> buffers;

			for (auto& aquireBufferBarriers : bufferBarriers)
			{
				buffers.push_back(aquireBufferBarriers.second);
			}
			if (!buffers.empty())
			{
				CD3DX12_BARRIER_GROUP bufferBarrierGroup(buffers.size(), buffers.data());
				barrierGroups.push_back(bufferBarrierGroup);
			}
			if (!barrierGroups.empty())
			{
				pCommandList->Barrier(barrierGroups.size(), barrierGroups.data());
#ifdef CA_SHADER_LIFETIME_PROBES
				for (auto const& b : images)
				{
					GS_EVENT("barrier cmd=%llu res=%llu src=%llu dst=%llu before=%llu after=%llu batch=%u seq=%u kind=2 old=%llu new=%llu flags=%u mip=%u mips=%u layer=%u layers=%u plane=%u planes=%u",
						gs_trace::id(pCommandList), gs_trace::id(b.pResource), gs_trace::id(uint32_t(b.SyncBefore)), gs_trace::id(uint32_t(b.SyncAfter)),
						gs_trace::id(uint32_t(b.AccessBefore)), gs_trace::id(uint32_t(b.AccessAfter)), traceBatch, ++traceOrder,
						gs_trace::id(uint32_t(b.LayoutBefore)), gs_trace::id(uint32_t(b.LayoutAfter)), static_cast<unsigned>(b.Flags),
						b.Subresources.IndexOrFirstMipLevel, b.Subresources.NumMipLevels, b.Subresources.FirstArraySlice,
						b.Subresources.NumArraySlices, b.Subresources.FirstPlane, b.Subresources.NumPlanes);
					alias_probe::Record(pCommandList, b.LayoutBefore == D3D12_BARRIER_LAYOUT_UNDEFINED ?
						"activate" : "layout", b.pResource);
				}
				for (auto const& b : buffers)
				{
					TraceBarrier(pCommandList, b);
					split_probe::Record(pCommandList, split_probe::Kind::Barrier, b.pResource, b);
					alias_probe::Record(pCommandList, "buffer", b.pResource);
				}
#endif
			}
		}

	};

	//struct GPUFinalizeBatch
	//{
	//	RenderStateBarriers finalizeBarriers;

	//	void ExecuteFinalizeBarriers(ID3D12GraphicsCommandList7* pCommandList) const
	//	{
	//		castl::vector<D3D12_BARRIER_GROUP> barrierGroups;
	//		castl::vector<D3D12_TEXTURE_BARRIER> imageBarriers;
	//		for (auto& aquireImageBarriers : finalizeBarriers.imageBarriers)
	//		{
	//			imageBarriers.push_back(aquireImageBarriers.second);
	//		}
	//		if (!imageBarriers.empty())
	//		{
	//			CD3DX12_BARRIER_GROUP imageBarrierGroup(imageBarriers.size(), imageBarriers.data());
	//			barrierGroups.push_back(imageBarrierGroup);
	//		}
	//		castl::vector<D3D12_BUFFER_BARRIER> bufferBarriers;

	//		for (auto& aquireBufferBarriers : finalizeBarriers.bufferBarriers)
	//		{
	//			bufferBarriers.push_back(aquireBufferBarriers.second);
	//		}
	//		if (!bufferBarriers.empty())
	//		{
	//			CD3DX12_BARRIER_GROUP bufferBarrierGroup(bufferBarriers.size(), bufferBarriers.data());
	//			barrierGroups.push_back(bufferBarrierGroup);
	//		}
	//		if (!barrierGroups.empty())
	//		{
	//			pCommandList->Barrier(barrierGroups.size(), barrierGroups.data());
	//		}
	//	}

	//};

	struct GPUExecutionBatch
	{
		std::vector<uint32_t> rasterPassRefs;
		std::vector<uint32_t> computePassRefs;
		std::vector<uint32_t> transferPassRefs;
		std::map<CommandPosition, RenderStateBarriers> commandBarriers;
		void ExecuteBefore(CommandPosition position, ID3D12GraphicsCommandList7* list) const
		{
			auto it = commandBarriers.find(position);
			if (it != commandBarriers.end()) it->second.ExecuteBarriers(list);
		}
		bool hasFinalizePass = false;
		//General Direct Queue Aquire/Release Barriers，Do Barriers For Both Direct And Compute Queue
		RenderStateBarriers aquireBarriers;
		//bool aquireForDirectAndComputeQueues;
		RenderStateBarriers releaseBarriers;
		//bool releaseForDirectAndComputeQueues;

		RenderStateBarriers computeAquireBarriers;
		RenderStateBarriers computeReleaseBarriers;

		CBufferInitializeBarriers cbufferBarriers;
		CBufferInitializeBarriers computeCBufferBarriers;


		PassRWState batchRWStates;
		bool anyComputeQueueOperations;
		bool orderedTransfer = false;
		bool aliasBoundary = false;
		RenderStateBarriers directHandoff, computeHandoff;

		bool StartsRange() const
		{
			return aliasBoundary || directWaitComputePoint || computeWaitDirectPoint ||
				!computeWaitingDirectBatches.empty() || !directWaitingComputeBatches.empty();
		}

		//QueueFenceSyncPoint
		EGPUQueueTypeFlags aquireBarriersEmitFenceQueues = EGPUQueueType::eNone;
		EGPUQueueTypeFlags bodyCommandsEmitFenceQueues = EGPUQueueType::eNone;
		EGPUQueueTypeFlags releaseBarriersEmitFenceQueues = EGPUQueueType::eNone;

		uint64_t directWaitComputePoint = 0;
		uint64_t computeWaitDirectPoint = 0;
		uint64_t releaseDirectWaitCompute = 0;
		uint64_t releaseComputeWaitDirect = 0;
		castl::set<uint32_t> computeWaitingDirectBatches;
		castl::set<uint32_t> directWaitingComputeBatches;

		RenderStateBarriers& GetReleaseBarriers(bool computeLocal)
		{
			return computeLocal ? computeReleaseBarriers : releaseBarriers;
		}

		RenderStateBarriers& GetAquireBarriers(bool computeLocal)
		{
			return computeLocal ? computeAquireBarriers : aquireBarriers;
		}

		RenderStateBarriers& GetReleaseBarriers(EGPUQueueTypeFlags queueFlags)
		{
			if (queueFlags == EGPUQueueType::eCompute)
				return computeReleaseBarriers;
			return releaseBarriers;
		}

		RenderStateBarriers& GetAquireBarriers(EGPUQueueTypeFlags queueFlags)
		{
			if (queueFlags == EGPUQueueType::eCompute)
				return computeAquireBarriers;
			return aquireBarriers;
		}

		CBufferInitializeBarriers& GetCBufferBarriers(EGPUQueueTypeFlags queueFlags)
		{
			if (queueFlags == EGPUQueueType::eCompute)
				return computeCBufferBarriers;
			return cbufferBarriers;
		}
	};



	void BuildDependencyFreeBatchs(GPUGraph const& owningGraph,
		//D3D12GPUGraphExecutor& executor,
		castl::vector<PassRWState> const& rasterPassRWStates,
		castl::vector<PassRWState> const& computePassRWStates,
		castl::vector<PassRWState> const& transferPassRWStates,
		PassRWState const& finalPassRWStates,
		castl::vector<GPUExecutionBatch>& outExecutionBatchs
	)
	{
		using EGraphStageType = GPUGraph::EGraphStageType;
		bool hasFinalBatch = !owningGraph.GetFinalizePass().isEmpty();
		auto& stages = owningGraph.GetGraphStages();
		CA_ASSERT_BREAK(stages.size() == (rasterPassRWStates.size() + computePassRWStates.size() + transferPassRWStates.size()), "Graph Nodes Size Not Equal");
		size_t stageCount = stages.size() + (hasFinalBatch ? 1 : 0);
		castl::vector<PassDependency> passDeps;
		passDeps.reserve(stageCount);
		castl::list<PassDependency*> pendingDependencies;
		size_t stageID = 0;
		for (stageID; stageID < owningGraph.GetGraphStages().size(); ++stageID)
		{
			auto stage = owningGraph.GetGraphStages()[stageID];
			auto passID = owningGraph.GetPassIndices()[stageID];
			switch (stage)
			{
			case EGraphStageType::eRenderPass:
				passDeps.emplace_back(rasterPassRWStates[passID], passID, stage);
				break;
			case EGraphStageType::eComputePass:
				passDeps.emplace_back(computePassRWStates[passID], passID, stage);
				break;
			case EGraphStageType::eTransferPass:
				passDeps.emplace_back(transferPassRWStates[passID], passID, stage);
				passDeps.back().orderedTransfer = !owningGraph.GetDataTransfers()[passID].m_ExternalTextureTransfers.empty();
				break;
			}
			pendingDependencies.push_back(&passDeps.back());
		}

		if (!owningGraph.GetFinalizePass().isEmpty())
		{
			passDeps.emplace_back(finalPassRWStates, 0, EGraphStageType::eFinalPass);
			pendingDependencies.push_back(&passDeps.back());
		}

		for (size_t prevPass = 0; prevPass < passDeps.size(); ++prevPass)
		{
			for (size_t latterPass = prevPass + 1; latterPass < passDeps.size(); ++latterPass)
			{
				passDeps[prevPass].CheckAddSuccessor(&passDeps[latterPass]);
			}
		}
		while (!pendingDependencies.empty())
		{
			GPUExecutionBatch& newBatch = outExecutionBatchs.emplace_back();
			newBatch.anyComputeQueueOperations = false;
			std::vector<PassDependency*> passFreeDeps;
			auto depItr = pendingDependencies.begin();
			while (depItr != pendingDependencies.end())
			{
				PassDependency* dep = *depItr;
				if (dep->DepsFree())
				{
					depItr = pendingDependencies.erase(depItr);
					passFreeDeps.push_back(dep);
					//add to newPass
					newBatch.batchRWStates.Append(dep->rwState);
					switch (dep->passType)
					{
					case EGraphStageType::eRenderPass:
						newBatch.rasterPassRefs.push_back(dep->passID);
						break;
					case EGraphStageType::eComputePass:
						{
							newBatch.anyComputeQueueOperations = newBatch.anyComputeQueueOperations || owningGraph.GetComputePasses()[dep->passID].asyncCompute;
							newBatch.computePassRefs.push_back(dep->passID);
						}
						break;
					case EGraphStageType::eTransferPass:
						newBatch.transferPassRefs.push_back(dep->passID);
						newBatch.orderedTransfer |= dep->orderedTransfer;
						break;
					case EGraphStageType::eFinalPass:
						newBatch.hasFinalizePass = true;
						break;
					}
				}
				else
				{
					++depItr;
				}
			}
			for (PassDependency* dep : passFreeDeps)
			{
				dep->RemoveSelfDeps();
			}
		}

		////Add Finalize Batch Here
		//bool NeedFinalizeBatch = !owningGraph.GetPresentBackBuffers().empty();
		//if (NeedFinalizeBatch)
		//{
		//	GPUExecutionBatch& newBatch = outExecutionBatchs.emplace_back();
		//	newBatch.anyComputeQueueOperations = false;
		//	for (auto& backBuffer : owningGraph.GetPresentBackBuffers())
		//	{
		//		newBatch.batchRWStates.SetImageRWState(backBuffer
		//			, EShaderTypeMask::eNone
		//			, EResourceUsage::ePresent
		//			, ShaderCompilerSlang::EShaderResourceAccess::eUnknown
		//			, EGPUQueueType::eDirect);
		//	}
		//}
	}

	void ApplyExternalResourceStates(GPUGraph const& owningGraph, castl::unordered_map<ImageHandle, ResourceUsageRangeData>& imageRanges,
		castl::unordered_map<BufferHandle, ResourceUsageRangeData>& bufferRanges)
	{
		for (auto pair : imageRanges)
		{
			auto&& [image, resourceUsageRange] = pair;
			if (!image.IsIntternal())
			{
				CA_ASSERT_BREAK(!resourceUsageRange.states.empty(), "Image {} Has Empty States", image.GetName());
				auto& lastState = resourceUsageRange.states.back();
				switch (image.GetType())
				{
				case ImageHandle::ImageType::External:
				{
					auto texturePtr = image.GetTexturePtr<D3DImageObject>();
					texturePtr->ApplyResourceState(lastState.state);
					break;
				}
				case ImageHandle::ImageType::Backbuffer:
				{
					WindowContext* pWindow = image.GetWindowPtr<WindowContext>();
					pWindow->ApplyCurrentBackBufferResourceState(lastState.state);
					break;
				}
				}
			}
		}

		//for (auto& backBufferImage : owningGraph.GetFinalizePass().m_PresentBackBuffers)
		//{
		//	WindowContext* pWindow = backBufferImage.GetWindowPtr<WindowContext>();
		//	pWindow->ApplyCurrentBackBufferResourceState(ResourceState::PresentState());
		//}

		for (auto const& pair : bufferRanges)
		{
			auto&& [buffer, resourceUsageRange] = pair;
			if (!buffer.IsIntternal())
			{
				CA_ASSERT_BREAK(!resourceUsageRange.states.empty(), "Buffer {} Has Empty States", buffer.GetName());
				auto& lastState = resourceUsageRange.states.back();
				switch (buffer.GetType())
				{
				case BufferHandle::BufferType::External:
				{
					auto bufPtr = buffer.GetBufferPtr<D3DBufferObject>();
					bufPtr->ApplyResourceState(lastState.state);
					break;
				}
				}
			}
		}



	}

	void BuildResourceUsageRanges(castl::unordered_map<ImageHandle, ResourceUsageRangeData>& imageRanges,
		castl::unordered_map<BufferHandle, ResourceUsageRangeData>& bufferRanges,
		castl::unordered_map<D3D12ConstantSource const*, CBufferUsageData>& cbufferRanges,
		castl::vector<GPUExecutionBatch> const& executionBatchs
	)
	{
		for (uint32_t batchID = 0; batchID < executionBatchs.size(); ++batchID)
		{
			auto& batch = executionBatchs[batchID];
			auto& rwStates = batch.batchRWStates;
			for (auto& imageRWState : rwStates.imageRWStates)
			{
				imageRanges[imageRWState.first].Expand(batchID, imageRWState.second);
			}
			for (auto& bufferRWState : rwStates.bufferRWStates)
			{
				auto& uses = bufferRanges[bufferRWState.first];
				auto sequence = rwStates.orderedBuffers.find(bufferRWState.first);
				if (sequence == rwStates.orderedBuffers.end())
					uses.Expand(batchID, bufferRWState.second);
				else
					for (auto const& step : sequence->second) uses.Expand(batchID, step.state);
			}
			for (auto cbufferStruct : rwStates.cBufferUsageStates)
			{
				cbufferRanges[cbufferStruct.first].Encapsule(batchID, cbufferStruct.second);
			}
		}
	}

	void BuildPipelineStates(RenderBackend_D3D12* app
		, GPUGraph const& owningGraph
		, D3D12GraphLocalResourceManager const& resourceManager
		, castl::vector<RenderPassGPUData>& inoutRasterPassObjects
		, castl::vector<ComputePassGPUData>& inoutComputePassObjects
	)
	{
		//Raster Passes
		{
			auto& renderPasses = owningGraph.GetRenderPasses();
			CA_ASSERT_BREAK(renderPasses.size() == inoutRasterPassObjects.size(), "rasterPass Data Length Not Equal");
			for (size_t passID = 0; passID < renderPasses.size(); ++passID)
			{
				auto& rasterPass = renderPasses[passID];
				auto& rasterPassData = inoutRasterPassObjects[passID];

				GPUTextureDescriptor desc = GetDescriptor(owningGraph, rasterPass.GetAttachments()[0]);
				cacore::HashObj<ViewRectData> passLevelViewport = ViewRectData{
					0,0,
					static_cast<int>(desc.width),
					static_cast<int>(desc.height)
				};
				cacore::HashObj<ViewRectData> passLevelSissors = passLevelViewport;

				auto& attachments = rasterPass.GetAttachments();
				CA_ASSERT_BREAK(rasterPass.GetDrawCallBatches().size() == rasterPassData.drawcallBatchs.size(), "drawcall batch Data Length Not Equal");
				for (size_t batchID = 0; batchID < rasterPass.GetDrawCallBatches().size(); ++batchID)
				{
					auto& batch = rasterPass.GetDrawCallBatches()[batchID];
					if (batch.m_DrawCalls.empty()) continue;
					auto& batchData = rasterPassData.drawcallBatchs[batchID];

					auto& batchLevelViewport = cacore::HashObj<ViewRectData>::SelectIfValid(batch.m_ViewPort, passLevelViewport);
					auto& batchLevelSissor = cacore::HashObj<ViewRectData>::SelectIfValid(batch.m_Sissor, passLevelSissors);

					PipelineDescData batchLevelDescData = PipelineDescData::CombindDescData(
						rasterPass.GetPipelineStates()
						, batch.GetPipelineStates());
					auto version = owningGraph.ShaderVersion(batchLevelDescData.m_ShaderInfo, batch);
					GPUPipelineStateKey pipelineStateKey;
					pipelineStateKey.Init(std::move(batchData.inputs)
						, batchLevelDescData
						, attachments
						, rasterPass.GetDepthAttachmentIndex()
						, resourceManager);

					batchData.pipelineInstances = app->GetRasterPipeline(version, pipelineStateKey);
					batchData.topology = ETopologyToD3D12Topology(batchLevelDescData.m_InputAssemblyStates->topology);

					CA_ASSERT_BREAK(batchData.drawcalls.size() == batch.m_DrawCalls.size(), "Drawcall Size Incompatible");
					for (size_t drawcallID = 0; drawcallID < batch.m_DrawCalls.size(); ++drawcallID)
					{
						auto& drawcall = batch.m_DrawCalls[drawcallID];
						auto& drawcallData = batchData.drawcalls[drawcallID];

						auto& drawcallLevelViewport = cacore::HashObj<ViewRectData>::SelectIfValid(drawcall.GetViewPort(), batchLevelViewport);
						auto& drawcallLevelSissor = cacore::HashObj<ViewRectData>::SelectIfValid(drawcall.GetScissor(), batchLevelSissor);

						drawcallData.defaultViewport = ViewRectDataToD3D12Viewport(drawcallLevelViewport.Get());
						drawcallData.defaultSissors = ViewRectDataToD3D12Rect(drawcallLevelSissor.Get());
					}
				}
			}
		}

		//Compute Passes
		{
			auto& computePasses = owningGraph.GetComputePasses();
			CA_ASSERT_BREAK(computePasses.size() == inoutComputePassObjects.size(), "computePass Data Length Not Equal");
			for (size_t passID = 0; passID < computePasses.size(); ++passID)
			{
				auto& computePass = computePasses[passID];
				auto& computePassData = inoutComputePassObjects[passID];
				CA_ASSERT_BREAK(computePass.dispatchs.size() == computePassData.dispatchs.size(), "dispatch Data Length Not Equal");
				for (size_t dispatchID = 0; dispatchID < computePass.dispatchs.size(); ++dispatchID)
				{
					auto& dispatch = computePass.dispatchs[dispatchID];
					auto& dispatchData = computePassData.dispatchs[dispatchID];

					auto version = owningGraph.ShaderVersion(dispatch.m_ShaderInfo, dispatch);
					dispatchData.pipelineInstances = app->GetComputePipeline(version, dispatch.m_ShaderInfo, dispatch.kernelName);
				}
			}
		}

	}

	#include "PhysicalBufferPlan.inc"

	struct ExternalGraphAccess
	{
		GPUResourceAccess* access;
#ifdef CA_SHADER_LIFETIME_PROBES
		ID3D12Resource* native = nullptr;
		unsigned long long object = 0;
#endif
		EGPUQueueTypeFlags writers;
		EGPUQueueTypeFlags readers;
	};

	static bool CompatibleExternalReads(ResourceState const& before, ResourceState const& after)
	{
		if (!before.ReadOnly() || !after.ReadOnly()) return false;
		auto const oldBarrier = DetermineResourceBarrierUsageStates(before);
		auto const newBarrier = DetermineResourceBarrierUsageStates(after);
		return oldBarrier.accessState == newBarrier.accessState
			&& oldBarrier.queueLocalLayoutState == newBarrier.queueLocalLayoutState;
	}

	// Only a read state established before this graph can be used without
	// ordering another queue behind the first use. Keep each real reader's
	// incoming waits and publication, then join their stages/queues at the
	// last read for the next transition (or the exported final state).
	static size_t JoinReadyBufferReaders(ResourceUsageRangeData& uses, ResourceState const& cached)
	{
		auto& states = uses.states;
		if (states.size() < 2 || !CompatibleExternalReads(cached, states.front().state)) return 0;
		auto joined = states.front().state;
		size_t count = 1;
		while (count < states.size() && CompatibleExternalReads(cached, states[count].state))
		{
			joined.Combine(states[count].state);
			++count;
		}
		if (count < 2 || !joined.isSharedBetweenQueues()) return 0;
		// An in-pass command edge must retain its actual producer and index.
		if (count < states.size() && states[count].batchID == states[count - 1].batchID) return 0;
		states[count - 1].state = joined;
		return count;
	}

	static void WaitForExternalAccess(GPUExecutionBatch& batch, EGPUQueueTypeFlags queues,
		GPUCompletionSet const& points)
	{
		if (queues & EGPUQueueType::eDirect)
			batch.directWaitComputePoint = (std::max)(batch.directWaitComputePoint, points.Value(EGPUQueueType::eCompute));
		if (queues & EGPUQueueType::eCompute)
			batch.computeWaitDirectPoint = (std::max)(batch.computeWaitDirectPoint, points.Value(EGPUQueueType::eDirect));
	}

	static GPUCompletionSet TrackExternalAccess(GPUResourceAccess& access, ResourceState const& cachedState,
		ResourceUsageRangeData const& uses, castl::vector<GPUExecutionBatch>& batches,
		castl::vector<ExternalGraphAccess>& tracked)
	{
		auto const writer = access.Dependencies(false);
		auto const all = access.Dependencies(true);
		ExternalGraphAccess record{};
		record.access = &access;
		uint64_t directWait = 0;
		uint64_t computeWait = 0;
		auto const* previous = &cachedState;
		for (auto const& use : uses.states)
		{
			bool const conflicts = !CompatibleExternalReads(*previous, use.state);
			// A visibility transition must itself be visible before a reader
			// on another queue can rely on the established state.
			if (conflicts)
			{
				// Earlier writers and readers are covered by this conflict's
				// same-queue order or intra-graph waits and barriers.
				record.writers = use.state.queueTypes;
				record.readers = EGPUQueueType::eNone;
			}
			else record.readers |= use.state.queueTypes;

			auto const& required = conflicts ? all : writer;
			auto& batch = batches[use.batchID];
			if (use.state.hasDirectQueue() && required.Value(EGPUQueueType::eCompute) > directWait)
			{
				directWait = required.Value(EGPUQueueType::eCompute);
				WaitForExternalAccess(batch, EGPUQueueType::eDirect, required);
			}
			if (use.state.hasComputeQueue() && required.Value(EGPUQueueType::eDirect) > computeWait)
			{
				computeWait = required.Value(EGPUQueueType::eDirect);
				WaitForExternalAccess(batch, EGPUQueueType::eCompute, required);
			}
			previous = &use.state;
		}
		tracked.push_back(record);
		// An initial layout release must cover earlier readers as well as the
		// writer. Its local fence is consumed by the new queue before use.
		return all;
	}

	static void PublishExternalAccess(castl::vector<ExternalGraphAccess> const& tracked, GPUCompletionSet const& points)
	{
		// Global queue timelines are signaled at the graph tail. Earlier
		// intra-graph signals belong to slot-local fences and cannot be
		// published as points on these timelines.
		for (auto const& item : tracked)
		{
			auto publish = [&](EGPUQueueTypeFlags queues, bool conflicts)
			{
				GPUCompletionSet use;
				use.owner = points.owner;
				use.generation = points.generation;
				for (auto queue : { EGPUQueueType::eDirect, EGPUQueueType::eCompute })
					if (queues & queue) use.Add({ queue, points.Value(queue) });
				if (use.Empty()) return;
				item.access->Publish(conflicts, use);
				graph_dependency::Publish(item.access, use);
#ifdef CA_SHADER_LIFETIME_PROBES
				for (auto queue : { EGPUQueueType::eDirect, EGPUQueueType::eCompute })
					if (auto const value = use.Value(queue); value && item.native)
						GS_EVENT("publish obj=%llu res=%llu q=%u value=%llu gen=%llu write=%u",
							item.object, gs_trace::id(item.native), static_cast<unsigned>(queue),
							gs_trace::id(value), gs_trace::id(use.generation), unsigned(conflicts));
#endif
			};

			publish(item.writers, true);
			// A tail signal on a writer queue already covers later reads
			// queued there. Other readers must remain independent until a write.
			publish(item.readers & ~item.writers, false);
		}
	}

#ifdef CA_SHADER_LIFETIME_PROBES
#include "PhysicalBufferProbe.inc"
#endif

	static bool NeedsInitialQueueRelease(ResourceState const& before, ResourceState const& after)
	{
		return !before.isUndefined() && !CompatibleExternalReads(before, after)
			&& ((before.hasComputeQueue() && after.hasDirectQueue())
				|| (before.hasDirectQueue() && after.hasComputeQueue()));
	}

	static void ScheduleInitialQueueRelease(GPUExecutionBatch& release, GPUExecutionBatch& acquire,
		ResourceState const& before, ResourceState const& after, GPUCompletionSet const& dependencies,
		uint32_t producer = 0)
	{
		auto const source = before.isComputeQueueLocal() ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
		if (!producer) WaitForExternalAccess(release, source, dependencies);
		else if (source == EGPUQueueType::eDirect)
			release.releaseDirectWaitCompute = (std::max)(release.releaseDirectWaitCompute, dependencies.Value(EGPUQueueType::eCompute));
		else
			release.releaseComputeWaitDirect = (std::max)(release.releaseComputeWaitDirect, dependencies.Value(EGPUQueueType::eDirect));
		release.releaseBarriersEmitFenceQueues |= source;
		if (source == EGPUQueueType::eDirect && after.hasComputeQueue())
			acquire.computeWaitingDirectBatches.insert(producer);
		if (source == EGPUQueueType::eCompute && after.hasDirectQueue())
			acquire.directWaitingComputeBatches.insert(producer);
		if (after.isSharedBetweenQueues())
			acquire.aquireBarriersEmitFenceQueues |= EGPUQueueType::eDirect;
	}

	struct PendingTextureSplit
	{
		int producer, consumer;
		EGPUQueueTypeFlags queue;
		ImageHandle handle;
		D3D12_TEXTURE_BARRIER transition;
	};

	struct PendingBufferSplit
	{
		int producer, consumer;
		EGPUQueueTypeFlags queue;
		BufferHandle handle;
		D3D12_BUFFER_BARRIER transition;
	};

	// Queue compatibility describes legal usages, not execution order.
	static bool SameSingleQueue(EGPUQueueTypeFlags before, EGPUQueueTypeFlags after)
	{
		return before == after && (before == EGPUQueueType::eDirect || before == EGPUQueueType::eCompute);
	}

	// Match CollectCommands from the producer release to the consumer acquire.
	// A signal ends a combined range. An external wait starts a fresh range.
	static bool CanSplitInRange(castl::vector<GPUExecutionBatch> const& batches, int from, int to)
	{
		if (to <= from + 1) return false;
		for (int i = from; i < to; ++i)
		{
			auto const& batch = batches[i];
			auto const& next = batches[i + 1];
			if (batch.releaseBarriersEmitFenceQueues != EGPUQueueType::eNone ||
				next.StartsRange() || next.directHandoff.AnyBarrier() || next.computeHandoff.AnyBarrier() ||
				(i != from && (batch.aquireBarriersEmitFenceQueues != EGPUQueueType::eNone ||
					batch.bodyCommandsEmitFenceQueues != EGPUQueueType::eNone)))
				return false;
		}
		return true;
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	extern "C" __declspec(dllexport) bool TestBufferSplitEligibility()
	{
		auto const direct = EGPUQueueType::eDirect;
		auto const compute = EGPUQueueType::eCompute;
		castl::vector<GPUExecutionBatch> batches(3);
		if (!SameSingleQueue(direct, direct) || !SameSingleQueue(compute, compute) ||
			SameSingleQueue(direct, compute) || SameSingleQueue(compute, direct) ||
			SameSingleQueue(direct | compute, direct | compute) || !CanSplitInRange(batches, 0, 2))
			return false;
		batches[1].bodyCommandsEmitFenceQueues = compute;
		if (CanSplitInRange(batches, 0, 2)) return false;
		batches[1].bodyCommandsEmitFenceQueues = EGPUQueueType::eNone;
		batches[2].directWaitComputePoint = 1;
		return !CanSplitInRange(batches, 0, 2);
	}
#endif

	static void ResolveBufferSplits(castl::vector<GPUExecutionBatch>& batches,
		castl::vector<PendingBufferSplit> const& candidates)
	{
		for (auto const& candidate : candidates)
		{
			auto acquire = candidate.transition;
			if (CanSplitInRange(batches, candidate.producer, candidate.consumer))
			{
				auto release = candidate.transition;
				release.SyncAfter = D3D12_BARRIER_SYNC_SPLIT;
				acquire.SyncBefore = D3D12_BARRIER_SYNC_SPLIT;
				batches[candidate.producer].GetReleaseBarriers(candidate.queue).AddBufferBarrier(candidate.handle, release);
			}
			batches[candidate.consumer].GetAquireBarriers(candidate.queue).AddBufferBarrier(candidate.handle, acquire);
		}
	}

	static D3D12_RENDER_PASS_DEPTH_STENCIL_DESC DepthAttachment(DXGI_FORMAT format, AttachmentConfig const& config)
	{
		D3D12_RENDER_PASS_DEPTH_STENCIL_DESC desc{};
		desc.DepthBeginningAccess.Type = EAttachmentLoadOpToD3D12RenderPassBeginAccess(config.loadOp);
		desc.DepthEndingAccess.Type = EAttachmentStoreOpToD3D12RenderPassEndAccess(config.storeOp);
		if (config.loadOp == EAttachmentLoadOp::eClear)
		{
			auto& clear = desc.DepthBeginningAccess.Clear.ClearValue;
			clear.Format = format;
			TranslateClearDepthStencil(config.clearValue, clear.DepthStencil);
		}
		if (format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT || format == DXGI_FORMAT_D24_UNORM_S8_UINT)
		{
			desc.StencilBeginningAccess = desc.DepthBeginningAccess;
			desc.StencilEndingAccess = desc.DepthEndingAccess;
		}
		else
		{
			desc.StencilBeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_NO_ACCESS;
			desc.StencilEndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_NO_ACCESS;
		}
		return desc;
	}

#include "GraphAliasExecution.inc"
#ifdef CA_SHADER_LIFETIME_PROBES
#include "AliasPlanTest.inc"
#endif

	void PrepareBatchResourceBarriers(GPUGraph const& owningGraph
		//, GPUFinalizeBatch& finalizeBatch
		, castl::vector<GPUExecutionBatch>& executionBatchs
		, castl::unordered_map<ImageHandle, ResourceUsageRangeData>& imageLifetimes
		, castl::unordered_map<BufferHandle, ResourceUsageRangeData>& bufferLifetimes
		, castl::unordered_map<D3D12ConstantSource const*, CBufferUsageData> const& cbufferLifetimes
		, GPUConstantBufferManager& constantBufferManager
		, D3D12GraphLocalResourceManager& resourceManager
		, castl::vector<ExternalGraphAccess>& trackedAccesses
		, castl::vector<PendingBufferSplit>& bufferSplits
		, castl::vector<PendingTextureSplit>& textureSplits
	)
	{
		for (auto& pair : imageLifetimes)
		{
			ImageHandle const& image = pair.first;
			ResourceState cachedState;
			GPUResourceAccess* graphAccess = nullptr;
			if (image.IsIntternal())
			{
				cachedState = ResourceState::InitializedState();
			}
			else if (image.GetType() == ImageHandle::ImageType::External)
			{
				auto* pImage = image.GetTexturePtr<D3DImageObject>();
				cachedState = pImage->GetResourceState();
				graphAccess = &pImage->GraphAccess();
			}
			else if (image.GetType() == ImageHandle::ImageType::Backbuffer)
			{
				auto* pWindow = image.GetWindowPtr<WindowContext>();
				cachedState = pWindow->GetCurrentBackBufferResourceState();
				graphAccess = &pWindow->GraphAccess();
			}
			ResourceUsageRangeData const& usageRanges = pair.second;
			GPUCompletionSet const dependencies = graphAccess
				? TrackExternalAccess(*graphAccess, cachedState, usageRanges, executionBatchs, trackedAccesses)
				: GPUCompletionSet{};
#ifdef CA_SHADER_LIFETIME_PROBES
			if (graphAccess && gs_trace::enabled())
			{
				trackedAccesses.back().native = resourceManager.GetImageD3D12Resource(image);
				trackedAccesses.back().object = TraceObject(image);
			}
#endif

			//Iterate Resource Ranges, Add barriers for each batch
			for (int bid = 0; bid < usageRanges.states.size(); ++bid)
			{
				ResourceUsageRangeData::BatchAndState const& batchAndState = usageRanges.states[bid];
				int currentBatchID = batchAndState.batchID;
				ResourceState const& currentState = batchAndState.state;
				bool isFirstState = bid == 0;
				bool isLastState = bid == (usageRanges.states.size() - 1);
				int lastBatchID = isFirstState ? -1 : usageRanges.states[bid - 1].batchID;
				bool stateHaveGap = isFirstState ? false : ((currentBatchID - lastBatchID) > 1);
				ResourceState const& lastState = isFirstState ? cachedState : usageRanges.states[bid - 1].state;

				if ((lastState == currentState && !currentState.Write())
					|| (isFirstState && CompatibleExternalReads(lastState, currentState)))
				{
					//No State Change, No Barrier Needed
					continue;
				}

				ResourceBarrierUsageStates lastBarrierStates = DetermineResourceBarrierUsageStates(lastState);
				ResourceBarrierUsageStates currentBarrierStates = DetermineResourceBarrierUsageStates(currentState);

				if (isFirstState && NeedsInitialQueueRelease(lastState, currentState))
				{
					auto& release = executionBatchs.front();
					auto& acquire = executionBatchs[currentBatchID];
					ScheduleInitialQueueRelease(release, acquire, lastState, currentState, dependencies);
					D3D12_TEXTURE_BARRIER barrier{};
					barrier.pResource = resourceManager.GetImageD3D12Resource(image);
					barrier.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);
					barrier.LayoutBefore = lastBarrierStates.queueLocalLayoutState;
					barrier.LayoutAfter = D3D12_BARRIER_LAYOUT_COMMON;
					barrier.SyncBefore = lastBarrierStates.barrierSync;
					barrier.AccessBefore = lastBarrierStates.accessState;
					barrier.SyncAfter = D3D12_BARRIER_SYNC_NONE;
					barrier.AccessAfter = D3D12_BARRIER_ACCESS_NO_ACCESS;
					release.GetReleaseBarriers(lastState.queueTypes).AddImageBarrier(image, barrier);
					barrier.LayoutBefore = D3D12_BARRIER_LAYOUT_COMMON;
					barrier.LayoutAfter = currentBarrierStates.queueLocalLayoutState;
					barrier.SyncBefore = D3D12_BARRIER_SYNC_NONE;
					barrier.AccessBefore = D3D12_BARRIER_ACCESS_NO_ACCESS;
					barrier.SyncAfter = currentBarrierStates.barrierSync;
					barrier.AccessAfter = currentBarrierStates.accessState;
					acquire.GetAquireBarriers(currentState.queueTypes).AddImageBarrier(image, barrier);
					continue;
				}

				if (isFirstState && currentState.isSharedBetweenQueues())
					executionBatchs[currentBatchID].aquireBarriersEmitFenceQueues |= EGPUQueueType::eDirect;

				bool currentHasQueueLocalLayout = currentBarrierStates.HasQueueLocalState();
				bool lastHasQueueLocalLayout = lastBarrierStates.HasQueueLocalState();
				bool computeWaitDirect = currentState.hasComputeQueue() && lastState.hasDirectQueue();
				bool directWaitCompute = currentState.hasDirectQueue() && lastState.hasComputeQueue();
				bool anyCrossQueueWaiting = !isFirstState && (computeWaitDirect || directWaitCompute);
				bool asyncSplitQueueType = (currentHasQueueLocalLayout || lastHasQueueLocalLayout) && anyCrossQueueWaiting;

				if (anyCrossQueueWaiting)
				{
					//We Need Fence To Sync Resource Dependencies Between Queues
					auto& currentBatch = executionBatchs[currentBatchID];
					auto& lastBatch = executionBatchs[lastBatchID];
					if (computeWaitDirect)
					{
						lastBatch.releaseBarriersEmitFenceQueues |= EGPUQueueType::eDirect;
						currentBatch.computeWaitingDirectBatches.insert(lastBatchID);
					}
					if (directWaitCompute)
					{
						lastBatch.releaseBarriersEmitFenceQueues |= EGPUQueueType::eCompute;
						currentBatch.directWaitingComputeBatches.insert(lastBatchID);
					}
					if (lastState.isSharedBetweenQueues())
					{
						lastBatch.bodyCommandsEmitFenceQueues |= EGPUQueueType::eCompute;
					}
					if (currentState.isSharedBetweenQueues())
					{
						currentBatch.aquireBarriersEmitFenceQueues |= EGPUQueueType::eDirect;
					}
				}

				if (asyncSplitQueueType)
				{
					//Special Transition For Transition Between Queue Local Layouts
					//previous queue local layout -> common layout -> next queue local layout

					auto& currentBatch = executionBatchs[currentBatchID];
					auto& lastBatch = executionBatchs[lastBatchID];
					//When Queue Changed We Need Special, More Restrict Barrier
					D3D12_TEXTURE_BARRIER resouceBarrier{};
					resouceBarrier.AccessBefore = lastBarrierStates.accessState;
					resouceBarrier.AccessAfter = currentBarrierStates.accessState;
					resouceBarrier.SyncBefore = lastBarrierStates.barrierSync;
					resouceBarrier.SyncAfter = currentBarrierStates.barrierSync;
					resouceBarrier.pResource = resourceManager.GetImageD3D12Resource(image);
					resouceBarrier.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);

					//Before, Transition to an intermediate layout
					if(lastBarrierStates.queueLocalLayoutState != currentBarrierStates.layoutState)
					{
						D3D12_TEXTURE_BARRIER releaseBarrier = resouceBarrier;
						releaseBarrier.LayoutBefore = lastBarrierStates.queueLocalLayoutState;
						releaseBarrier.LayoutAfter = currentBarrierStates.layoutState;

						lastBatch.GetReleaseBarriers(lastState.queueTypes).AddImageBarrier(image, releaseBarrier);
					}
					//After, Transition from intermediate layout to target layout
					if(currentBarrierStates.layoutState != currentBarrierStates.queueLocalLayoutState)
					{
						D3D12_TEXTURE_BARRIER aquireBarrier = resouceBarrier;
						aquireBarrier.LayoutBefore = lastBarrierStates.layoutState;
						aquireBarrier.LayoutAfter = currentBarrierStates.queueLocalLayoutState;

						currentBatch.GetAquireBarriers(currentState.queueTypes).AddImageBarrier(image, aquireBarrier);
					}
				}
				else
				{
					D3D12_TEXTURE_BARRIER resouceBarrier{};
					resouceBarrier.AccessBefore = lastBarrierStates.accessState;
					resouceBarrier.AccessAfter = currentBarrierStates.accessState;
					resouceBarrier.SyncBefore = lastBarrierStates.barrierSync;
					resouceBarrier.SyncAfter = currentBarrierStates.barrierSync;
					resouceBarrier.LayoutBefore = lastBarrierStates.queueLocalLayoutState;
					resouceBarrier.LayoutAfter = currentBarrierStates.queueLocalLayoutState;
					resouceBarrier.pResource = resourceManager.GetImageD3D12Resource(image);
					resouceBarrier.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);

					if (stateHaveGap && SameSingleQueue(lastState.queueTypes, currentState.queueTypes))
					{
						textureSplits.push_back({lastBatchID, currentBatchID, currentState.queueTypes, image, resouceBarrier});
					}
					else
					{
						auto& currentBatch = executionBatchs[currentBatchID];
						currentBatch.GetAquireBarriers(currentState.queueTypes).AddImageBarrier(image, resouceBarrier);
					}
				}
				
			}
		}

		for (auto& pair : bufferLifetimes)
		{
			BufferHandle const& buffer = pair.first;
			ResourceUsageRangeData const& usageRanges = pair.second;

			ResourceState cachedState;
			GPUCompletionSet dependencies;
			if (buffer.IsIntternal())
			{
				cachedState = ResourceState::InitializedState();
			}
			else
			{
				auto* pBuffer = buffer.GetBufferPtr<D3DBufferObject>();
				cachedState = pBuffer->GetResourceState();
				dependencies = TrackExternalAccess(pBuffer->GraphAccess(), cachedState, usageRanges, executionBatchs, trackedAccesses);
#ifdef CA_SHADER_LIFETIME_PROBES
				if (gs_trace::enabled())
				{
					trackedAccesses.back().native = resourceManager.GetBufferD3D12Resource(buffer);
					trackedAccesses.back().object = TraceObject(buffer);
				}
#endif
			}
			auto const readyReads = buffer.IsIntternal() ? 0 : JoinReadyBufferReaders(pair.second, cachedState);
			int firstInBatch = 0;
			for (int bid = static_cast<int>(readyReads); bid < usageRanges.states.size(); ++bid)
			{
				ResourceUsageRangeData::BatchAndState const& batchAndState = usageRanges.states[bid];
				int currentBatchID = batchAndState.batchID;
				ResourceState const& currentState = batchAndState.state;

				bool isFirstState = bid == 0;
				bool isLastState = bid == (usageRanges.states.size() - 1);
				int lastBatchID = isFirstState ? -1 : usageRanges.states[bid - 1].batchID;
				bool stateHaveGap = isFirstState ? false : ((currentBatchID - lastBatchID) > 1);
				ResourceState const& lastState = isFirstState ? cachedState : usageRanges.states[bid - 1].state;

				ResourceBarrierUsageStates lastBarrierStates = DetermineResourceBarrierUsageStates(lastState);
				ResourceBarrierUsageStates currentBarrierStates = DetermineResourceBarrierUsageStates(currentState);

				if (currentBatchID != lastBatchID) firstInBatch = bid;
				else
				{
					// Same pass, ordered commands. Acquire/release remain at the
					// batch boundaries. Execute this edge just before its consumer.
					auto& batch = executionBatchs[currentBatchID];
					auto const& sequence = batch.batchRWStates.orderedBuffers.at(buffer);
					auto index = bid - firstInBatch;
					auto const position = sequence.at(index).command;
					D3D12_BUFFER_BARRIER edge{};
					edge.pResource = resourceManager.GetBufferD3D12Resource(buffer);
					edge.Size = UINT64_MAX;
					edge.SyncBefore = lastBarrierStates.barrierSync;
					edge.AccessBefore = lastBarrierStates.accessState;
					edge.SyncAfter = currentBarrierStates.barrierSync;
					edge.AccessAfter = currentBarrierStates.accessState;
					batch.commandBarriers[position].AddBufferBarrier(buffer, edge);
					continue;
				}

				if (isFirstState && CompatibleExternalReads(lastState, currentState)) continue;
				if (isFirstState && NeedsInitialQueueRelease(lastState, currentState))
				{
					// Put the release immediately before this first use. A wait at
					// graph entry would stall independent, already ordered work.
					auto& release = executionBatchs[currentBatchID - 1];
					auto& acquire = executionBatchs[currentBatchID];
					ScheduleInitialQueueRelease(release, acquire, lastState, currentState, dependencies, currentBatchID - 1);
					D3D12_BUFFER_BARRIER barrier{};
					barrier.pResource = resourceManager.GetBufferD3D12Resource(buffer);
					barrier.Size = ULLONG_MAX;
					barrier.SyncBefore = lastBarrierStates.barrierSync;
					barrier.AccessBefore = lastBarrierStates.accessState;
					barrier.SyncAfter = D3D12_BARRIER_SYNC_NONE;
					barrier.AccessAfter = D3D12_BARRIER_ACCESS_NO_ACCESS;
					release.GetReleaseBarriers(lastState.queueTypes).AddBufferBarrier(buffer, barrier);
					barrier.SyncBefore = D3D12_BARRIER_SYNC_NONE;
					barrier.AccessBefore = D3D12_BARRIER_ACCESS_NO_ACCESS;
					barrier.SyncAfter = currentBarrierStates.barrierSync;
					barrier.AccessAfter = currentBarrierStates.accessState;
					acquire.GetAquireBarriers(currentState.queueTypes).AddBufferBarrier(buffer, barrier);
					continue;
				}
				if (isFirstState && currentState.isSharedBetweenQueues())
					executionBatchs[currentBatchID].aquireBarriersEmitFenceQueues |= EGPUQueueType::eDirect;

				bool usageCompatible = ResourceUsageCompatible(lastState.resourceUsage, currentState.queueTypes)
					&& ResourceUsageCompatible(currentState.resourceUsage, lastState.queueTypes);

				bool computeWaitDirect = currentState.hasComputeQueue() && lastState.hasDirectQueue();
				bool directWaitCompute = currentState.hasDirectQueue() && lastState.hasComputeQueue();
				bool anyCrossQueueWaiting = !isFirstState && (computeWaitDirect || directWaitCompute);

				if (anyCrossQueueWaiting)
				{
					//We Need Fence To Sync Resource Dependencies Between Queues
					auto& currentBatch = executionBatchs[currentBatchID];
					auto& lastBatch = executionBatchs[lastBatchID];
					if (computeWaitDirect)
					{
						lastBatch.releaseBarriersEmitFenceQueues |= EGPUQueueType::eDirect;
						currentBatch.computeWaitingDirectBatches.insert(lastBatchID);
					}
					if (directWaitCompute)
					{
						lastBatch.releaseBarriersEmitFenceQueues |= EGPUQueueType::eCompute;
						currentBatch.directWaitingComputeBatches.insert(lastBatchID);
					}
					if (lastState.isSharedBetweenQueues())
					{
						lastBatch.bodyCommandsEmitFenceQueues |= EGPUQueueType::eCompute;
					}
					if (currentState.isSharedBetweenQueues())
					{
						currentBatch.aquireBarriersEmitFenceQueues |= EGPUQueueType::eDirect;
					}
				}
				bool asyncSplitQueueType = !isFirstState && (!usageCompatible ||
					!SameSingleQueue(lastState.queueTypes, currentState.queueTypes));
				if (asyncSplitQueueType)
				{
					auto& currentBatch = executionBatchs[currentBatchID];
					auto& lastBatch = executionBatchs[lastBatchID];

					//When Queue Changed We Need Special, More Restrict Barrier
					D3D12_BUFFER_BARRIER resouceBarrier{};
					resouceBarrier.AccessBefore = lastBarrierStates.accessState;
					resouceBarrier.AccessAfter = currentBarrierStates.accessState;
					resouceBarrier.SyncBefore = lastBarrierStates.barrierSync;
					resouceBarrier.SyncAfter = currentBarrierStates.barrierSync;
					resouceBarrier.pResource = resourceManager.GetBufferD3D12Resource(buffer);
					resouceBarrier.Offset = 0;
					resouceBarrier.Size = ULLONG_MAX;

					D3D12_BARRIER_ACCESS commonAccess = D3D12_BARRIER_ACCESS_NO_ACCESS;
					D3D12_BARRIER_SYNC commonSync = D3D12_BARRIER_SYNC_NONE;

					//Before, Transition to an intermediate layout
					{
						D3D12_BUFFER_BARRIER releaseBarrier = resouceBarrier;
						releaseBarrier.AccessAfter = commonAccess;
						releaseBarrier.SyncAfter = commonSync;

						lastBatch.GetReleaseBarriers(lastState.queueTypes).AddBufferBarrier(buffer, releaseBarrier);
					}
					//After, Transition from intermediate layout to target layout
					{
						D3D12_BUFFER_BARRIER aquireBarrier = resouceBarrier;
						aquireBarrier.AccessBefore = commonAccess;
						aquireBarrier.SyncBefore = commonSync;

						currentBatch.GetAquireBarriers(currentState.queueTypes).AddBufferBarrier(buffer, aquireBarrier);
					}
				}
				else
				{
					D3D12_BUFFER_BARRIER resouceBarrier{};
					resouceBarrier.AccessBefore = lastBarrierStates.accessState;
					resouceBarrier.AccessAfter = currentBarrierStates.accessState;
					resouceBarrier.SyncBefore = lastBarrierStates.barrierSync;
					resouceBarrier.SyncAfter = currentBarrierStates.barrierSync;
					resouceBarrier.pResource = resourceManager.GetBufferD3D12Resource(buffer);
					resouceBarrier.Offset = 0;
					resouceBarrier.Size = ULLONG_MAX;
					if (stateHaveGap)
					{
						bufferSplits.push_back({lastBatchID, currentBatchID, currentState.queueTypes, buffer, resouceBarrier});
					}
					else
					{
						auto& currentBatch = executionBatchs[currentBatchID];
						currentBatch.GetAquireBarriers(currentState.queueTypes).AddBufferBarrier(buffer, resouceBarrier);
					}
				}



			}
		}

		//Constant Buffers Initialized In First Used Batch And Remain Unchanged In Whole Lifetime
		for (auto& pair : cbufferLifetimes)
		{
			auto& cbufferUsage = pair.second;
			if (cbufferUsage.lifeTime.empty())
				continue;
			D3D12ConstantSource const* pStruct = pair.first;
			int initialBatchID = cbufferUsage.lifeTime.head();
			auto& initialBatch = executionBatchs[initialBatchID];

			initialBatch.GetCBufferBarriers(cbufferUsage.queueTypes).AddCBuffer(
				constantBufferManager.GetConstantBufferHandle(pStruct),
				constantBufferManager.GetConstantBufferOffset(pStruct), pStruct);
			if (cbufferUsage.queueTypes.BitCount() > 1)
			{
				initialBatch.aquireBarriersEmitFenceQueues |= EGPUQueueType::eDirect;
			}
		}
	}

	class BatchCommandExecutionRanges
	{
	public:
		struct QueueExecutionRange
		{
			castl::vector<ID3D12GraphicsCommandList7*> commands;
			std::vector<GPUExecutionBatch const*> bodies;
			uint64_t waitingFenceID = 0;
			uint64_t externalWaitPoint = 0;
			uint64_t signalFenceID = 0;
			void Signal(uint64_t fenceID)
			{
				if (fenceID == 0)return;
				signalFenceID = fenceID;
			}
			void Wait(uint64_t fenceID)
			{
				if (fenceID == 0)return;
				waitingFenceID = (std::max)(waitingFenceID, fenceID);
			}
			bool Signaled() const
			{
				return signalFenceID != 0;
			}
			bool Waited() const
			{
				return waitingFenceID != 0;
			}
			void Submit(ID3D12CommandQueue* queue, ID3D12Fence* fence, ID3D12Fence* waitFence,
				EGPUQueueType queueType, FrameContext& frame, GraphSubmissionResult& result,
				RenderBackend_D3D12& backend)
			{
				if (waitingFenceID == 0 && externalWaitPoint == 0 && commands.empty() && signalFenceID == 0) return;
#ifdef CA_SHADER_LIFETIME_PROBES
				bool const afterCompute = queueType == EGPUQueueType::eDirect &&
					(result.submittedMask & static_cast<uint32_t>(EGPUQueueType::eCompute));
				if (afterCompute && !commands.empty() && ConsumeGraphSyncFault(1))
				{
					GS_EVENT("fault stage=submit q=%u prefix=%u", static_cast<unsigned>(queueType), result.submissions);
					result.Fail(GraphError::Submit);
					ThrowIfFailed(E_FAIL);
				}
#endif
				frame.BeginSubmission(queueType);
#ifdef CA_SHADER_LIFETIME_PROBES
				auto const submission = (gs_trace::enabled() || buffer_audit::Get().run) ? ++traceSubmission : 0;
				split_probe::Submit(*this, queueType);
#endif
				if (externalWaitPoint != 0)
				{
					auto const producer = queueType == EGPUQueueType::eDirect ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
					HRESULT const hr = backend.WaitGraphQueue(queueType, producer, externalWaitPoint);
					if (FAILED(hr)) result.Fail(GraphError::Wait);
					ThrowIfFailed(hr);
				}
				if (waitingFenceID != 0)
				{
					graph_probe::Span dependency(CA_GRAPH_STAGE("queueWait"));
					HRESULT const hr =
#ifdef CA_SHADER_LIFETIME_PROBES
						(afterCompute && ConsumeGraphSyncFault(2)) ? E_FAIL :
#endif
						queue->Wait(waitFence, waitingFenceID);
#ifdef CA_SHADER_LIFETIME_PROBES
					if (gs_trace::persistentCounters()) ++gs_trace::queueWaits;
#endif
					GS_EVENT("wait q=%u fence=%llu gen=%llu value=%llu ok=%u timeline=0 queue=%llu submit=%llu",
						static_cast<unsigned>(queueType), gs_trace::id(waitFence), gs_trace::generation.load(),
						gs_trace::id(waitingFenceID), unsigned(SUCCEEDED(hr)), gs_trace::id(queue), submission);
#ifdef CA_SHADER_LIFETIME_PROBES
					alias_probe::Queue(queueType, SUCCEEDED(hr) ? "wait" : "waitFailed", waitingFenceID);
#endif
					if (FAILED(hr)) result.Fail(GraphError::Wait);
					ThrowIfFailed(hr);
				}
				if (!commands.empty())
				{
					graph_probe::Span dispatch(CA_GRAPH_STAGE("dispatch"));
					queue->ExecuteCommandLists(static_cast<UINT>(commands.size()), (ID3D12CommandList *const*)commands.data());
#ifdef CA_SHADER_LIFETIME_PROBES
					if (buffer_audit::Get().run)
						for (auto* cmd : commands)
							buffer_audit::Get().Record({gs_trace::execution.load(), gs_trace::id(cmd),
								gs_trace::id(queue), submission, 0, gs_trace::id(queueType)});
					if (gs_trace::enabled())
					{
						unsigned order = 0;
						for (auto* cmd : commands)
							GS_EVENT("list q=%u submit=%llu cmd=%llu order=%u queue=%llu",
								static_cast<unsigned>(queueType), submission, gs_trace::id(cmd), order++, gs_trace::id(queue));
					}
					if (!alias_probe::mode.empty())
						for (auto* cmd : commands) alias_probe::Queue(queueType, "execute", 0, alias_probe::List(cmd));
#endif
					result.Submitted(queueType);
					bool accepted = false;
					for (auto* body : bodies)
						accepted |= frame.RetainBatch(*body, queueType == EGPUQueueType::eCompute);
#ifdef CA_SHADER_LIFETIME_PROBES
					if (accepted && std::exchange(failAfterShaderSubmission, false))
						throw std::runtime_error("Injected failure after shader submission");
#else
					(void)accepted;
#endif
				}
				if (signalFenceID != 0)
				{
					HRESULT const hr =
#ifdef CA_SHADER_LIFETIME_PROBES
						alias_probe::Mode("signal") ? E_FAIL :
#endif
						queue->Signal(fence, signalFenceID);
					GS_EVENT("signal q=%u fence=%llu gen=%llu value=%llu ok=%u timeline=0 queue=%llu submit=%llu",
						static_cast<unsigned>(queueType), gs_trace::id(fence), gs_trace::generation.load(),
						gs_trace::id(signalFenceID), unsigned(SUCCEEDED(hr)), gs_trace::id(queue), submission);
#ifdef CA_SHADER_LIFETIME_PROBES
					alias_probe::Queue(queueType, SUCCEEDED(hr) ? "signal" : "signalFailed", signalFenceID);
#endif
					if (FAILED(hr)) result.Fail(GraphError::Signal);
					ThrowIfFailed(hr);
				}
			}
		};

		struct CombinedQueueExecutionRange
		{
			QueueExecutionRange directQueueRange;
			QueueExecutionRange computeQueueRange;
			
			void Signal(uint64_t directFenceID, uint64_t computeFenceID)
			{
				CA_ASSERT_BREAK(directFenceID == 0 || !directQueueRange.Signaled(), "DirectQueue Should Not Be Signaled");
				CA_ASSERT_BREAK(computeFenceID == 0 || !computeQueueRange.Signaled(), "ComputeQueue Should Not Be Signaled");
				directQueueRange.Signal(directFenceID);
				computeQueueRange.Signal(computeFenceID);
			}
			void Wait(uint64_t directWaitFenceID, uint64_t computeWaitFenceID)
			{
				directQueueRange.Wait(directWaitFenceID);
				computeQueueRange.Wait(computeWaitFenceID);
			}
			bool isSignaled() const
			{
				return directQueueRange.Signaled() || computeQueueRange.Signaled();
			}

			void Submit(RenderBackend_D3D12* pBackend, FrameLocalFences& fences,
				FrameContext& frame, GraphSubmissionResult& result)
			{
				{
					auto queue = pBackend->GetComputeQueue().Get();
					auto fence = fences.m_ComputeQueueFence.Get();
					auto waitFence = fences.m_DirectQueueFence.Get();
					computeQueueRange.Submit(queue, fence, waitFence, EGPUQueueType::eCompute, frame, result, *pBackend);
				}
				{
					auto queue = pBackend->GetDirectQueue().Get();
					auto fence = fences.m_DirectQueueFence.Get();
					auto waitFence = fences.m_ComputeQueueFence.Get();
					directQueueRange.Submit(queue, fence, waitFence, EGPUQueueType::eDirect, frame, result, *pBackend);
				}
			}

		};

		castl::vector<CombinedQueueExecutionRange> ranges;

		CombinedQueueExecutionRange& EnsureNonSignaledRange()
		{
			if (ranges.empty() || ranges.back().isSignaled())
			{
				ranges.emplace_back();
			}
			return ranges.back();
		}


	};



	struct SignalFenceIDPair
	{
		uint64_t directSignal = 0;
		uint64_t computeSignal = 0;

		bool AnySignal() const
		{
			return directSignal != 0 || computeSignal != 0;
		}

		void Signals(BatchCommandExecutionRanges::CombinedQueueExecutionRange& range) const
		{
			range.Signal(directSignal, computeSignal);
		}

		void Wait(BatchCommandExecutionRanges::CombinedQueueExecutionRange& range) const
		{
			//Signaled On Direct Queue, Waited By Compute Queue;
			range.Wait(computeSignal, directSignal);
		}

		void AssignSignals(EGPUQueueTypeFlags flags, uint64_t& directFenceCounter, uint64_t& computeFenceCounter)
		{
			directSignal = 0;
			computeSignal = 0;
			if (flags & EGPUQueueType::eDirect)
			{
				directSignal = ++directFenceCounter;
			}
			if (flags & EGPUQueueType::eCompute)
			{
				computeSignal = ++computeFenceCounter;
			}
		}

		SignalFenceIDPair Greater(SignalFenceIDPair const& other) const
		{
			SignalFenceIDPair result;
			result.directSignal = std::max(directSignal, other.directSignal);
			result.computeSignal = std::max(computeSignal, other.computeSignal);
			return result;
		}
	};

	class ReleaseResourceCommandSet
	{
		ID3D12GraphicsCommandList7* pDirectCmd = nullptr;
		ID3D12GraphicsCommandList7* pComputeCmd = nullptr;
	public:
		void Record(RenderBackend_D3D12* backend
			, GPUExecutionBatch const& executionBatch
			, CommandListManager& cmdListMgr
		)
		{
			if (executionBatch.releaseBarriers.AnyBarrier())
			{
				pDirectCmd = cmdListMgr.DirectCommand();
				RecordCommands(pDirectCmd, [&](auto* commands) { executionBatch.releaseBarriers.ExecuteBarriers(commands); });
			}
			if (executionBatch.computeReleaseBarriers.AnyBarrier())
			{
				pComputeCmd = cmdListMgr.ComputeCommand();
				RecordCommands(pComputeCmd, [&](auto* commands) { executionBatch.computeReleaseBarriers.ExecuteBarriers(commands); });
			}
		}

		void CollectCommands(BatchCommandExecutionRanges::CombinedQueueExecutionRange& range)
		{
			if (pDirectCmd)
			{
				range.directQueueRange.commands.push_back(pDirectCmd);
				pDirectCmd = nullptr;
			}
			if (pComputeCmd)
			{
				range.computeQueueRange.commands.push_back(pComputeCmd);
				pComputeCmd = nullptr;
			}
		}

	};

	class AquireResourceCommandSet
	{
		ID3D12GraphicsCommandList7* pDirectCmd = nullptr;
		ID3D12GraphicsCommandList7* pComputeCmd = nullptr;

	public:
		void Record(RenderBackend_D3D12* backend
			, GPUExecutionBatch const& executionBatch
			, CommandListManager& cmdListMgr
			, LinearMemoryManager& linearMemoryManager
			, D3D12GraphLocalResourceManager& resourceManager
		)
		{
			if (executionBatch.directHandoff.AnyBarrier() || executionBatch.aquireBarriers.AnyBarrier() || executionBatch.cbufferBarriers.AnyBarrier())
			{
				pDirectCmd = cmdListMgr.DirectCommand();
				RecordCommands(pDirectCmd, [&](auto* commands) {
					executionBatch.directHandoff.ExecuteBarriers(commands);
					executionBatch.cbufferBarriers.ExecuteCBufferInitializationBarriers(commands, linearMemoryManager, resourceManager);
					executionBatch.aquireBarriers.ExecuteBarriers(commands);
				});
			}
			if (executionBatch.computeHandoff.AnyBarrier() || executionBatch.computeAquireBarriers.AnyBarrier() || executionBatch.computeCBufferBarriers.AnyBarrier())
			{
				pComputeCmd = cmdListMgr.ComputeCommand();
				RecordCommands(pComputeCmd, [&](auto* commands) {
					executionBatch.computeHandoff.ExecuteBarriers(commands);
					executionBatch.computeCBufferBarriers.ExecuteCBufferInitializationBarriers(commands, linearMemoryManager, resourceManager);
					executionBatch.computeAquireBarriers.ExecuteBarriers(commands);
				});
			}
		}

		void CollectCommands(BatchCommandExecutionRanges::CombinedQueueExecutionRange& range)
		{
			if (pDirectCmd)
			{
				range.directQueueRange.commands.push_back(pDirectCmd);
				pDirectCmd = nullptr;
			}
			if (pComputeCmd)
			{
				range.computeQueueRange.commands.push_back(pComputeCmd);
				pComputeCmd = nullptr;
			}
		}
		
	};

	struct ExternalTextureCopy
	{
		d3d12_memory::DirectResource source;
		ID3D12Resource* target = nullptr;
		d3d12_memory::DirectResource readback;
		castl::shared_ptr<TextureRegionReadback> output;
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
	};

	using ExternalTextureCopies = castl::vector<castl::vector<ExternalTextureCopy>>;

	static bool PrepareExternalTextureCopies(RenderBackend_D3D12& backend, GPUGraph const& graph,
		D3D12GraphLocalResourceManager& resources, ExternalTextureCopies& passes)
	{
		auto const device = backend.GetDevice();
		auto const adapter = device->GetAdapterLuid();
		auto& memory = backend.GetMemoryDiagnostics();
		auto mutation = memory.Mutate();
		for (size_t i = 0; i < graph.GetDataTransfers().size(); ++i)
		{
			for (auto const& transfer : graph.GetDataTransfers()[i].m_ExternalTextureTransfers)
			{
				auto const& source = transfer.source;
				if (!source.handle || source.kind != ExternalTextureHandleKind::D3D11TextureNT
					|| (!transfer.target.IsValid() && !transfer.readback)) return false;

				LUID actualAdapter{};
				HANDLE const handle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(source.handle));
				HRESULT const adapterStatus = backend.GetFactory()->GetSharedResourceAdapterLuid(handle, &actualAdapter);
				auto const actualLuid = (uint64_t(uint32_t(actualAdapter.HighPart)) << 32) | actualAdapter.LowPart;
				if (FAILED(adapterStatus) || actualAdapter.HighPart != adapter.HighPart
					|| actualAdapter.LowPart != adapter.LowPart
					|| (source.adapterLuid && source.adapterLuid != actualLuid)) return false;

				auto& copy = passes[i].emplace_back();
				if (FAILED(device->OpenSharedHandle(handle, IID_PPV_ARGS(&copy.source.resource))))
				{
					ThrowIfFailed(device->GetDeviceRemovedReason());
					return false;
				}
				copy.source.receipt = d3d12_memory::TrackBorrow(memory);
				auto const desc = copy.source.resource->GetDesc();
				if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || !desc.Width || desc.Width > UINT32_MAX
					|| !desc.Height || desc.DepthOrArraySize != 1 || desc.MipLevels != 1 || desc.SampleDesc.Count != 1
					|| (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM)
					|| (source.width && source.width != desc.Width) || (source.height && source.height != desc.Height)
					|| (source.width && ETextureFormatToDXGIFotmat(source.format) != desc.Format)) return false;

				if (transfer.target.IsValid())
				{
					copy.target = resources.GetImageD3D12Resource(transfer.target);
					if (!copy.target || copy.target == copy.source.resource.Get()) return false;
					auto const targetDesc = copy.target->GetDesc();
					if (targetDesc.Dimension != desc.Dimension || targetDesc.Width != desc.Width
						|| targetDesc.Height != desc.Height || targetDesc.DepthOrArraySize != 1
						|| targetDesc.MipLevels != 1 || targetDesc.SampleDesc.Count != 1
						|| targetDesc.Format != desc.Format) return false;
				}

				if (!transfer.readback) continue;
				copy.output = transfer.readback;
				auto const& output = *copy.output;
				if (!output.width || output.x >= desc.Width || output.width > desc.Width - output.x
					|| output.y >= desc.Height || output.bytes.size() != uint64_t(output.width) * 4) return false;

				const UINT64 rowSize = uint64_t(output.width) * 4;
				const UINT64 rowPitch = (rowSize + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1)
					& ~(uint64_t(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT) - 1);
				if (rowPitch > UINT32_MAX) return false;
				copy.footprint = { 0, { desc.Format, output.width, 1, 1, static_cast<UINT>(rowPitch) } };
				const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
				const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(rowPitch);
				ThrowIfFailed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
					D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&copy.readback.resource)));
				copy.readback.receipt = d3d12_memory::TrackDirectReadback(memory, *device.Get(),
					buffer, rowSize, "d3d12-committed-external-region-readback");
			}
		}
		return true;
	}

	static void RecordExternalTextureCopy(ID3D12GraphicsCommandList7& list, ExternalTextureCopy const& copy)
	{
		// The shared source stays in COMMON. Target layout and hazards
		// are provided by the graph's ordinary transfer-write barriers.
		if (copy.target) list.CopyResource(copy.target, copy.source.resource.Get());
		if (!copy.output) return;
		auto const& region = *copy.output;
		const CD3DX12_TEXTURE_COPY_LOCATION target(copy.readback.resource.Get(), copy.footprint);
		const CD3DX12_TEXTURE_COPY_LOCATION source(copy.source.resource.Get(), 0u);
		const D3D12_BOX box{ region.x, region.y, 0, region.x + region.width, region.y + 1, 1 };
		list.CopyTextureRegion(&target, 0, 0, 0, &source, &box);
	}

	static void ReadExternalTextureResults(ExternalTextureCopies const& passes)
	{
		for (auto const& copies : passes)
			for (auto const& copy : copies)
			{
				if (!copy.output) continue;
				void* pixels = nullptr;
				const D3D12_RANGE range{ 0, copy.output->bytes.size() };
				ThrowIfFailed(copy.readback.resource->Map(0, &range, &pixels));
				memcpy(copy.output->bytes.data(), pixels, range.End);
				const D3D12_RANGE written{ 0, 0 };
				copy.readback.resource->Unmap(0, &written);
			}
		for (auto const& copies : passes)
			for (auto const& copy : copies)
				if (copy.output) copy.output->ready = true;
	}

	class BatchExecutionContext
	{
	public:
		ID3D12GraphicsCommandList7* pDirectCmd = nullptr;
		ID3D12GraphicsCommandList7* pComputeCmd = nullptr;


		AquireResourceCommandSet aquireCommands;
		ReleaseResourceCommandSet releaseCommands;

		//int computeWaitingDirectFence = 0;
		//int directWaitingComputeFence = 0;
		SignalFenceIDPair waitSignals;

		SignalFenceIDPair aquireBarrierSignals;
		SignalFenceIDPair bodySignals;
		SignalFenceIDPair releaseSignals;
		SignalFenceIDPair finalSignals;

		void Record(
			RenderBackend_D3D12* pBackend
			, GPUGraph const& owningGraph
			, CommandListManager& commandListMgr
			, LinearMemoryManager& linearMemoryManager
			, D3D12GraphLocalResourceManager& resourceManager
			, CPUDescriptorAllocatorSet& cpuDescriptorAllocatorSet
			, GPUDescriptorHeap& resourceHeap
			, GPUDescriptorHeap& samplerHeap
			, GPUExecutionBatch const& executeBatch
			, castl::vector<RenderPassGPUData> const& rasterPassGPUData
			, castl::vector<ComputePassGPUData> const& computePassGPUData
			, GPUFrameManager::PFrameContext& pFrameContext
			, ExternalTextureCopies const& externalCopies
			, D3D12GPUTiming* pTiming
		)
		{
			std::array<ID3D12DescriptorHeap*, 2> descHeaps = { resourceHeap.GetHeap().Get(),samplerHeap.GetHeap().Get() };

			aquireCommands.Record(pBackend, executeBatch, commandListMgr, linearMemoryManager, resourceManager);
			releaseCommands.Record(pBackend, executeBatch, commandListMgr);

			// 本批次从哪两个槽位开始写时间戳（普通 ExecuteGraph 不传 pTiming，整段逻辑不执行）。
			uint32_t const timingSlotBeginDirect = (pTiming != nullptr) ? pTiming->SlotCount(EGPUQueueType::eDirect) : 0;
			uint32_t const timingSlotBeginCompute = (pTiming != nullptr) ? pTiming->SlotCount(EGPUQueueType::eCompute) : 0;

			pDirectCmd = nullptr;
			pComputeCmd = nullptr;

			auto getDirectCmd = [&]() -> ID3D12GraphicsCommandList7*
			{
				if (!pDirectCmd)
				{
					pDirectCmd = commandListMgr.DirectCommand();
					pDirectCmd->SetDescriptorHeaps(descHeaps.size(), descHeaps.data());
				}
				return pDirectCmd;
			};

			auto getComputeCmd = [&](bool preferCompute) -> ID3D12GraphicsCommandList7*
			{
				if(!preferCompute)
					return getDirectCmd();

				if (!pComputeCmd)
				{
					pComputeCmd = commandListMgr.ComputeCommand();
					pComputeCmd->SetDescriptorHeaps(descHeaps.size(), descHeaps.data());
				}
				return pComputeCmd;
			};

			struct CommandRecording
			{
				ID3D12GraphicsCommandList7*& direct;
				ID3D12GraphicsCommandList7*& compute;
				bool active = true;
				~CommandRecording()
				{
					if (active) Close();
				}
				HRESULT Close()
				{
					active = false;
					auto const directResult = direct ? direct->Close() : S_OK;
					auto const computeResult = compute ? compute->Close() : S_OK;
					return FAILED(directResult) ? directResult : computeResult;
				}
			} commands{pDirectCmd, pComputeCmd};

			//Rasterize Passes
			for (int rasterPassID : executeBatch.rasterPassRefs)
			{
				auto pCommand = getDirectCmd();
				auto& rasterData = rasterPassGPUData[rasterPassID];
				auto& pass = owningGraph.GetRenderPasses()[rasterPassID];
				CA_ASSERT_BREAK(rasterData.drawcallBatchs.size() == pass.GetDrawCallBatches().size(), "Raster Pass Batch Count Inompatible");

				// 计时（任务 2.1）：起点记在 BeginRenderPass **之前**（render pass 外），
				// 终点记在 EndRenderPass 之后。普通 ExecuteGraph 的 pTiming 为空，这段不执行。
				if (pTiming != nullptr)
				{
					pTiming->RecordPassBegin(pCommand, EGPUQueueType::eDirect, EGPUTimedPassType::eRender
						, static_cast<uint32_t>(rasterPassID)
						, GetRenderPassTimingName(owningGraph, static_cast<uint32_t>(rasterPassID)));
				}

				// A command boundary inside a render pass must preserve attachments.
				auto const passID = uint32_t(rasterPassID);
				auto const endOfPass = executeBatch.commandBarriers.upper_bound({Stage::eRenderPass, passID, UINT32_MAX});
				auto nextEdge = executeBatch.commandBarriers.lower_bound({Stage::eRenderPass, passID, 0});
				uint32_t drawIndex = 0;
				castl::vector<D3D12_RENDER_PASS_RENDER_TARGET_DESC> colorAttachments;
				D3D12_RENDER_PASS_DEPTH_STENCIL_DESC dsvDesc{};
				{
					if (pass.HasDepthAttachment())
					{
						CA_ASSERT_BREAK(pass.GetAttachments().size() - 1 == pass.GetDepthAttachmentIndex(), "Depth Attachment Should Be The Last One Of Attachments");
					}
					colorAttachments.reserve(pass.GetColorAttachmentCount());
					for (int attachmentID = 0; attachmentID < pass.GetColorAttachmentCount(); ++attachmentID)
					{
						auto& config = pass.GetAttachmentConfig(attachmentID);
						ImageHandle const& imageHandle = pass.GetAttachments()[attachmentID];
						auto defaultImageView = GPUTextureView::CreateDefaultForRenderTarget();
						auto rtv = resourceManager.EnsureResourceView(imageHandle
							, EResourceViewType::eRTV
							, cpuDescriptorAllocatorSet
							, defaultImageView);
						D3D12_RENDER_PASS_RENDER_TARGET_DESC rtDesc = {};
						rtDesc.cpuDescriptor = rtv.CPUHandle();
						rtDesc.BeginningAccess.Type = EAttachmentLoadOpToD3D12RenderPassBeginAccess(config.loadOp);
						rtDesc.EndingAccess.Type = EAttachmentStoreOpToD3D12RenderPassEndAccess(config.storeOp);
						if (config.loadOp == EAttachmentLoadOp::eClear)
						{
							rtDesc.BeginningAccess.Clear.ClearValue.Format = resourceManager.GetImageD3D12Resource(imageHandle)->GetDesc().Format;
							TranslateClearColor(config.clearValue, rtDesc.BeginningAccess.Clear.ClearValue.Color);
						}
						colorAttachments.push_back(rtDesc);
						GS_BIND(pCommand, resourceManager, imageHandle, resourceManager.GetImageD3D12Resource(imageHandle),
							EResourceUsage::eRenderTarget, true, defaultImageView);
					}
					if (pass.HasDepthAttachment())
					{
						uint32_t depthAttachmentID = pass.GetDepthAttachmentIndex();
						auto& config = pass.GetAttachmentConfig(depthAttachmentID);
						ImageHandle const& imageHandle = pass.GetAttachments()[depthAttachmentID];
						auto defaultImageView = GPUTextureView::CreateDefaultForRenderTarget();
						auto dsv = resourceManager.EnsureResourceView(imageHandle
							, EResourceViewType::eDSV
							, cpuDescriptorAllocatorSet
							, defaultImageView);

						dsvDesc = DepthAttachment(GetDSVDescFromTextureDescriptor(GetDescriptor(owningGraph, imageHandle)).Format, config);
						dsvDesc.cpuDescriptor = dsv.CPUHandle();
						GS_BIND(pCommand, resourceManager, imageHandle, resourceManager.GetImageD3D12Resource(imageHandle),
							EResourceUsage::eDepthStencilTarget, true, defaultImageView);
					}
				}
				auto beginSegment = [&](bool first) {
#ifdef CA_SHADER_LIFETIME_PROBES
					auto traceAttachments = [&](auto const& colors) {
						if (!transient_interval_trace::enabled()) return;
						for (size_t i = 0; i < colors.size(); ++i)
							IV_EVENT("rt_begin cmd=%llu batch=%u pass=%u slot=%u view=%llu load=%u store=%u",
								gs_trace::id(pCommand), traceBatch, passID, unsigned(i), gs_trace::id(colors[i].cpuDescriptor.ptr),
								unsigned(colors[i].BeginningAccess.Type), unsigned(colors[i].EndingAccess.Type));
					};
#endif
					auto flags = rasterData.writesUav ? D3D12_RENDER_PASS_FLAG_ALLOW_UAV_WRITES : D3D12_RENDER_PASS_FLAG_NONE;
					if (first && nextEdge == endOfPass)
					{
#ifdef CA_SHADER_LIFETIME_PROBES
						traceAttachments(colorAttachments);
#endif
						pCommand->BeginRenderPass(UINT(colorAttachments.size()), colorAttachments.data(),
							pass.HasDepthAttachment() ? &dsvDesc : nullptr, flags);
						return;
					}
					auto colors = colorAttachments;
					auto depth = dsvDesc;
					auto preserve = [&](auto& start, auto& finish) {
						if (!first && start.Type != D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_NO_ACCESS)
							start.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE;
						if (nextEdge != endOfPass && finish.Type != D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_NO_ACCESS)
							finish.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
					};
					for (auto& color : colors) preserve(color.BeginningAccess, color.EndingAccess);
					preserve(depth.DepthBeginningAccess, depth.DepthEndingAccess);
					preserve(depth.StencilBeginningAccess, depth.StencilEndingAccess);
#ifdef CA_SHADER_LIFETIME_PROBES
					traceAttachments(colors);
#endif
					pCommand->BeginRenderPass(UINT(colors.size()), colors.data(), pass.HasDepthAttachment() ? &depth : nullptr, flags);
				};
				beginSegment(true);

				for (int batchID = 0; batchID < rasterData.drawcallBatchs.size(); ++batchID)
				{
					auto& batchData = rasterData.drawcallBatchs[batchID];
					auto& batch = pass.GetDrawCallBatches()[batchID];
					if (batch.m_DrawCalls.empty()) continue;
					pCommand->SetPipelineState(batchData.pipelineInstances->GetPipelineState().Get());
					pCommand->SetGraphicsRootSignature(batchData.pipelineInstances->GetRootSignature().Get());
					pCommand->IASetPrimitiveTopology(batchData.topology);

					//Bind Descriptor Tables
					{
						int resourceHeapID = batchData.pipelineInstances->GetResourceHeapParamID();
						int samplerHeapID = batchData.pipelineInstances->GetSamplerHeapParamID();
						bool hasResourceHeap = resourceHeapID != -1;
						bool hasSamplerHeap = samplerHeapID != -1;
						//Descriptor Table Should Match Root Signature Param ID
						if (hasResourceHeap)
						{
							pCommand->SetGraphicsRootDescriptorTable(resourceHeapID
								, batchData.pResourceBindingInstance->GetBindingInfo().descriptorAllocation.GPUHandle());
							IV_EVENT("graphics_descriptor cmd=%llu table=%llu slot=%u", gs_trace::id(pCommand),
								gs_trace::id(batchData.pResourceBindingInstance->GetBindingInfo().descriptorAllocation.GPUHandle().ptr),
								unsigned(resourceHeapID));
							GS_SHADER_BIND(pCommand, resourceManager, *batchData.pResourceBindingInstance,
								EShaderTypeFlags(EShaderTypeMask::eAllVertex) | EShaderTypeMask::eFrag);
						}
						if (hasSamplerHeap)
						{
							pCommand->SetGraphicsRootDescriptorTable(samplerHeapID
								, batchData.pResourceBindingInstance->GetBindingInfo().samplerAllocation.GPUHandle());
						}
					}

					//Commands For Drawcalls
					for (int drawcallID = 0; drawcallID < batch.m_DrawCalls.size(); ++drawcallID)
					{


						if (nextEdge != endOfPass && nextEdge->first.command == drawIndex)
						{
							pCommand->EndRenderPass();
							nextEdge->second.ExecuteBarriers(pCommand);
							++nextEdge;
							beginSegment(false);
						}
						++drawIndex;
						auto& drawcall = batch.m_DrawCalls[drawcallID];
						auto& drawInfo = drawcall.GetDrawInfo();
						auto& drawcallData = batchData.drawcalls[drawcallID];

						pCommand->RSSetViewports(1, &drawcallData.defaultViewport);
						pCommand->RSSetScissorRects(1, &drawcallData.defaultSissors);

						//Vertex Assembly Input
						{
							castl::vector<D3D12_VERTEX_BUFFER_VIEW>vertexBufferViews(drawcallData.inputAssemblyBindingBuffers.size());
							for (size_t vbid = 0; vbid < drawcallData.inputAssemblyBindingBuffers.size(); ++vbid)
							{
								auto&& [vertexInputDesc, bufferHandle] = drawcallData.inputAssemblyBindingBuffers[vbid];
								auto pBufferResource = resourceManager.GetBufferD3D12Resource(bufferHandle);
#ifdef CA_SHADER_LIFETIME_PROBES
								split_probe::Record(pCommand, split_probe::Kind::Vertex, pBufferResource);
#endif
								GS_BIND(pCommand, resourceManager, bufferHandle, pBufferResource, EResourceUsage::eVertexInput, false);
								D3D12_VERTEX_BUFFER_VIEW& view = vertexBufferViews[vbid];
								auto const range = BoundRange(resourceManager, bufferHandle, pBufferResource);
								view.BufferLocation = ViewAddress(pBufferResource, range, 0, range.length);
								view.SizeInBytes = static_cast<UINT>(range.length);
								view.StrideInBytes = vertexInputDesc.stride;
#ifdef CA_SHADER_LIFETIME_PROBES
								if (bufferHandle.IsIntternal())
									GS_EVENT("gvbv cmd=%llu batch=%u obj=%llu res=%llu addr=%llu size=%u stride=%u slot=%u",
										gs_trace::id(pCommand), traceBatch, TraceObject(bufferHandle), gs_trace::id(pBufferResource),
										view.BufferLocation, view.SizeInBytes, view.StrideInBytes, unsigned(vbid));
#endif
							}
							pCommand->IASetVertexBuffers(0, vertexBufferViews.size(), vertexBufferViews.data());
						}


						if (drawInfo.drawIndexed)
						{
							auto& indexBufferData = drawcall.GetIndexBuffer();
							auto pBufferResource = resourceManager.GetBufferD3D12Resource(indexBufferData.indexBufferHandle);

							// The view starts at a byte offset. DrawIndexedInstanced's
							// StartIndexLocation is an element offset within that view.
							const auto offset = indexBufferData.indexBufferOffset;
							auto const range = BoundRange(resourceManager, indexBufferData.indexBufferHandle, pBufferResource);
							auto const width = range.length;
							const UINT stride = indexBufferData.indexBufferType == EIndexBufferType::e16 ? 2u : 4u;
							D3D12_INDEX_BUFFER_VIEW bufferView{};
							bufferView.BufferLocation = ViewAddress(pBufferResource, range, offset, width - offset);
							bufferView.SizeInBytes = static_cast<UINT>(width - offset);
							bufferView.Format = indexBufferData.indexBufferType == EIndexBufferType::e16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
							pCommand->IASetIndexBuffer(&bufferView);
							GS_BIND(pCommand, resourceManager, indexBufferData.indexBufferHandle, pBufferResource,
								EResourceUsage::eIndexInput, false, range.base + offset, bufferView.SizeInBytes);
#ifdef CA_SHADER_LIFETIME_PROBES
							if (indexBufferData.indexBufferHandle.IsIntternal())
								GS_EVENT("gibv cmd=%llu batch=%u obj=%llu res=%llu addr=%llu size=%u stride=%u start=%u count=%u",
									gs_trace::id(pCommand), traceBatch, TraceObject(indexBufferData.indexBufferHandle),
									gs_trace::id(pBufferResource), bufferView.BufferLocation, bufferView.SizeInBytes,
									stride, drawInfo.indexOffset, drawInfo.indexCount);
#endif
							pCommand->DrawIndexedInstanced(drawInfo.indexCount, drawInfo.instanceCount, drawInfo.indexOffset, drawInfo.vertexOffset, drawInfo.firstInstanceID);
						}
						else
						{
							pCommand->DrawInstanced(drawInfo.vertexCount, drawInfo.instanceCount, drawInfo.vertexOffset, drawInfo.firstInstanceID);
#ifdef CA_SHADER_LIFETIME_PROBES
							alias_probe::Record(pCommand, "draw");
							if (allocation_probe::tracing) printf("[alloc-draw] pass=%u\n", passID);
							if (block_probe::tracing) printf("[block] draw pass=%u\n", passID);
#endif
						}
						GS_EVENT("draw cmd=%llu batch=%u seq=%u pass=%u indexed=%u count=%u instances=%u",
							gs_trace::id(pCommand), traceBatch, ++traceOrder, static_cast<unsigned>(rasterPassID),
							unsigned(drawInfo.drawIndexed), unsigned(drawInfo.drawIndexed ? drawInfo.indexCount : drawInfo.vertexCount),
							unsigned(drawInfo.instanceCount));
					}
				}

				pCommand->EndRenderPass();

				if (pTiming != nullptr)
				{
					pTiming->RecordPassEnd(pCommand, EGPUQueueType::eDirect);
				}
			}

			//Compute Passes
			for (int computePassID : executeBatch.computePassRefs)
			{
				auto& computeData = computePassGPUData[computePassID];
				auto& pass = owningGraph.GetComputePasses()[computePassID];

				auto pCommand = getComputeCmd(pass.asyncCompute);

				// 实际记录的队列（任务 2.1 / spec 场景二）：没请求异步时记在 direct 上，
				// 结果必须如实报 eDirect，不能按 pass 类型伪报成 compute。
				EGPUQueueType const computeQueueType = pass.asyncCompute
					? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
				if (pTiming != nullptr)
				{
					pTiming->RecordPassBegin(pCommand, computeQueueType, EGPUTimedPassType::eCompute
						, static_cast<uint32_t>(computePassID)
						, GetComputePassTimingName(static_cast<uint32_t>(computePassID)));
				}

				for (int dispatchID = 0; dispatchID < computeData.dispatchs.size(); ++dispatchID)
				{
					executeBatch.ExecuteBefore({ Stage::eComputePass, uint32_t(computePassID), uint32_t(dispatchID) }, pCommand);
					auto& dispatchData = computeData.dispatchs[dispatchID];
					auto& dispatchInfo = pass.dispatchs[dispatchID];
					pCommand->SetPipelineState(dispatchData.pipelineInstances->Get().Get());
					pCommand->SetComputeRootSignature(dispatchData.pipelineInstances->GetRootSignature().Get());

					//Bind Descriptor Tables
					{
						int resourceHeapID = dispatchData.pipelineInstances->GetResourceHeapParamID();
						int samplerHeapID = dispatchData.pipelineInstances->GetSamplerHeapParamID();
						bool hasResourceHeap = resourceHeapID != -1;
						bool hasSamplerHeap = samplerHeapID != -1;
						//Descriptor Table Should Match Root Signature Param ID
						if (hasResourceHeap)
						{
							pCommand->SetComputeRootDescriptorTable(resourceHeapID
								, dispatchData.pResourceBindingInstance->GetBindingInfo().descriptorAllocation.GPUHandle());
							GS_EVENT("descriptor cmd=%llu table=%llu",
								gs_trace::id(pCommand), gs_trace::id(dispatchData.pResourceBindingInstance->GetBindingInfo().descriptorAllocation.GPUHandle().ptr));
							GS_SHADER_BIND(pCommand, resourceManager, *dispatchData.pResourceBindingInstance, EShaderTypeMask::eComp);
						}
						if (hasSamplerHeap)
						{
							pCommand->SetComputeRootDescriptorTable(samplerHeapID
								, dispatchData.pResourceBindingInstance->GetBindingInfo().samplerAllocation.GPUHandle());
						}
					}
					pCommand->Dispatch(dispatchInfo.x, dispatchInfo.y, dispatchInfo.z);
					GS_EVENT("dispatch cmd=%llu batch=%u seq=%u pass=%u x=%u y=%u z=%u",
						gs_trace::id(pCommand), traceBatch, ++traceOrder, static_cast<unsigned>(computePassID),
						dispatchInfo.x, dispatchInfo.y, dispatchInfo.z);
#ifdef CA_SHADER_LIFETIME_PROBES
					if (buffer_audit::Get().run)
						buffer_audit::Get().Record({gs_trace::execution.load(), gs_trace::id(pCommand), 0, 0, 0});
					if (!alias_probe::mode.empty())
						for (auto const& cb : dispatchData.pResourceBindingInstance->GetBindingInfo().cbufferBindings)
							if ((cb.usingStages & EShaderTypeMask::eComp) != 0)
								alias_probe::Record(pCommand, "cbread", nullptr, cb.pCBufferStruct);
					alias_probe::Record(pCommand, "dispatch");
#endif
				}

				if (pTiming != nullptr)
				{
					pTiming->RecordPassEnd(pCommand, computeQueueType);
				}
			}

			//Transfer Passes
			for (int transferPassID : executeBatch.transferPassRefs)
			{
				auto& dataHolder = owningGraph.GetUploadDataHolder();
				auto pCommand = getDirectCmd();
				GPUDataTransfers const& transferPass = owningGraph.GetDataTransfers()[transferPassID];
				if (!externalCopies.empty())
					for (auto const& copy : externalCopies[transferPassID]) RecordExternalTextureCopy(*pCommand, copy);
				for (auto& imageUploads : transferPass.m_ImageDataUploads)
				{
					auto&& [targetImageHandle, dataRef] = imageUploads;
					auto pImageResource = resourceManager.GetImageD3D12Resource(targetImageHandle);

					D3D12_PLACED_SUBRESOURCE_FOOTPRINT layouts;
					UINT numRows;
					UINT64 rowSizeInBytes;
					UINT64 totalBytes;
					D3D12_RESOURCE_DESC resourceDesc = pImageResource->GetDesc();
					const UINT subresourceNum = 1;
					pBackend->GetDevice()->GetCopyableFootprints(&resourceDesc
						, 0
						, subresourceNum
						, 0
						, &layouts, &numRows, &rowSizeInBytes, &totalBytes);

					gpu_memory::Measurement payload;
					auto& memory = pBackend->GetMemoryDiagnostics();
					if (memory.Enabled())
					{
						auto slice = gpu_memory::Product(rowSizeInBytes, numRows);
						if (slice) payload = gpu_memory::Product(*slice, layouts.Footprint.Depth);
						if (!payload) memory.Fail();
					}
					ID3D12Resource* stagingBuffer = linearMemoryManager.AllocUploadStagingBuffer(totalBytes, payload);
					D3D12_SUBRESOURCE_DATA subresourceData{};
					subresourceData.pData = dataRef.copied ? dataHolder.GetPtr(dataRef.dataIndex) : dataRef.pData;
					{
						size_t rowPitch;
						size_t slicePitch;
						ThrowIfFailed(DirectX::ComputePitch(resourceDesc.Format, resourceDesc.Width, resourceDesc.Height
							, rowPitch, slicePitch, DirectX::CP_FLAGS_NONE));
						subresourceData.RowPitch = rowPitch;
						subresourceData.SlicePitch = slicePitch;
					}
					if (UpdateSubresources(pCommand, pImageResource, stagingBuffer, 0,
						subresourceNum, totalBytes, &layouts, &numRows, &rowSizeInBytes, &subresourceData) == 0)
						ThrowIfFailed(E_FAIL);
					GS_BIND(pCommand, resourceManager, targetImageHandle, pImageResource, EResourceUsage::eCopy,
						true, GPUTextureView::CreateDefaultForRenderTarget());
				}
				uint32_t copyIndex = 0;
				for (auto& bufferUploads : transferPass.m_BufferDataUploads)
				{
					auto&& [targetBufferHandle, dataRef] = bufferUploads;
					auto pBufferResource = resourceManager.GetBufferD3D12Resource(targetBufferHandle);
					auto const destination = ResolveBytes(BoundRange(resourceManager, targetBufferHandle, pBufferResource),
						pBufferResource, dataRef.dstOffset, dataRef.dataSize);
					if (dataRef.dataSize > SIZE_MAX)
						throw BufferUploadRecordingError("Missing buffer or invalid destination range");

					void const* pData = dataRef.storage.get();
					if (!pData && dataRef.copied)
					{
						if (dataRef.dataIndex > dataHolder.m_Data.size() ||
							dataRef.dataSize > dataHolder.m_Data.size() - dataRef.dataIndex)
							throw BufferUploadRecordingError("Invalid graph upload data range");
						pData = dataHolder.GetPtr(dataRef.dataIndex);
					}
					else if (!pData)
						pData = dataRef.pData;
					if (!pData) throw BufferUploadRecordingError("Missing buffer upload source data");

					auto const range = linearMemoryManager.StageBufferUpload(pData, dataRef.dataSize);
					executeBatch.ExecuteBefore({ Stage::eTransferPass, uint32_t(transferPassID), copyIndex++ }, pCommand);
					pCommand->CopyBufferRegion(pBufferResource, destination, range.resource, range.offset, range.size);
					GS_BIND(pCommand, resourceManager, targetBufferHandle, pBufferResource,
						EResourceUsage::eCopy, true, destination, range.size);
#ifdef CA_SHADER_LIFETIME_PROBES
					if (targetBufferHandle.IsIntternal())
						GS_EVENT("gcopy cmd=%llu batch=%u obj=%llu res=%llu src=%llu srcOffset=%llu offset=%llu size=%llu",
							gs_trace::id(pCommand), traceBatch, TraceObject(targetBufferHandle), gs_trace::id(pBufferResource),
							gs_trace::id(range.resource), range.offset, destination, range.size);
					split_probe::Record(pCommand, split_probe::Kind::Copy, pBufferResource);
					alias_probe::Record(pCommand, "upload", pBufferResource);
#endif
				}
			}

			// 查询解析必须在命令列表 Close() 之前记录（任务 2.1）：只解析本批次新写的槽位区间。
			if (pTiming != nullptr)
			{
				pTiming->ResolveRecordedRange(pDirectCmd, EGPUQueueType::eDirect, timingSlotBeginDirect);
				pTiming->ResolveRecordedRange(pComputeCmd, EGPUQueueType::eCompute, timingSlotBeginCompute);
			}

			ThrowIfFailed(commands.Close());
		}

		void AssignFenceIDs(uint64_t& directFenceCounter
			, uint64_t& computeFenceCounter
			, GPUExecutionBatch const& executionBatch)
		{
			aquireBarrierSignals.AssignSignals(executionBatch.aquireBarriersEmitFenceQueues, directFenceCounter, computeFenceCounter);
			bodySignals.AssignSignals(executionBatch.bodyCommandsEmitFenceQueues, directFenceCounter, computeFenceCounter);
			releaseSignals.AssignSignals(executionBatch.releaseBarriersEmitFenceQueues, directFenceCounter, computeFenceCounter);
			finalSignals = aquireBarrierSignals.Greater(bodySignals).Greater(releaseSignals);
		}

		void FindWaitFenceIDs(castl::vector<BatchExecutionContext> const& allcommand
			, GPUExecutionBatch const& executionBatch)
		{
			//computeWaitingDirectFence = 0;
			//directWaitingComputeFence = 0; 
			waitSignals = {};
			for (int batchID : executionBatch.computeWaitingDirectBatches)
			{
				waitSignals.directSignal = std::max(waitSignals.directSignal, allcommand[batchID].finalSignals.directSignal);
			}
			for (int batchID : executionBatch.directWaitingComputeBatches)
			{
				waitSignals.computeSignal = std::max(waitSignals.computeSignal, allcommand[batchID].finalSignals.computeSignal);
			}
		}

		void CollectCommands(BatchCommandExecutionRanges& ranges, GPUExecutionBatch const& batch)
		{
			if (batch.StartsRange() && !ranges.ranges.empty() && !ranges.ranges.back().isSignaled())
				ranges.ranges.emplace_back();
			auto& aquireRange = ranges.EnsureNonSignaledRange();
			if (batch.directWaitComputePoint || batch.computeWaitDirectPoint)
			{
				aquireRange.directQueueRange.externalWaitPoint = batch.directWaitComputePoint;
				aquireRange.computeQueueRange.externalWaitPoint = batch.computeWaitDirectPoint;
			}
			waitSignals.Wait(aquireRange);
			aquireCommands.CollectCommands(aquireRange);
			aquireBarrierSignals.Signals(aquireRange);

			auto& executionRange = ranges.EnsureNonSignaledRange();
			aquireBarrierSignals.Wait(executionRange);
			if (pDirectCmd)
			{
				executionRange.directQueueRange.commands.push_back(pDirectCmd);
				executionRange.directQueueRange.bodies.push_back(&batch);
			}
			if (pComputeCmd)
			{
				executionRange.computeQueueRange.commands.push_back(pComputeCmd);
				executionRange.computeQueueRange.bodies.push_back(&batch);
			}
			bodySignals.Signals(executionRange);

			if ((batch.releaseDirectWaitCompute || batch.releaseComputeWaitDirect) &&
				!ranges.ranges.back().isSignaled()) ranges.ranges.emplace_back();
			auto& releaseRange = ranges.EnsureNonSignaledRange();
			if (batch.releaseDirectWaitCompute) releaseRange.directQueueRange.externalWaitPoint = batch.releaseDirectWaitCompute;
			if (batch.releaseComputeWaitDirect) releaseRange.computeQueueRange.externalWaitPoint = batch.releaseComputeWaitDirect;
			bodySignals.Wait(releaseRange);
			releaseCommands.CollectCommands(releaseRange);
			releaseSignals.Signals(releaseRange);
		}

	};

	void Execute(RenderBackend_D3D12* pBackend
		, GPUGraph const& owningGraph
		, CommandListManager& commandListMgr
		, LinearMemoryManager& linearMemoryManager
		, D3D12GraphLocalResourceManager& resourceManager
		, CPUDescriptorAllocatorSet& cpuDescriptorAllocatorSet
		, GPUDescriptorHeap& resourceHeap
		, GPUDescriptorHeap& samplerHeap
		, castl::vector<GPUExecutionBatch> const& executeBatchs
		, castl::vector<RenderPassGPUData> const& rasterPassGPUData
		, castl::vector<ComputePassGPUData> const& computePassGPUData
		, GPUFrameManager::PFrameContext& pFrameContext
		, ExternalTextureCopies const& externalCopies
		, D3D12GPUTiming* pTiming
		, GraphSubmissionResult& result
	)
	{
		std::vector<BatchExecutionContext> contexts(executeBatchs.size());
		for (int executeBatchID = 0; executeBatchID < executeBatchs.size(); ++executeBatchID)
		{
			auto& executeBatch = executeBatchs[executeBatchID];
			BatchExecutionContext& batchContext = contexts[executeBatchID];
			try
			{
#ifdef CA_SHADER_LIFETIME_PROBES
				traceBatch = executeBatchID;
				traceOrder = 0;
				split_probe::trace.batch = alias_probe::batch = executeBatchID;
#endif
				batchContext.Record(pBackend
					, owningGraph
					, commandListMgr
					, linearMemoryManager
					, resourceManager
					, cpuDescriptorAllocatorSet
					, resourceHeap
					, samplerHeap
					, executeBatch
					, rasterPassGPUData
					, computePassGPUData
					, pFrameContext
					, externalCopies
					, pTiming);
			}
			catch (BufferUploadRecordingError const&)
			{
				result.Fail(GraphError::Recording);
				throw;
			}
			catch (HrException const&)
			{
				result.Fail(GraphError::Recording);
				throw;
			}
			catch (std::bad_alloc const&)
			{
				result.Fail(GraphError::Recording);
				throw;
			}
		}

		FrameLocalFences& frameLocalFences = pFrameContext->GetResourceManager().GetFrameLocalFences();
		// Each batch can signal at acquire, body and release. UINT64_MAX is
		// reserved for device removal. Check before enqueueing any queue work.
		const uint64_t limit = (UINT64_MAX - 2) - 3ull * executeBatchs.size();
		if (frameLocalFences.directValue > limit || frameLocalFences.computeValue > limit)
			throw std::overflow_error("D3D12 frame-local fence exhausted");
		for (int executeBatchID = 0; executeBatchID < executeBatchs.size(); ++executeBatchID)
		{
			auto& executeBatch = executeBatchs[executeBatchID];
			BatchExecutionContext& batchContext = contexts[executeBatchID];
			batchContext.AssignFenceIDs(frameLocalFences.directValue, frameLocalFences.computeValue, executeBatch);
		}
		for (int executeBatchID = 0; executeBatchID < executeBatchs.size(); ++executeBatchID)
		{
			auto& executeBatch = executeBatchs[executeBatchID];
			BatchExecutionContext& batchContext = contexts[executeBatchID];
			batchContext.FindWaitFenceIDs(contexts, executeBatch);
		}

		BatchCommandExecutionRanges executionRanges;
		for (int executeBatchID = 0; executeBatchID < executeBatchs.size(); ++executeBatchID)
		{
			auto& executeBatch = executeBatchs[executeBatchID];
			BatchExecutionContext& batchContext = contexts[executeBatchID];
			batchContext.CollectCommands(executionRanges, executeBatch);
		}

		// A queue wait must refer to a signal from an earlier combined range.
		// This also rules out cycles and dependencies on future local values.
		uint64_t lastDirect = 0, lastCompute = 0;
		uint64_t directWaited = 0, computeWaited = 0;
		auto coalesce = [](uint64_t& point, uint64_t& waited) {
			if (point <= waited) point = 0;
			else waited = point;
		};
		for (auto& range : executionRanges.ranges)
		{
			coalesce(range.directQueueRange.externalWaitPoint, directWaited);
			coalesce(range.computeQueueRange.externalWaitPoint, computeWaited);
			if (range.directQueueRange.waitingFenceID > lastCompute ||
				range.computeQueueRange.waitingFenceID > lastDirect)
			{
				result.Fail(GraphError::Validation);
				return;
			}
			if (auto signal = range.directQueueRange.signalFenceID) lastDirect = signal;
			if (auto signal = range.computeQueueRange.signalFenceID) lastCompute = signal;
		}
		for (auto& range : executionRanges.ranges)
		{
			graph_probe::Span submit(CA_GRAPH_STAGE("submit"));
			try
			{
#ifdef CA_SHADER_LIFETIME_PROBES
				++alias_probe::range;
#endif
				range.Submit(pBackend, frameLocalFences, *pFrameContext, result);
			}
			catch (...)
			{
				// Preserve a more specific wait or signal failure already set by Submit.
				result.Fail(GraphError::Submit);
				throw;
			}
		}

	}

	void PresentWindows(GPUGraph const& owningGraph, RenderBackend_D3D12* backend, GraphSubmissionResult& result)
	{
		for (auto& backBufferImage : owningGraph.GetFinalizePass().m_PresentBackBuffers)
		{
			WindowContext* pWindow = backBufferImage.GetWindowPtr<WindowContext>();
			// editor-window-panel（⑩ 展示证明）：若该窗口登记了 backbuffer 呈现前捕获
			//（Readback(Backbuffer) 登记），在 IDXGISwapChain::Present 之前把已渲染的 backbuffer 拷走。
			backend->CaptureRequestedBackbuffer(pWindow);
			graph_probe::Span present(CA_GRAPH_STAGE("present"));
			++result.presentAttempts;
			HRESULT const hr = pWindow->Present();
			if (FAILED(hr))
			{
				result.Fail(GraphError::Present);
				ThrowIfFailed(hr);
			}
			if (hr == S_OK) ++result.presentSuccesses;
		}
	}

	void InitArraySizes(GPUGraph const& owningGraph,
		castl::vector<PassRWState>& passRWStates,
		castl::vector<PassRWState>& computePassRWStates,
		castl::vector<PassRWState>& transferPassRWStates,
		castl::vector<RenderPassGPUData>& rasterPassGPUDataList,
		castl::vector<ComputePassGPUData>& computePassGPUDataList
	)
	{
		passRWStates.resize(owningGraph.GetRenderPasses().size());
		rasterPassGPUDataList.resize(owningGraph.GetRenderPasses().size());
		for (size_t rasterPassID = 0; rasterPassID < owningGraph.GetRenderPasses().size(); ++rasterPassID)
		{
			auto& pass = owningGraph.GetRenderPasses()[rasterPassID];
			auto& passData = rasterPassGPUDataList[rasterPassID];
			passData.drawcallBatchs.resize(pass.GetDrawCallBatches().size());
			for (size_t drawcalBatchID = 0; drawcalBatchID < pass.GetDrawCallBatches().size(); ++drawcalBatchID)
			{
				passData.drawcallBatchs[drawcalBatchID].drawcalls.resize(pass.GetDrawCallBatches()[drawcalBatchID].m_DrawCalls.size());
			}
		}
		computePassRWStates.resize(owningGraph.GetComputePasses().size());
		computePassGPUDataList.resize(owningGraph.GetComputePasses().size());
		for (size_t computePassID = 0; computePassID < owningGraph.GetComputePasses().size(); ++computePassID)
		{
			auto& pass = owningGraph.GetComputePasses()[computePassID];
			auto& passData = computePassGPUDataList[computePassID];
			passData.dispatchs.resize(pass.dispatchs.size());
		}
		transferPassRWStates.resize(owningGraph.GetDataTransfers().size());
	}

	void D3D12GPUGraphExecutor::CompileAndExecute(GPUGraph const& owningGraph, GPUFrameManager::PFrameContext&& frameContext,
		GraphSubmissionResult& result)
	{
		graph_probe::Span phase(CA_GRAPH_STAGE("compile"));
		//Setup Frame Context
		m_CurrentFrameContext = castl::move(frameContext);
		// Only the successful command ranges retain frozen records. Resource
		// handles have their own frame ownership even on a partial submit.
		struct RecordingScope
		{
			FrameContext& frame;
			~RecordingScope() { frame.DropRecording(); }
		} recording{ *m_CurrentFrameContext };

		for (auto const& pass : owningGraph.GetDataTransfers())
			for (auto const& [target, data] : pass.m_BufferDataUploads)
				if (target.IsIntternal() && !owningGraph.GetBufferManager().GetDescriptor(target.GetKey()))
				{
					CA_LOG_ERR("D3D12 buffer upload to {}: destination was not allocated", target.GetName());
					result.Fail(GraphError::Recording);
					return;
				}

		auto& frameBoundResourceManager = m_CurrentFrameContext->GetResourceManager();

		auto& descriptorAllocatorSet = frameBoundResourceManager.GetDescriptorAllocatorSet();
		auto& commandListManager = frameBoundResourceManager.GetCommandListManager();
		auto& stagingMemoryAllocator = frameBoundResourceManager.GetStagingMemoryManager();
		auto& resourceGPUHeap = frameBoundResourceManager.GetResourceGPUHeap();
		auto& samplerGPUHeap = frameBoundResourceManager.GetSamplerGPUHeap();
		auto& aliasesdMemoryAllocator = frameBoundResourceManager.GetAliasedMemoryAllocator();

		m_LocalResourceManager.SetAllocator(&aliasesdMemoryAllocator);
#ifdef CA_SHADER_LIFETIME_PROBES
		if (alias_probe::Mode("cycle") && !TestAliasAllocatorCycles(GetApp()))
			throw std::runtime_error("alias allocator cycle mismatch");
#endif
		//收集当前图中所有的资源
		//并注册到m_LocalResourceManager中
		//整理每个pass的读写状态
		castl::vector<PassRWState> passRWStates;
		castl::vector<PassRWState> computePassRWStates;
		castl::vector<PassRWState> transferPassRWStates;
		PassRWState finalizePassRWStates;
		castl::vector<RenderPassGPUData> rasterPassGPUDataList;
		castl::vector<ComputePassGPUData> computePassGPUDataList;
		//GPUFinalizeBatch finalizeBatch;
		InitArraySizes(owningGraph
			, passRWStates, computePassRWStates, transferPassRWStates
			, rasterPassGPUDataList, computePassGPUDataList
		);
		phase.Next(CA_GRAPH_STAGE("resources"));
		try
		{
			Prepare(owningGraph
				, GetApp()
				, m_LocalResourceManager
				, m_ShaderResourceInstances
				, passRWStates, computePassRWStates, transferPassRWStates, finalizePassRWStates
				, rasterPassGPUDataList
				, computePassGPUDataList);
		}
		catch (std::invalid_argument const& e)
		{
			CA_LOG_ERR("D3D12 graph stage=description reason={}", e.what());
			result.Fail(GraphError::Validation);
			return;
		}
		physical_buffer::Plan buffers{ *m_CurrentFrameContext, result.points.generation };
		if (!buffers.Collect(owningGraph, passRWStates, computePassRWStates, transferPassRWStates,
			rasterPassGPUDataList, computePassGPUDataList))
		{
			result.Fail(GraphError::Validation);
			return;
		}

		//整理出多个连续的无依赖batch
		castl::vector<GPUExecutionBatch> executionBatchs;
		// Reserve a batch for release barriers on a previous graph's queue.
		executionBatchs.emplace_back();
		phase.Next(CA_GRAPH_STAGE("compile"));
		BuildDependencyFreeBatchs(owningGraph
			, passRWStates
			, computePassRWStates
			, transferPassRWStates
			, finalizePassRWStates
			, executionBatchs
		);

		//统计资源的生命周期
		castl::unordered_map<ImageHandle, ResourceUsageRangeData> imageLifeTimes;
		castl::unordered_map<BufferHandle, ResourceUsageRangeData> bufferLifeTimes;
		castl::unordered_map<D3D12ConstantSource const*, CBufferUsageData> cbufferLifeTimes;
		BuildResourceUsageRanges(imageLifeTimes, bufferLifeTimes, cbufferLifeTimes, executionBatchs);
		// Snapshot independent strong references, since a recorded shader
		// structure can subsequently be rebound to another resource.
		for (auto const& item : imageLifeTimes)
		{
			auto const& image = item.first;
			if (image.GetType() == ImageHandle::ImageType::External)
			{
				// Pin the native owner even when this binding is a non-owning view.
				auto owner = image.GetTexturePtr<D3DImageObject>()->SubmissionOwner();
				m_CurrentFrameContext->RetainImage(owner ? ImageHandle(owner) : image);
			}
			else if (!image.IsIntternal()) m_CurrentFrameContext->RetainImage(image);
		}

		//依据资源的生命周期实际分配资源
		phase.Next(CA_GRAPH_STAGE("resources"));
		try
		{
			m_LocalResourceManager.PlanBufferPages(bufferLifeTimes);
			if (!buffers.CheckOwners(m_LocalResourceManager))
			{
				result.Fail(GraphError::Validation);
				return;
			}
			physical_buffer::ProjectPages(owningGraph, m_LocalResourceManager, executionBatchs, bufferLifeTimes);
			if (!graph_alias::Prepare(owningGraph, m_LocalResourceManager, m_ConstantBufferManager,
				executionBatchs, imageLifeTimes, bufferLifeTimes, cbufferLifeTimes) ||
				!buffers.CheckPlacements(m_LocalResourceManager))
			{
				m_LocalResourceManager.DiscardUnboundPlacements();
				result.Fail(GraphError::Validation);
				return;
			}
			if (!physical_buffer::ValidateInputAssembly(owningGraph, m_LocalResourceManager, rasterPassGPUDataList))
			{
				CA_LOG_ERR("D3D12 input assembly exceeds logical buffer");
				m_LocalResourceManager.DiscardUnboundPlacements();
				result.Fail(GraphError::Recording);
				return;
			}
		}
		catch (std::invalid_argument const& e)
		{
			m_LocalResourceManager.DiscardUnboundPlacements();
			CA_LOG_ERR("D3D12 graph invalid input: {}", e.what());
			result.Fail(GraphError::Validation);
			return;
		}
		catch (std::bad_alloc const&)
		{
			m_LocalResourceManager.DiscardUnboundPlacements();
			result.Fail(GraphError::Acquire);
			return;
		}
		catch (HrException const& e)
		{
			m_LocalResourceManager.DiscardUnboundPlacements();
			result.Fail(GraphAllocationError(e.Error()));
			return;
		}
		for (auto const& pass : owningGraph.GetDataTransfers())
			for (auto const& [target, data] : pass.m_BufferDataUploads)
				// Validate each logical range at its recording position, before staging
				// that copy. Preserve earlier reservations on a later recording failure.
				if (!m_LocalResourceManager.GetBufferD3D12Resource(target))
				{
					CA_LOG_ERR("D3D12 buffer upload to {}: missing native destination", target.GetName());
					m_LocalResourceManager.DiscardUnboundPlacements();
					result.Fail(GraphError::Recording);
					return;
				}
		//为资源创建 descriptor
		//TODO:似乎不用在这里构建Resource View，在下面做
		//m_LocalResourceManager.PrepareResourceDescriptors(descriptorAllocatorSet);
		//构建每个shader实例的资源绑定集合
		m_ShaderResourceInstances.for_each([&](auto& shaderSet, castl::shared_ptr<GPUResourceBindingInstance>& pInstance)->void
		{
			pInstance->BuildDescriptors(m_LocalResourceManager
				, descriptorAllocatorSet
				, resourceGPUHeap
				, samplerGPUHeap
				, m_ConstantBufferManager);
		});

		//创建PipelineBarriers, 目前确保在资源创建完毕后再调用
		castl::vector<ExternalGraphAccess> trackedAccesses;
		castl::vector<PendingBufferSplit> bufferSplits;
		castl::vector<PendingTextureSplit> textureSplits;
		PrepareBatchResourceBarriers(owningGraph
			//, finalizeBatch
			, executionBatchs
			, imageLifeTimes
			, bufferLifeTimes
			, cbufferLifeTimes
			, m_ConstantBufferManager
			, m_LocalResourceManager
			, trackedAccesses, bufferSplits, textureSplits);

		//创建PSO:TODO 并行化
		BuildPipelineStates(GetApp()
			, owningGraph
			, m_LocalResourceManager
			, rasterPassGPUDataList
			, computePassGPUDataList);


		ExternalTextureCopies externalCopies;
		if (HasBorrowedTextures(owningGraph))
		{
			externalCopies.resize(owningGraph.GetDataTransfers().size());
			if (!PrepareExternalTextureCopies(*GetApp(), owningGraph, m_LocalResourceManager, externalCopies))
			{
				result.Fail(GraphError::Validation);
				return;
			}

			// Preserve declaration order across actual queues around an
			// external transfer, including a readback-only stage.
			for (size_t i = 0; i < executionBatchs.size(); ++i)
			{
				auto& transfer = executionBatchs[i];
				if (!transfer.orderedTransfer) continue;
				for (size_t j = 0; j < executionBatchs.size(); ++j)
				{
					auto& compute = executionBatchs[j];
					if (!compute.anyComputeQueueOperations) continue;
					if (j < i)
					{
						compute.releaseBarriersEmitFenceQueues |= EGPUQueueType::eCompute;
						transfer.directWaitingComputeBatches.insert(static_cast<uint32_t>(j));
					}
					else if (j > i)
					{
						transfer.releaseBarriersEmitFenceQueues |= EGPUQueueType::eDirect;
						compute.computeWaitingDirectBatches.insert(static_cast<uint32_t>(i));
					}
				}
			}
		}
		ResolveBufferSplits(executionBatchs, bufferSplits);
		for (auto const& candidate : textureSplits)
		{
			auto acquire = candidate.transition;
			if (CanSplitInRange(executionBatchs, candidate.producer, candidate.consumer))
			{
				auto release = candidate.transition;
				release.SyncAfter = D3D12_BARRIER_SYNC_SPLIT;
				acquire.SyncBefore = D3D12_BARRIER_SYNC_SPLIT;
				executionBatchs[candidate.producer].GetReleaseBarriers(candidate.queue).AddImageBarrier(candidate.handle, release);
			}
			executionBatchs[candidate.consumer].GetAquireBarriers(candidate.queue).AddImageBarrier(candidate.handle, acquire);
		}
		auto finishBorrow = [&]()
		{
			if (externalCopies.empty()) return;
			auto waitForSubmission = [&]()
			{
				if (m_CurrentFrameContext->HasUnconfirmedSubmission())
					ThrowIfFailed(E_FAIL);
				m_CurrentFrameContext->GPUWaitIdle();
			};
			try
			{
#ifndef NDEBUG
				if (g_FailNextBorrowedGraphWait && !result.points.Empty())
				{
					g_FailNextBorrowedGraphWait = false;
					ThrowIfFailed(E_FAIL);
				}
#endif
				waitForSubmission();
			}
			catch (...)
			{
				if (SUCCEEDED(GetDevice()->GetDeviceRemovedReason()))
				{
					try
					{
						if (m_CurrentFrameContext->HasUnconfirmedSubmission()) GetApp()->WaitIdle();
						else
						{
							try { waitForSubmission(); }
							catch (...) { GetApp()->WaitIdle(); }
						}
					}
					catch (...)
					{
						if (SUCCEEDED(GetDevice()->GetDeviceRemovedReason())) std::terminate();
					}
				}
				result.Fail(FAILED(GetDevice()->GetDeviceRemovedReason())
					? GraphError::DeviceLost : GraphError::Wait);
			}
			if (result.error == GraphError::DeviceLost) return;
			for (auto queue : { EGPUQueueType::eDirect, EGPUQueueType::eCompute })
				if (result.points.Value(queue)) result.Completed(queue);
		};

		phase.Next(CA_GRAPH_STAGE("record"));
		try
		{
			Execute(GetApp()
				, owningGraph
				, commandListManager
				, stagingMemoryAllocator
				, m_LocalResourceManager
				, descriptorAllocatorSet
				, resourceGPUHeap
				, samplerGPUHeap
				//, finalizeBatch
				, executionBatchs
				, rasterPassGPUDataList
				, computePassGPUDataList
				, m_CurrentFrameContext
				, externalCopies
				, m_pTiming
				, result);
		}
		catch (...)
		{
			GetApp()->SignalGraphQueues(*m_CurrentFrameContext, result);
			finishBorrow();
			throw;
		}

		phase.Next(CA_GRAPH_STAGE("submit"));
		GetApp()->SignalGraphQueues(*m_CurrentFrameContext, result);
		finishBorrow();
		if (result.Failed()) return;

		phase.Next(CA_GRAPH_STAGE("retire"));
		ApplyExternalResourceStates(owningGraph, imageLifeTimes, bufferLifeTimes);
		PublishExternalAccess(trackedAccesses, result.points);
#ifdef CA_SHADER_LIFETIME_PROBES
		if (!alias_probe::mode.empty()) printf("[alias] publish success=1\n");
#endif

		PresentWindows(owningGraph, GetApp(), result);
		if (!result.Failed() && !externalCopies.empty())
		{
			try { ReadExternalTextureResults(externalCopies); }
			catch (HrException const&)
			{
				result.Fail(FAILED(GetDevice()->GetDeviceRemovedReason())
					? GraphError::DeviceLost : GraphError::Wait);
			}
		}

		Reset();
	}
#ifndef NDEBUG
	extern "C" __declspec(dllexport) void TestGraphReadBeforeOverwrite(uint64_t* waits)
	{
		GPUResourceAccess resource;
		GPUCompletionSet use;
		use.owner = 1;
		use.generation = 1;
		use.Add({ EGPUQueueType::eCompute, 3 });
		resource.Publish(true, use);
		use.Add({ EGPUQueueType::eCompute, 7 });
		resource.Publish(false, use);

		using ShaderCompilerSlang::EShaderResourceAccess;
		ResourceState const read{ EShaderResourceAccess::eReadOnly, EShaderTypeMask::eFrag,
			EResourceUsage::eShaderResource, EGPUQueueType::eDirect, true };
		ResourceState const overwrite{ EShaderResourceAccess::eWriteOnly, EShaderTypeMask::eNone,
			EResourceUsage::eCopy, EGPUQueueType::eDirect, true };
		ResourceUsageRangeData uses;
		uses.Expand(0, read);
		uses.Expand(1, overwrite);
		castl::vector<GPUExecutionBatch> batches(2);
		castl::vector<ExternalGraphAccess> tracked;
		TrackExternalAccess(resource, read, uses, batches, tracked);
		waits[0] = batches[0].directWaitComputePoint;
		waits[1] = batches[1].directWaitComputePoint;
	}
#endif

	void D3D12GPUGraphExecutor::Release()
	{
		m_LocalResourceManager.Release();
		m_ConstantBufferManager.Release();
		m_ShaderResourceInstances.clear([](auto& key, auto& instance)
		{
			instance->Release();
		});
	}
	void D3D12GPUGraphExecutor::Reset()
	{
		m_LocalResourceManager.Reset();
		m_ConstantBufferManager.Clear();
		//m_CurrentFrameContext->GPUWaitIdle();
		m_CurrentFrameContext = nullptr;
	}

	// ===================== vulkan-gpu-queries 任务 2.1：D3D12 逐 pass 计时 =====================
	// 实现放在这个已有 .cpp 里（不新增 .cpp）：新增源文件只有重新 configure 才会进 CMake 的
	// `file(GLOB_RECURSE ...)`，而本机当前连不上依赖的远端、无法重新 configure。理由同
	// `CRenderBackend.h` 里那段注释。计时辅助（tick 换算 / 名称规则 / fence 等待）在本文件顶部。

	D3D12GPUTiming::QueueState* D3D12GPUTiming::GetQueueState(EGPUQueueType queue)
	{
		if (queue == EGPUQueueType::eDirect)
		{
			return &m_Direct;
		}
		if (queue == EGPUQueueType::eCompute)
		{
			return &m_Compute;
		}
		return nullptr;
	}

	D3D12GPUTiming::QueueState const* D3D12GPUTiming::GetQueueState(EGPUQueueType queue) const
	{
		if (queue == EGPUQueueType::eDirect)
		{
			return &m_Direct;
		}
		if (queue == EGPUQueueType::eCompute)
		{
			return &m_Compute;
		}
		return nullptr;
	}

	bool D3D12GPUTiming::InitQueue(RenderBackend_D3D12* pBackend, EGPUQueueType queue, uint32_t passCount)
	{
		QueueState* pState = GetQueueState(queue);
		if (pState == nullptr || passCount == 0)
		{
			return true; // 未使用的队列不创建任何资源（design D4）
		}

		ComPtr<ID3D12Device> pDevice = pBackend->GetDevice();
		ComPtr<ID3D12CommandQueue> pQueue = (queue == EGPUQueueType::eCompute)
			? pBackend->GetComputeQueue() : pBackend->GetDirectQueue();
		if (pDevice == nullptr || pQueue == nullptr)
		{
			CA_LOG_ERR("D3D12GPUTiming: 队列 {} 不可用，无法创建计时查询", (queue == EGPUQueueType::eCompute) ? "compute" : "direct");
			return false;
		}

		// D3D12 的时间戳频率来自命令队列本身（direct 与 compute 可以不同）。
		UINT64 frequency = 0;
		if (FAILED(pQueue->GetTimestampFrequency(&frequency)) || frequency == 0)
		{
			CA_LOG_ERR("D3D12GPUTiming: 队列 {} 不支持时间戳（GetTimestampFrequency 失败）",
				(queue == EGPUQueueType::eCompute) ? "compute" : "direct");
			return false;
		}
		pState->timestampFrequency = frequency;
		pState->slotCount = passCount * 2; // 每条 pass 一对 begin/end

		D3D12_QUERY_HEAP_DESC heapDesc{};
		heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
		heapDesc.Count = pState->slotCount;
		heapDesc.NodeMask = 0;
		HRESULT hr = pDevice->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&pState->queryHeap));
		if (FAILED(hr) || pState->queryHeap == nullptr)
		{
			CA_LOG_ERR("D3D12GPUTiming: 创建时间戳查询堆失败（HRESULT 0x{:08X}）", static_cast<uint32_t>(hr));
			return false;
		}

		D3D12_RESOURCE_DESC bufferDesc{};
		bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		bufferDesc.Alignment = 0;
		bufferDesc.Width = static_cast<UINT64>(pState->slotCount) * sizeof(uint64_t);
		bufferDesc.Height = 1;
		bufferDesc.DepthOrArraySize = 1;
		bufferDesc.MipLevels = 1;
		bufferDesc.Format = DXGI_FORMAT_UNKNOWN;
		bufferDesc.SampleDesc.Count = 1;
		bufferDesc.SampleDesc.Quality = 0;
		bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		bufferDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

		D3D12_HEAP_PROPERTIES heapProps{};
		heapProps.Type = D3D12_HEAP_TYPE_READBACK;
		heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
		heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
		heapProps.CreationNodeMask = 1;
		heapProps.VisibleNodeMask = 1;

		// READBACK 堆的 CPU 回读缓冲：结果对象自己持有（design D5），不放进会被复用的帧上下文。
		auto& memory = pBackend->GetMemoryDiagnostics();
		auto mutation = memory.Mutate();
		hr = pDevice->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &bufferDesc,
			D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&pState->readbackBuffer.resource));
		if (FAILED(hr) || pState->readbackBuffer.resource == nullptr)
		{
			CA_LOG_ERR("D3D12GPUTiming: 创建计时回读缓冲失败（HRESULT 0x{:08X}）", static_cast<uint32_t>(hr));
			return false;
		}
		pState->readbackBuffer.receipt = d3d12_memory::TrackDirectReadback(memory, *pDevice.Get(),
			bufferDesc, bufferDesc.Width, "d3d12-committed-timing-readback");

		// 每条队列一个 fence：同一个 fence 上较大的信号值不能证明另一条队列也执行完，
		// 所以两条队列各等各的 fence。
		hr = pDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&pState->fence));
		if (FAILED(hr) || pState->fence == nullptr)
		{
			CA_LOG_ERR("D3D12GPUTiming: 创建计时 fence 失败（HRESULT 0x{:08X}）", static_cast<uint32_t>(hr));
			return false;
		}

		pState->ticks.resize(pState->slotCount, 0);
		return true;
	}

	std::unique_ptr<D3D12GPUTiming> D3D12GPUTiming::Create(
		RenderBackend_D3D12* pBackend,
		GPUGraph const& graph,
		uint64_t submissionID)
	{
		graph_probe::Span query(CA_GRAPH_STAGE("gpuQuery"));
		if (pBackend == nullptr || !pBackend->DeviceInited())
		{
			CA_LOG_ERR("D3D12GPUTiming: 后端未初始化，无法计时");
			return nullptr;
		}

		GPUTimingCapabilities const directCaps = pBackend->GetTimingCapabilities(EGPUQueueType::eDirect);
		GPUTimingCapabilities const computeCaps = pBackend->GetTimingCapabilities(EGPUQueueType::eCompute);

		// 按图**实际使用的队列**统计 pass 数：渲染 pass 走 direct；显式异步计算 pass 走 compute，
		// 未请求异步的计算 pass 走 direct（design D4）。
		uint32_t directPassCount = static_cast<uint32_t>(graph.GetRenderPasses().size());
		uint32_t computePassCount = 0;
		for (auto const& pass : graph.GetComputePasses())
		{
			if (!pass.asyncCompute)
			{
				++directPassCount;
				continue;
			}
			if (!computeCaps.passTimestamps)
			{
				CA_LOG_ERR("当前后端不支持计时：显式异步计算 pass 需要 compute 队列的时间戳，但该队列不支持");
				return nullptr;
			}
			++computePassCount;
		}

		if (directPassCount > 0 && !directCaps.passTimestamps)
		{
			CA_LOG_ERR("当前后端不支持计时：direct 队列的 passTimestamps 为 false，图里有 {} 条 direct pass", directPassCount);
			return nullptr;
		}
		if (directPassCount == 0 && computePassCount == 0)
		{
			CA_LOG_ERR("D3D12GPUTiming: 这张图没有可计时的渲染 / 计算 pass（传输与 finalize pass 不计时）");
			return nullptr;
		}

		auto pTiming = std::unique_ptr<D3D12GPUTiming>(new D3D12GPUTiming());
		pTiming->m_SubmissionID = submissionID;
		if (!pTiming->InitQueue(pBackend, EGPUQueueType::eDirect, directPassCount))
		{
			return nullptr;
		}
		if (!pTiming->InitQueue(pBackend, EGPUQueueType::eCompute, computePassCount))
		{
			return nullptr;
		}
		return pTiming;
	}

	uint32_t D3D12GPUTiming::SlotCount(EGPUQueueType queue) const
	{
		return (queue == EGPUQueueType::eCompute) ? m_NextSlotCompute : m_NextSlotDirect;
	}

	void D3D12GPUTiming::RecordPassBegin(ID3D12GraphicsCommandList7* pCmd, EGPUQueueType queue,
		EGPUTimedPassType passType, uint32_t passIndex, castl::string const& name)
	{
		QueueState* pState = GetQueueState(queue);
		if (pCmd == nullptr || pState == nullptr || pState->queryHeap == nullptr)
		{
			return;
		}

		uint32_t& nextSlot = (queue == EGPUQueueType::eCompute) ? m_NextSlotCompute : m_NextSlotDirect;
		if (nextSlot + 1 >= pState->slotCount)
		{
			CA_LOG_ERR("D3D12GPUTiming: 队列 {} 的查询槽位超出分配（已用 {} / 共 {}），本条 pass 不计时",
				(queue == EGPUQueueType::eCompute) ? "compute" : "direct", nextSlot, pState->slotCount);
			return;
		}

		uint32_t const beginSlot = nextSlot;
		nextSlot += 2;
		pCmd->EndQuery(pState->queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, beginSlot);

		PendingPass pending{};
		pending.passType = passType;
		pending.passIndex = passIndex;
		pending.queue = queue;
		pending.name = name;
		pending.beginSlot = beginSlot;
		m_PendingPasses.push_back(pending);

		((queue == EGPUQueueType::eCompute) ? m_OpenSlotCompute : m_OpenSlotDirect) = beginSlot;
	}

	void D3D12GPUTiming::RecordPassEnd(ID3D12GraphicsCommandList7* pCmd, EGPUQueueType queue)
	{
		QueueState* pState = GetQueueState(queue);
		uint32_t& openSlot = (queue == EGPUQueueType::eCompute) ? m_OpenSlotCompute : m_OpenSlotDirect;
		if (pCmd == nullptr || pState == nullptr || pState->queryHeap == nullptr)
		{
			return;
		}
		if (openSlot == UINT32_MAX)
		{
			CA_LOG_ERR("D3D12GPUTiming: 队列 {} 的 pass 终点找不到对应起点，跳过（不写脏数据）",
				(queue == EGPUQueueType::eCompute) ? "compute" : "direct");
			return;
		}

		pCmd->EndQuery(pState->queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, openSlot + 1);
		openSlot = UINT32_MAX;
	}

	void D3D12GPUTiming::ResolveRecordedRange(ID3D12GraphicsCommandList7* pCmd, EGPUQueueType queue, uint32_t slotBegin)
	{
		QueueState* pState = GetQueueState(queue);
		if (pCmd == nullptr || pState == nullptr || pState->queryHeap == nullptr || pState->readbackBuffer.resource == nullptr)
		{
			return;
		}
		uint32_t const slotEnd = SlotCount(queue);
		if (slotEnd <= slotBegin)
		{
			return;
		}
		// 查询解析必须在命令列表 Close() 之前记录（任务 2.1）：这里由调用方在 closeCommands() 之前调。
		// 64 位时间戳的偏移按 8 字节对齐（slotBegin * sizeof(uint64_t)）。
		pCmd->ResolveQueryData(pState->queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
			slotBegin, slotEnd - slotBegin, pState->readbackBuffer.resource.Get(),
			static_cast<UINT64>(slotBegin) * sizeof(uint64_t));
	}

	void D3D12GPUTiming::SignalAfterExecution(RenderBackend_D3D12* pBackend)
	{
		if (pBackend == nullptr)
		{
			return;
		}
		// 信号排在本次图执行已提交的命令列表之后（同一条队列上的 Signal 是顺序执行的）。
		if (m_Direct.fence != nullptr && m_Direct.queryHeap != nullptr)
		{
			ComPtr<ID3D12CommandQueue> pQueue = pBackend->GetDirectQueue();
			if (pQueue != nullptr)
			{
				ThrowIfFailed(pQueue->Signal(m_Direct.fence.Get(), kFenceValue));
			}
		}
		if (m_Compute.fence != nullptr && m_Compute.queryHeap != nullptr)
		{
			ComPtr<ID3D12CommandQueue> pQueue = pBackend->GetComputeQueue();
			if (pQueue != nullptr)
			{
				ThrowIfFailed(pQueue->Signal(m_Compute.fence.Get(), kFenceValue));
			}
		}
	}

	bool D3D12GPUTiming::Finish(RenderBackend_D3D12* pBackend)
	{
		if (m_Ready)
		{
			return !m_Passes.empty();
		}

		// 1) 等对应队列完成，再读回原始 tick（design D7：读完才允许 CPU 使用）。
		for (EGPUQueueType queue : { EGPUQueueType::eDirect, EGPUQueueType::eCompute })
		{
			QueueState* pState = GetQueueState(queue);
			if (pState == nullptr || pState->queryHeap == nullptr || pState->readbackBuffer.resource == nullptr)
			{
				continue;
			}
			WaitForGraphFence(pBackend->GetDevice().Get(), pState->fence.Get(), kFenceValue);

			D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(pState->slotCount) * sizeof(uint64_t) };
			uint8_t* pData = nullptr;
			HRESULT const hr = pState->readbackBuffer.resource->Map(0, &readRange, reinterpret_cast<void**>(&pData));
			if (FAILED(hr) || pData == nullptr)
			{
				CA_LOG_ERR("D3D12GPUTiming: 映射计时回读缓冲失败（HRESULT 0x{:08X}）", static_cast<uint32_t>(hr));
				m_Passes.clear();
				return false;
			}
			pState->ticks.resize(pState->slotCount);
			memcpy(pState->ticks.data(), pData, static_cast<size_t>(pState->slotCount) * sizeof(uint64_t));
			pState->readbackBuffer.resource->Unmap(0, nullptr);
		}

		// 2) 换算成纳秒并校验。任何一条无效就整次失败，不把坏数据截断成 0（design D7）。
		m_Passes.clear();
		m_Passes.reserve(m_PendingPasses.size());
		for (auto const& pending : m_PendingPasses)
		{
			QueueState const* pState = GetQueueState(pending.queue);
			if (pState == nullptr || pending.beginSlot + 1 >= pState->ticks.size())
			{
				CA_LOG_ERR("D3D12GPUTiming: pass（类型 {}，序号 {}）的查询槽位 {} 没有落进回读范围",
					static_cast<uint32_t>(pending.passType), pending.passIndex, pending.beginSlot);
				m_Passes.clear();
				return false;
			}
			uint64_t const beginNs = TimingTicksToNanoseconds(pState->ticks[pending.beginSlot], pState->timestampFrequency);
			uint64_t const endNs = TimingTicksToNanoseconds(pState->ticks[pending.beginSlot + 1], pState->timestampFrequency);
			if (endNs < beginNs)
			{
				CA_LOG_ERR("D3D12GPUTiming: pass（类型 {}，序号 {}）的结束时间早于开始时间（{} ns < {} ns），计时显式失败",
					static_cast<uint32_t>(pending.passType), pending.passIndex, endNs, beginNs);
				m_Passes.clear();
				return false;
			}
			GPUPassTiming result{};
			result.passType = pending.passType;
			result.passIndex = pending.passIndex;
			result.queue = pending.queue;
			result.name = pending.name;
			result.beginNs = beginNs;
			result.endNs = endNs;
			m_Passes.push_back(castl::move(result));
		}

		m_Ready = true;
		return true;
	}
}
