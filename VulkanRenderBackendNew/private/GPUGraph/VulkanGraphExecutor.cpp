#include <Utils/BackendProbes.h>
#include <Utils/VulkanDebug.h>
#include <atomic>
#ifdef CA_SHADER_LIFETIME_PROBES
#include <GpuSyncPlacement.h>
#endif
#include <ResourceManagement/VulkanPlacementProbe.h>
#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <GraphSubmissionProbe.h>
#ifdef CA_SHADER_LIFETIME_PROBES
extern "C" __declspec(dllexport) bool GraphBlockProbe(unsigned mode) noexcept
{
	graphics_backend::placement_probe::traceBlocks = true;
	graphics_backend::placement_probe::blockFault = mode;
	return true;
}
static thread_local bool failAfterShaderSubmission = false;
static thread_local bool syncSubmitFault = false;
static thread_local bool syncSubmitFaultHit = false;
extern "C" __declspec(dllexport) unsigned TestGraphSyncFault(unsigned stage) noexcept
{
	if (stage)
	{
		syncSubmitFault = true;
		syncSubmitFaultHit = false;
	}
	return syncSubmitFaultHit;
}

bool ConsumeGraphSyncSubmitFault() noexcept
{
	if (!syncSubmitFault) return false;
	syncSubmitFault = false;
	syncSubmitFaultHit = true;
	return true;
}
extern "C" __declspec(dllexport) void FailAfterShaderSubmissionForTest()
{
	failAfterShaderSubmission = true;
}
#endif

#ifndef NDEBUG
// One-shot fault at the boundary between publication and resource retirement.
// Only the isolated native regression executable arms this on its issuing thread.
static thread_local bool failGraphHandoff = false;
extern "C" __declspec(dllexport) void FailNextGraphHandoffForTest()
{
	failGraphHandoff = true;
}
#endif
#include <GPUGraph/VulkanGraphExecutor.h>
#include <GPUGraph/VulkanGPUTiming.h>
#include <RenderBackend_Vulkan.h>
#include <Utils/InterfaceTranslator.h>
#include <ResourceManagement/VulkanCommandListManager.h>
#include <ResourceManagement/VulkanLinearMemoryManager.h>
#include <VulkanObjects/VulkanBuffer.h>
#include <VulkanObjects/VulkanTexture.h>
#include <VulkanObjects/VulkanWindowHandle.h>
#include <VulkanObjects/VulkanShaderStruct.h>
#include <GPUGraph/VulkanResourceBindingInstance.h>
#include <ShaderLibrary/ShaderImporter_Vulkan.h>
#include <Compiler.h>
#include <HashKeys.h>
#include <chrono>
#include <unordered_set>

// Scoped to the tester's render thread. Default and mixed-queue paths are unchanged.
static thread_local bool forceBatchSubmissions = false;
extern "C" __declspec(dllexport) void InstallGraphAnnotations(graph_probe::Annotate callback)
{
	graph_probe::annotate = callback;
}
extern "C" __declspec(dllexport) void SetBatchSubmissionControl(bool enabled)
{
	forceBatchSubmissions = enabled;
}

namespace graphics_backend
{
	namespace
	{
		// Resolve dispatch against the current device only for annotated runs.
		struct PassLabel
		{
			VkCommandBuffer command;
			PFN_vkCmdEndDebugUtilsLabelEXT end = nullptr;

			template<class Name>
			PassLabel(vk::Device device, vk::CommandBuffer buffer, Name makeName) : command(buffer)
			{
				if (!graph_probe::annotate) return;
				auto begin = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(
					VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr(device, "vkCmdBeginDebugUtilsLabelEXT"));
				if (!begin) return;
				end = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(
					VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr(device, "vkCmdEndDebugUtilsLabelEXT"));
				if (!end) return;
				auto name = makeName();
				VkDebugUtilsLabelEXT info{};
				info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
				info.pLabelName = name.c_str();
				begin(command, &info);
			}
			PassLabel(PassLabel const&) = delete;
			~PassLabel() { if (end) end(command); }
		};
	}
	// vulkan-gpu-queries（任务 3.1）：计时结果里 pass 的名称规则，与 D3D12 侧一致（design D3）：
	// 渲染 pass 取 RenderPass::GetName()，无效时 render[<原始序号>]；计算 pass 用 compute[<原始序号>]。
	static castl::string GetRenderPassTimingName(GPUGraph const& graph, uint32_t rasterPassID)
	{
		auto const& name = graph.GetRenderPasses()[rasterPassID].GetName();
		if (!name.Get().empty())
		{
			return name.string();
		}
		return castl::string("render[") + std::to_string(rasterPassID) + "]";
	}

	static castl::string GetComputePassTimingName(uint32_t computePassID)
	{
		return castl::string("compute[") + std::to_string(computePassID) + "]";
	}

	// Helper: Convert EShaderTypeFlags to vk::PipelineStageFlags
	static vk::PipelineStageFlags ToPipelineStageFlags(EShaderTypeFlags flags)
	{
		vk::PipelineStageFlags result{};
		IterateShaderTypeFlags(flags, [&](EShaderTypeMask mask)
		{
			switch (mask)
			{
			case EShaderTypeMask::eVert: result |= vk::PipelineStageFlagBits::eVertexShader; break;
			case EShaderTypeMask::eFrag: result |= vk::PipelineStageFlagBits::eFragmentShader; break;
			case EShaderTypeMask::eComp: result |= vk::PipelineStageFlagBits::eComputeShader; break;
			case EShaderTypeMask::eTessCtr: result |= vk::PipelineStageFlagBits::eTessellationControlShader; break;
			case EShaderTypeMask::eTessEvl: result |= vk::PipelineStageFlagBits::eTessellationEvaluationShader; break;
			case EShaderTypeMask::eGeom: result |= vk::PipelineStageFlagBits::eGeometryShader; break;
			default: break;
			}
		});
		return result;
	}

	// ComputeAccessToVulkanAccess: EShaderResourceAccess -> vk::AccessFlags
	static vk::AccessFlags ComputeAccessToVulkanAccess(
		ShaderCompilerSlang::EShaderResourceAccess access)
	{
		switch (access)
		{
		case ShaderCompilerSlang::EShaderResourceAccess::eReadOnly:
			return vk::AccessFlagBits::eShaderRead;
		case ShaderCompilerSlang::EShaderResourceAccess::eWriteOnly:
			return vk::AccessFlagBits::eShaderWrite;
		case ShaderCompilerSlang::EShaderResourceAccess::eReadWrite:
			return vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite;
		default:
			return vk::AccessFlags{};
		}
	}

	// ComputeAccessToImageLayout: EShaderResourceAccess -> vk::ImageLayout
	static vk::ImageLayout ComputeAccessToImageLayout(
		ShaderCompilerSlang::EShaderResourceAccess access)
	{
		switch (access)
		{
		case ShaderCompilerSlang::EShaderResourceAccess::eReadOnly:
			return vk::ImageLayout::eShaderReadOnlyOptimal;
		case ShaderCompilerSlang::EShaderResourceAccess::eWriteOnly:
			return vk::ImageLayout::eGeneral;
		case ShaderCompilerSlang::EShaderResourceAccess::eReadWrite:
			return vk::ImageLayout::eGeneral;
		default:
			return vk::ImageLayout::eUndefined;
		}
	}

			// AccessToPipelineStages: Map vk::AccessFlags → minimum vk::PipelineStageFlags
		// Used by ExecuteBarriers to compute tight stage masks instead of eAllCommands.
		// computeOnly=true for barriers recorded on the compute command buffer: a
		// compute-only queue family does not support VERTEX_SHADER/FRAGMENT_SHADER stages,
		// so shader-access flags map to COMPUTE_SHADER alone there.
		static vk::PipelineStageFlags AccessToPipelineStages(vk::AccessFlags access, bool computeOnly = false)
		{
			vk::PipelineStageFlags stages{};
			if (access & vk::AccessFlagBits::eIndirectCommandRead)
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eAllCommands
					: vk::PipelineStageFlagBits::eDrawIndirect;
			if (access & (vk::AccessFlagBits::eIndexRead | vk::AccessFlagBits::eVertexAttributeRead))
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eAllCommands
					: vk::PipelineStageFlagBits::eVertexInput;
			if (access & vk::AccessFlagBits::eUniformRead)
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eComputeShader
					: (vk::PipelineStageFlagBits::eVertexShader | vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader);
			if (access & vk::AccessFlagBits::eShaderRead)
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eComputeShader
					: (vk::PipelineStageFlagBits::eVertexShader | vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader);
			if (access & vk::AccessFlagBits::eShaderWrite)
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eComputeShader
					: (vk::PipelineStageFlagBits::eVertexShader | vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader);
			if (access & vk::AccessFlagBits::eColorAttachmentRead)
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eAllCommands
					: vk::PipelineStageFlagBits::eColorAttachmentOutput;
			if (access & vk::AccessFlagBits::eColorAttachmentWrite)
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eAllCommands
					: vk::PipelineStageFlagBits::eColorAttachmentOutput;
			if (access & vk::AccessFlagBits::eDepthStencilAttachmentRead)
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eAllCommands
					: (vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests);
			if (access & vk::AccessFlagBits::eDepthStencilAttachmentWrite)
				stages |= computeOnly
					? vk::PipelineStageFlagBits::eAllCommands
					: (vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests);
			if (access & (vk::AccessFlagBits::eTransferRead | vk::AccessFlagBits::eTransferWrite))
				stages |= vk::PipelineStageFlagBits::eTransfer;
			if (access & (vk::AccessFlagBits::eHostRead | vk::AccessFlagBits::eHostWrite))
				stages |= vk::PipelineStageFlagBits::eHost;
			if (access & vk::AccessFlagBits::eMemoryRead)
				stages |= vk::PipelineStageFlagBits::eAllCommands;
			if (access & vk::AccessFlagBits::eMemoryWrite)
				stages |= vk::PipelineStageFlagBits::eAllCommands;
			return stages;
		}

// Helper functions for getting descriptors
	GPUTextureDescriptor GetDescriptor(GPUGraph const& graph, ImageHandle const& image)
	{
		switch (image.GetType())
		{
		case ImageHandle::ImageType::External:
			return image.GetTexturePtr<VulkanTexture>()->GetDescriptor();
		case ImageHandle::ImageType::Backbuffer:
			return image.GetWindowPtr<VulkanWindowHandle>()->GetBackbufferDescriptor();
		case ImageHandle::ImageType::Internal:
		{
			GPUTextureDescriptor const* pdesc = graph.GetImageManager().GetDescriptor(image.GetKey());
			if (!pdesc) throw std::invalid_argument("Internal Image Not Registered");
			return *pdesc;
		}
		default:
			CA_LOG_ERR_BREAK("Invalid Image Handle");
			return {};
		}
	}

	GPUBufferDescriptor GetDescriptor(GPUGraph const& graph, BufferHandle const& buffer)
	{
		switch (buffer.GetType())
		{
		case BufferHandle::BufferType::External:
			return buffer.GetBufferPtr<VulkanBuffer>()->GetDescriptor();
		case BufferHandle::BufferType::Internal:
		{
			GPUBufferDescriptor const* pdesc = graph.GetBufferManager().GetDescriptor(buffer.GetKey());
			if (!pdesc) throw std::invalid_argument("Internal Buffer Not Registered");
			return *pdesc;
		}
		default:
			CA_LOG_ERR_BREAK("Invalid Buffer Handle");
			return {};
		}
	}

	// VulkanShaderResourceSet implementation
	void VulkanShaderResourceSet::Init(RenderBackend_Vulkan* pApp, ShaderInfo const& info, ShaderLibraryVersion const& version
		, castl::vector<ShaderStructDic const*> const& structs)
	{
		shaderInfo = info;
		generation = version;
		shaderStructs = structs;
		resourceDic.clear();

		auto findShaderStructOfName = [&](cacore::NameHash const& inName) -> VulkanShaderStruct const*
		{
			for (auto pMap : structs)
			{
				auto& structMap = *pMap;
				auto found = structMap.find(inName);
				if (found != structMap.end())
				{
					return static_cast<VulkanShaderStruct const*>(found->second.get());
				}
			}
			return nullptr;
		};

		auto pShaderFileInfo = pApp->GetShaderFileInfo(info, generation);
		if (pShaderFileInfo == nullptr)
			return;

		auto& reflectionData = pShaderFileInfo->reflectionData;
		auto& bindingInfo = reflectionData.m_BindingInfo;
		auto& rootHierarchy = bindingInfo.m_BindingDataHierarchies[bindingInfo.m_RootHierarchyID];

		for (uint32_t hierarchyID : rootHierarchy.m_SubBindingHierarchies)
		{
			auto& hierarchy = bindingInfo.m_BindingDataHierarchies[hierarchyID];
			auto sourceStruct = findShaderStructOfName(hierarchy.m_Name);
			if (!sourceStruct)
				throw std::invalid_argument(std::string(hierarchy.m_Name.c_str()) + " missing root shader struct");
			resourceDic.insert(castl::make_pair(hierarchy.m_Name, sourceStruct));
		}

		// Compute hash. Includes each [binding-name → per-pass shader-struct] pair (not just the
		// binding names), so two passes that share shader path + binding names but carry different
		// shader-struct pointers get different hashes. XOR-combine is order-independent, so "equal
		// set ⇒ equal hash" holds by construction regardless of resourceDic's unordered iteration
		// order (which the design specifically guards against: two content-equal resource sets must
		// not hash differently due to bucket layout).
		hash = 0;
		hash = cacore::hash_combine(hash, generation->id);
		hash = cacore::hash_combine(hash, info.path.GetHash());
		size_t structPairsHash = 0;
		for (auto const& [name, structPtr] : resourceDic)
		{
			size_t pairHash = cacore::hash_combine(cacore::hash_combine(0, name.GetHash()), structPtr);
			structPairsHash ^= pairHash;
		}
		hash = cacore::hash_combine(hash, structPairsHash);
	}

	// VulkanExecutorRWState implementation
	bool VulkanExecutorRWState::Depends(VulkanExecutorRWState const& successor) const
	{
		for (auto& pair : imageRWStates)
		{
			auto&& [img, rwState] = pair;
			auto found = successor.imageRWStates.find(img);
			if (found != successor.imageRWStates.end())
			{
				if (rwState.Write() || found->second.Write())
					return true;
				if (!rwState.CompatibleToCombine(found->second))
					return true;
			}
		}
		for (auto& pair : bufferRWStates)
		{
			auto&& [buf, rwState] = pair;
			auto found = successor.bufferRWStates.find(buf);
			if (found != successor.bufferRWStates.end())
			{
				if (rwState.Write() || found->second.Write())
					return true;
				if (!rwState.CompatibleToCombine(found->second))
					return true;
			}
		}
		return false;
	}

	void VulkanExecutorRWState::Append(VulkanExecutorRWState const& other)
	{
		batchResourceQueueTypes |= other.batchResourceQueueTypes;
		for (auto pair : other.imageRWStates)
		{
			auto found = imageRWStates.find(pair.first);
			if (found == imageRWStates.end())
				imageRWStates.insert(pair);
			else
				imageRWStates[pair.first].Combine(pair.second);
		}
		for (auto pair : other.bufferRWStates)
		{
			auto found = bufferRWStates.find(pair.first);
			if (found == bufferRWStates.end())
				bufferRWStates.insert(pair);
			else
				bufferRWStates[pair.first].Combine(pair.second);
		}
		for (auto pair : other.cBufferUsageStates)
		{
			auto found = cBufferUsageStates.find(pair.first);
			if (found == cBufferUsageStates.end())
				cBufferUsageStates.insert(pair);
			else
				cBufferUsageStates[pair.first] |= pair.second;
		}
	}

	void VulkanExecutorRWState::SetImageRWState(ImageHandle const& image,
		vk::PipelineStageFlags stages, vk::AccessFlags access,
		vk::ImageLayout layout, EGPUQueueType queueType)
	{
		VulkanResourceState newState{ access, stages, layout, queueType, true };
		auto found = imageRWStates.find(image);
		if (found != imageRWStates.end())
			found->second.Combine(newState);
		else
			imageRWStates.insert(castl::make_pair(image, newState));
		batchResourceQueueTypes |= static_cast<EGPUQueueTypeFlags>(queueType);
	}

	void VulkanExecutorRWState::SetBufferRWState(BufferHandle const& buffer,
		vk::PipelineStageFlags stages, vk::AccessFlags access, EGPUQueueType queueType)
	{
		VulkanResourceState newState{ access, stages, vk::ImageLayout::eUndefined, queueType, false };
		auto found = bufferRWStates.find(buffer);
		if (found != bufferRWStates.end())
			found->second.Combine(newState);
		else
			bufferRWStates.insert(castl::make_pair(buffer, newState));
		batchResourceQueueTypes |= static_cast<EGPUQueueTypeFlags>(queueType);
	}

	void VulkanExecutorRWState::SetCBufferUsageState(VulkanConstantSource const* source,
		vk::PipelineStageFlags stages, EGPUQueueType queueType)
	{
		auto found = cBufferUsageStates.find(source);
		if (found != cBufferUsageStates.end())
			found->second |= static_cast<EGPUQueueTypeFlags>(queueType);
		else
			cBufferUsageStates.insert(castl::make_pair(source,
				static_cast<EGPUQueueTypeFlags>(queueType)));
	}

	// VulkanPassDependency implementation
	void VulkanPassDependency::RemoveSelfDeps()
	{
		for (VulkanPassDependency* dep : successors)
			dep->predecessorCount--;
	}

	void VulkanPassDependency::CheckAddSuccessor(VulkanPassDependency* successor)
	{
		if (ordersTransfers || successor->ordersTransfers || rwState.Depends(successor->rwState))
		{
			successors.push_back(successor);
			successor->predecessorCount++;
		}
	}

#if defined(CA_SHADER_LIFETIME_PROBES)
	namespace
	{
		void TraceBarrier(vk::CommandBuffer command, vk::PipelineStageFlags src, vk::PipelineStageFlags dst,
			vk::BufferMemoryBarrier const& barrier)
		{
			GS_EVENT("barrier cmd=%llu res=%llu src=%llu dst=%llu before=%llu after=%llu kind=1 sfamily=%u dfamily=%u offset=%llu size=%llu",
				gs_trace::id(static_cast<VkCommandBuffer>(command)), gs_trace::id(static_cast<VkBuffer>(barrier.buffer)),
				gs_trace::id(static_cast<VkPipelineStageFlags>(src)), gs_trace::id(static_cast<VkPipelineStageFlags>(dst)),
				gs_trace::id(static_cast<VkAccessFlags>(barrier.srcAccessMask)), gs_trace::id(static_cast<VkAccessFlags>(barrier.dstAccessMask)),
				barrier.srcQueueFamilyIndex, barrier.dstQueueFamilyIndex, gs_trace::id(barrier.offset), gs_trace::id(barrier.size));
		}

		void TraceBarrier(vk::CommandBuffer command, vk::PipelineStageFlags src, vk::PipelineStageFlags dst,
			vk::ImageMemoryBarrier const& barrier)
		{
			auto const& range = barrier.subresourceRange;
			GS_EVENT("barrier cmd=%llu res=%llu src=%llu dst=%llu before=%llu after=%llu kind=2 sfamily=%u dfamily=%u oldlayout=%u newlayout=%u aspect=%llu mip=%u mips=%u layer=%u layers=%u",
				gs_trace::id(static_cast<VkCommandBuffer>(command)), gs_trace::id(static_cast<VkImage>(barrier.image)),
				gs_trace::id(static_cast<VkPipelineStageFlags>(src)), gs_trace::id(static_cast<VkPipelineStageFlags>(dst)),
				gs_trace::id(static_cast<VkAccessFlags>(barrier.srcAccessMask)), gs_trace::id(static_cast<VkAccessFlags>(barrier.dstAccessMask)),
				barrier.srcQueueFamilyIndex, barrier.dstQueueFamilyIndex, unsigned(barrier.oldLayout), unsigned(barrier.newLayout),
				gs_trace::id(static_cast<VkImageAspectFlags>(range.aspectMask)), range.baseMipLevel,
				range.levelCount, range.baseArrayLayer, range.layerCount);
		}

		void TraceBarrier(vk::CommandBuffer command, vk::PipelineStageFlags src, vk::PipelineStageFlags dst,
			vk::MemoryBarrier const& barrier)
		{
			GS_EVENT("barrier cmd=%llu res=0 src=%llu dst=%llu before=%llu after=%llu kind=0",
				gs_trace::id(static_cast<VkCommandBuffer>(command)), gs_trace::id(static_cast<VkPipelineStageFlags>(src)),
				gs_trace::id(static_cast<VkPipelineStageFlags>(dst)), gs_trace::id(static_cast<VkAccessFlags>(barrier.srcAccessMask)),
				gs_trace::id(static_cast<VkAccessFlags>(barrier.dstAccessMask)));
		}
	}
#endif

	// VulkanRenderStateBarriers implementation
	void VulkanRenderStateBarriers::AddImageBarrier(ImageHandle const& handle, vk::ImageMemoryBarrier const& barrier)
	{
		imageBarriers.push_back({ handle, barrier });
	}

	void VulkanRenderStateBarriers::AddBufferBarrier(BufferHandle const& handle, vk::BufferMemoryBarrier const& barrier)
	{
		bufferBarriers.push_back({ handle, barrier });
	}

	void VulkanRenderStateBarriers::AddMemoryBarrier(vk::MemoryBarrier const& barrier)
	{
		memoryBarriers.push_back(barrier);
	}

	void VulkanRenderStateBarriers::ExecuteBarriers(vk::CommandBuffer cmdBuf, bool computeOnly)
	{
		if (imageBarriers.empty() && bufferBarriers.empty() && memoryBarriers.empty())
			return;

		// Collect all barriers and compute tight stage masks from access flags
		castl::vector<vk::ImageMemoryBarrier> imgBarriers;
		imgBarriers.reserve(imageBarriers.size());
		castl::vector<vk::BufferMemoryBarrier> bufBarriers;
		bufBarriers.reserve(bufferBarriers.size());
		castl::vector<vk::MemoryBarrier> memBarriers;
		memBarriers.reserve(memoryBarriers.size());

		vk::PipelineStageFlags srcStage{};
		vk::PipelineStageFlags dstStage{};

		for (auto& ib : imageBarriers)
		{
			imgBarriers.push_back(ib.barrier);
			srcStage |= AccessToPipelineStages(ib.barrier.srcAccessMask, computeOnly);
			dstStage |= AccessToPipelineStages(ib.barrier.dstAccessMask, computeOnly);
		}
		for (auto& bb : bufferBarriers)
		{
			bufBarriers.push_back(bb.barrier);
			srcStage |= AccessToPipelineStages(bb.barrier.srcAccessMask, computeOnly);
			dstStage |= AccessToPipelineStages(bb.barrier.dstAccessMask, computeOnly);
		}
		for (auto& mb : memoryBarriers)
		{
			memBarriers.push_back(mb);
			srcStage |= AccessToPipelineStages(mb.srcAccessMask, computeOnly);
			dstStage |= AccessToPipelineStages(mb.dstAccessMask, computeOnly);
		}

		// Merge memory + image + buffer barriers into a single vkCmdPipelineBarrier call with tight stage masks
		if (!srcStage) srcStage = vk::PipelineStageFlagBits::eAllCommands;
		if (!dstStage) dstStage = vk::PipelineStageFlagBits::eAllCommands;
		cmdBuf.pipelineBarrier(srcStage, dstStage,
			vk::DependencyFlags{},
			memBarriers, bufBarriers, imgBarriers);
		GS_EVENT("barrier_call cmd=%llu scope=1", gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)));
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (gs_trace::enabled())
		{
			for (auto const& barrier : memBarriers) TraceBarrier(cmdBuf, srcStage, dstStage, barrier);
			for (auto const& barrier : bufBarriers) TraceBarrier(cmdBuf, srcStage, dstStage, barrier);
			for (auto const& barrier : imgBarriers) TraceBarrier(cmdBuf, srcStage, dstStage, barrier);
		}
#endif
	}

	// VulkanCBufferInitializeBarriers implementation
	void VulkanCBufferInitializeBarriers::AddCBuffer(uint64_t resourceId,
		VulkanConstantSource const* shaderStruct)
	{
		cbufferData.push_back(castl::make_pair(resourceId, shaderStruct));
	}

	// VulkanGPUExecutionBatch implementation
	VulkanRenderStateBarriers& VulkanGPUExecutionBatch::GetAquireBarriers(EGPUQueueTypeFlags queueFlags)
	{
		if (queueFlags == EGPUQueueType::eCompute)
			return computeAquireBarriers;
		return aquireBarriers;
	}

	VulkanRenderStateBarriers& VulkanGPUExecutionBatch::GetReleaseBarriers(EGPUQueueTypeFlags queueFlags)
	{
		if (queueFlags == EGPUQueueType::eCompute)
			return computeReleaseBarriers;
		return releaseBarriers;
	}

	VulkanCBufferInitializeBarriers& VulkanGPUExecutionBatch::GetCBufferBarriers(EGPUQueueTypeFlags queueFlags)
	{
		if (queueFlags == EGPUQueueType::eCompute)
			return computeCBufferBarriers;
		return cbufferBarriers;
	}

	// ===================== VulkanGraphExecutor =====================

	int VulkanGraphExecutor::GetQueueFamilyIndex(EGPUQueueType queueType) const
	{
		switch (queueType)
		{
		case EGPUQueueType::eDirect:   return m_GraphicsQueueFamily;
		case EGPUQueueType::eCompute:  return m_ComputeQueueFamily;
		default:                        return static_cast<int>(vk::QueueFamilyIgnored);
		}
	}

	// Task 3.7: Release() now only releases frame-level resources (LocalResourceManager, CBufferManager, ShaderResourceInstances).
	// Cross-frame caches lifecycle managed by RenderBackend_Vulkan. FrameContext reference released on exit.
	void VulkanGraphExecutor::FinishRecording() noexcept
	{
		// Descriptor sets are owned by the slot pool. Drop the CPU lookup
		// keys and their generation references after recording, including
		// when a later queue submission fails and the slot is quarantined.
		if (!m_Submission.submissions && m_Submission.Failed() && !m_InsertedFramebuffers.empty())
			GetApp()->RollbackFramebuffers(m_InsertedFramebuffers);
		m_InsertedFramebuffers.clear();
		if (!m_Submission.submissions && m_Submission.Failed() && m_CurrentFrameContext &&
			m_Submission.status != GraphStatus::DeviceLost && !NeedsQuarantine())
			m_CurrentFrameContext->GetResourceManager().GetStagingMemoryManager().CancelUnsubmitted();
		m_SubmittedShaders.DropUnsubmitted();
		m_BufferUploads.clear();
		m_ImageUploads.clear();
		for (auto& [resourceSet, instance] : m_ShaderResourceInstances)
			if (instance) instance->Release();
		m_ShaderResourceInstances.clear();
	}

	void VulkanGraphExecutor::ReleaseRecordedFramebuffers()
	{
		for (auto framebuffer : m_RecordedFramebuffers)
		{
			GetDevice().destroyFramebuffer(framebuffer);
			GS_EVENT("fb_destroy fb=%llu reason=1 view=0", gs_trace::id(static_cast<VkFramebuffer>(framebuffer)));
		}
		m_RecordedFramebuffers.clear();
	}

	void VulkanGraphExecutor::ReleaseGraphResources()
	{
		FinishRecording();
		ReleaseRecordedFramebuffers();
		ReleaseExternalTextures();
		if (m_LocalResourceManager.GetApp())
			m_LocalResourceManager.Release();
		m_ConstantBufferManager.Release();
		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanGraphExecutor released");
	}

	void VulkanGraphExecutor::ReleaseCompleted(GPUCompletionSet const& proof)
	{
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		ReleaseGraphResources();
		if (m_CurrentFrameContext)
			m_CurrentFrameContext->GetResourceManager().GetStagingMemoryManager().RetireCompleted(
				m_CurrentFrameContext.get(), proof);
		m_CurrentFrameContext.reset();
	}

	void VulkanGraphExecutor::Release()
	{
		// Terminal cleanup may follow a failed device drain. It cannot establish reuse eligibility.
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		ReleaseGraphResources();
		m_CurrentFrameContext.reset();
	}

	void VulkanGraphExecutor::ReleaseExternalTextures()
	{
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		m_ImportedTextures.clear();
	}

	uint64_t VulkanGraphExecutor::MemorySlot() const noexcept
	{
		return m_CurrentFrameContext ?
			m_CurrentFrameContext->GetResourceManager().GetStagingMemoryManager().MemorySlot() : 0;
	}

	void VulkanGraphExecutor::SetMemoryContextState(char const* state) noexcept
	{
		if (m_CurrentFrameContext)
			m_CurrentFrameContext->GetResourceManager().GetStagingMemoryManager().SetCycleState(state);
	}

	GPUWaitStatus VulkanGraphExecutor::WaitBorrowedGraphicsFence()
	{
		try
		{
			auto const fence = m_CurrentFrameContext->GetResourceManager().GetDirectFence();
			auto const result = GetDevice().waitForFences(fence, VK_TRUE, 5000000000ULL);
			return result == vk::Result::eSuccess ? GPUWaitStatus::Complete : GPUWaitStatus::Timeout;
		}
		catch (vk::DeviceLostError const&) { return GPUWaitStatus::DeviceLost; }
		catch (...) { return GPUWaitStatus::Failed; }
	}

	bool VulkanGraphExecutor::RetainRecordingOwners()
	{
		bool complete = true;
		auto retain = [&](auto* resource)
		{
			if (!resource) return false;
			auto owner = resource->RecordingOwner();
			if (!owner) return false;
			m_RecordingOwners.push_back(std::move(owner));
			return true;
		};
		for (auto const& [image, usage] : m_ImageLifetimes)
		{
			if (image.GetType() == ImageHandle::ImageType::External &&
				!retain(image.GetTexturePtr<VulkanTexture>())) complete = false;
			if (image.GetType() == ImageHandle::ImageType::Backbuffer &&
				!retain(image.GetWindowPtr<VulkanWindowHandle>())) complete = false;
		}
		for (auto const& [buffer, usage] : m_BufferLifetimes)
		{
			if (buffer.GetType() == BufferHandle::BufferType::External &&
				!retain(buffer.GetBufferPtr<VulkanBuffer>())) complete = false;
		}
		return complete;
	}

	// Task 3.1: New signature — accepts PFrameContext&& for per-frame resources.
	// Task 3.3a: Swapchain acquire moved here (Prepare phase), not in PresentWindows.
	// Task 3.8: Clear descriptor set references before returning (pool will be reset on next Aquire).
	void VulkanGraphExecutor::CompileAndExecute(castl::shared_ptr<GPUGraph> const& graph,
		VulkanGPUFrameManager::PFrameContext&& frameContext)
	{
		graph_probe::Span phase(CA_GRAPH_STAGE("compile"));
		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanGraphExecutor: CompileAndExecute entry");
		if (!graph)
		{
			m_Submission.Fail(GraphError::Validation);
			return;
		}

		m_CurrentFrameContext = std::move(frameContext);

		// Propagate App pointer to nested child subobjects
		GetApp()->InitSubObj(&m_LocalResourceManager);
		GetApp()->InitSubObj(&m_ConstantBufferManager);

		// Task 1.2: Cache queue family indices from QueueContext
		{
			auto const& queueContext = GetApp()->GetQueueContext();
			m_GraphicsQueueFamily = queueContext.GetGraphicsQueueFamily();
			m_ComputeQueueFamily = queueContext.GetComputeQueueFamily();
#ifdef CA_SHADER_LIFETIME_PROBES
			// Control only the capability input, leaving production routing and submission intact.
			auto const* collapse = std::getenv("CASCADED_GS_SAME_FAMILY");
			bool const sameFamily = gs_trace::enabled() && collapse && collapse[0] == '1' && !collapse[1];
			if (sameFamily) m_ComputeQueueFamily = m_GraphicsQueueFamily;
#endif
			if (m_ComputeQueueFamily == m_GraphicsQueueFamily || !GetApp()->HasGraphTimeline())
				m_ComputeQueueFamily = static_cast<int>(vk::QueueFamilyIgnored);
#ifdef CA_SHADER_LIFETIME_PROBES
			if (sameFamily)
			{
				auto const& passes = graph->GetComputePasses();
				unsigned mask = 0;
				for (size_t i = 0; i < passes.size() && i < 32; ++i)
					if (passes[i].asyncCompute) mask |= 1u << i;
				GS_EVENT("samefamily graphics=%d original=%d effective=%d timeline=%u passes=%u requested=%u",
					m_GraphicsQueueFamily, int(queueContext.GetComputeQueueFamily()), m_ComputeQueueFamily,
					unsigned(GetApp()->HasGraphTimeline()), unsigned(passes.size()), mask);
			}
#endif
		}

		// Task 1.4: Validate compute queue availability for asyncCompute
		if (m_ComputeQueueFamily == static_cast<int>(vk::QueueFamilyIgnored))
		{
			static std::atomic<bool> s_computeDegradeLogged{ false };
			if (!s_computeDegradeLogged.exchange(true, std::memory_order_relaxed) || VerboseFrameLogsEnabled())
			{
				CA_LOG_WARN("VulkanGraphExecutor: No dedicated compute queue family available; asyncCompute will be degraded to synchronous");
			}
		}

		if (HasBorrowedTextures(*graph))
		{
			try { PrepareExternalTextureTransfers(*graph); }
			catch (std::invalid_argument const& error)
			{
				CA_LOG_ERR("Vulkan external texture validation: {}", error.what());
				m_Submission.Fail(GraphError::Validation);
				return;
			}
		}

		// Resolve every presented window before snapshotting descriptors or preparing uploads.
		// The acquire step below uses this swapchain and never rebuilds it under prepared copies.
		auto const& presented = graph->GetFinalizePass().m_PresentBackBuffers;
		std::unordered_set<VulkanWindowHandle*> windows;
		for (auto const& image : presented)
		{
			auto* window = image.GetWindowPtr<VulkanWindowHandle>();
			if (!window || !window->GetSurface() || !windows.insert(window).second)
			{
				m_Submission.Fail(GraphError::Acquire);
				return;
			}
			auto const requested = window->GetSizeSafe();
			if (!requested.x || !requested.y)
			{
				m_Submission.Fail(GraphError::Acquire);
				return;
			}
			auto const current = window->GetSwapchainExtent();
			if (!window->IsValid() || window->NeedsRecreation() || current.width != requested.x || current.height != requested.y)
				window->RecreateSwapchain();
			if (!window->IsValid())
			{
				m_Submission.Fail(GraphError::Acquire);
				return;
			}
		}

		phase.Next(CA_GRAPH_STAGE("resources"));
		auto prepareStart = std::chrono::high_resolution_clock::now();

		// Phase 1: Prepare
		Prepare(*graph);

		// Task 3.2: After Prepare, compute descriptor pool requirements and ensure pool capacity
		{
			uint32_t maxSets = 0;
			uint32_t uniformBufferCount = 0;
			uint32_t sampledImageCount = 0;
			uint32_t storageBufferCount = 0;
			uint32_t storageImageCount = 0;
			uint32_t samplerCount = 0;

			auto add = [](uint32_t& total, size_t count)
			{
				if (count > UINT32_MAX - total)
					throw std::invalid_argument("Vulkan descriptor pool size overflow");
				total += static_cast<uint32_t>(count);
			};
			for (auto& [resourceSet, instance] : m_ShaderResourceInstances)
			{
				if (!instance) continue;
				auto* pFileInfo = instance->GetShaderFileInfo();
				if (!pFileInfo) continue;
				auto const& sets = pFileInfo->shaderBindingInfo.setLayoutInfos;
				add(maxSets, sets.size());
				for (auto const& set : sets)
				for (auto const& binding : set.bindings)
				{
					switch (static_cast<vk::DescriptorType>(binding.descriptorType))
					{
					case vk::DescriptorType::eUniformBuffer: add(uniformBufferCount, binding.descriptorCount); break;
					case vk::DescriptorType::eSampledImage: add(sampledImageCount, binding.descriptorCount); break;
					case vk::DescriptorType::eStorageImage: add(storageImageCount, binding.descriptorCount); break;
					case vk::DescriptorType::eStorageBuffer: add(storageBufferCount, binding.descriptorCount); break;
					case vk::DescriptorType::eSampler: add(samplerCount, binding.descriptorCount); break;
					default: throw std::invalid_argument("Unsupported Vulkan descriptor pool type");
					}
				}
			}

			castl::vector<vk::DescriptorPoolSize> poolSizes;
			if (uniformBufferCount > 0)
				poolSizes.push_back({ vk::DescriptorType::eUniformBuffer, uniformBufferCount });
			if (sampledImageCount > 0)
				poolSizes.push_back({ vk::DescriptorType::eSampledImage, sampledImageCount });
			if (storageBufferCount > 0)
				poolSizes.push_back({ vk::DescriptorType::eStorageBuffer, storageBufferCount });
			if (storageImageCount > 0)
				poolSizes.push_back({ vk::DescriptorType::eStorageImage, storageImageCount });
			if (samplerCount > 0)
				poolSizes.push_back({ vk::DescriptorType::eSampler, samplerCount });

			auto& resourceManager = m_CurrentFrameContext->GetResourceManager();
			resourceManager.EnsurePoolCapacity(maxSets, poolSizes);
			if (maxSets && !resourceManager.GetDescriptorPool())
				throw std::runtime_error("Vulkan descriptor pool unavailable");
		}

		m_PrepareTime = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::high_resolution_clock::now() - prepareStart).count();

		// Phase 2: Build dependency-free batches
		phase.Next(CA_GRAPH_STAGE("compile"));
		BuildDependencyFreeBatches(*graph);

		// Phase 3: Build resource usage ranges
		BuildResourceUsageRanges();

		// A synchronous failure can also leave pending work in quarantine.
		// The lifetime maps own the handles, and facades additionally need
		// the registered backing owners when they are available.
		bool const owners = RetainRecordingOwners();
		m_Submission.deferred = m_Submission.deferred && owners;
		if (m_Submission.deferred)
			m_RecordedFramebuffers.reserve(graph->GetRenderPasses().size());

		RegisterGraphResources(*graph);

		// Phase 4: Register CBuffer resources for aliasing
		RegisterCBufferForAliasing();

		// Phase 4.5: Allocate aliased resources
		phase.Next(CA_GRAPH_STAGE("resources"));
		if (!AllocateAliasedResources())
		{
			CA_LOG_ERR("VulkanGraphExecutor: AllocateAliasedResources failed, aborting frame");
			m_Submission.Fail(GraphError::Recording);
			return;
		}
		if (!PrepareBufferUploads(*graph) || !PrepareImageUploads(*graph)) return;

		// Swapchain acquire — moved here to avoid acquiring images on frames that will abort
		if (!graph->GetFinalizePass().isEmpty())
		{
			// The slot owns acquire semaphores. Each swapchain image owns its present semaphore.
			uint32_t windowIdx = 0;
			for (auto& backBufferImage : graph->GetFinalizePass().m_PresentBackBuffers)
			{
				VulkanWindowHandle* pWindow = backBufferImage.GetWindowPtr<VulkanWindowHandle>();
				if (pWindow && pWindow->IsValid())
				{
					m_CurrentFrameContext->EnsureWindowSync(windowIdx + 1);

					// Acquire semaphore is per-window (reusable after graph completion).
					vk::Semaphore acquireSem = m_CurrentFrameContext->GetAcquireSync(windowIdx);
					graph_probe::Span image(CA_GRAPH_STAGE("acquireImage"));
					GS_EVENT("wsi_acquire window=%llu", gs_trace::id(pWindow));
					auto const acquired = pWindow->AcquireNextImage(acquireSem);
					if (acquired == vk::Result::eErrorDeviceLost)
					{
						m_Submission.Fail(GraphError::DeviceLost);
						m_Quarantine = true;
						return;
					}
					if (pWindow->IsAcquireFailed())
					{
						m_Submission.Fail(acquired == vk::Result::eTimeout ? GraphError::Timeout : GraphError::Acquire);
						return;
					}
					m_Quarantine = true;
					// acquiredImageIndex now stored in pWindow->GetCurrentImageIndex()
				}
				else
				{
					m_Submission.Fail(GraphError::Acquire);
					return;
				}
				++windowIdx;
			}
		}

		// Phase 5: Build resources (resolve CBuffer resource IDs etc.)
		for (auto& [resourceSet, instance] : m_ShaderResourceInstances)
		{
			if (instance)
				instance->BuildResources(m_LocalResourceManager, m_ConstantBufferManager, *graph);
		}

		// Prepare batch resource barriers
		PrepareBatchResourceBarriers(*graph);

		// Phase 6: Build pipeline states
		BuildPipelineStates(*graph);

		// Build descriptors from FrameContext descriptor pool
		{
			auto& resourceManager = m_CurrentFrameContext->GetResourceManager();
			vk::DescriptorPool pool = resourceManager.GetDescriptorPool();
			if (pool)
			{
				for (auto& [resourceSet, instance] : m_ShaderResourceInstances)
				{
					if (instance)
						instance->BuildDescriptors(m_LocalResourceManager, pool);
				}
			}
		}

		// Phase 7: Execute
		phase.Next(CA_GRAPH_STAGE("record"));
		auto executeStart = std::chrono::high_resolution_clock::now();
		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanGraphExecutor: Execute entry, batches={}", m_ExecutionBatches.size());
		Execute(*graph);
		m_ExecuteTime = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::high_resolution_clock::now() - executeStart).count();

		if (m_SubmitFailed || m_Submission.Failed()) return;

		// Apply external resource states
		phase.Next(CA_GRAPH_STAGE("retire"));
		ApplyExternalResourceStates();
		for (auto const& access : m_ExternalAccesses)
		{
			if (access.uses.Empty()) continue;
			*access.resource = access.pending;
			CA_GRAPH_DEPENDENCY_PUBLISH(access.resource, access.uses);
#if defined(CA_SHADER_LIFETIME_PROBES)
			for (auto q : {EGPUQueueType::eDirect, EGPUQueueType::eCompute})
				if (auto const value = access.uses.Value(q))
					GS_EVENT("publish obj=%llu q=%u value=%llu gen=%llu",
						gs_trace::id(access.resource), unsigned(q), gs_trace::id(value), gs_trace::id(access.uses.generation));
#endif
		}

		// Present windows — only when there is at least one present backbuffer. A graph
		// whose finalize pass has image usages but no present backbuffer (e.g. a plain
		// Finalize(texture)) must not call PresentWindows: it indexes
		// m_PresentBackBuffers[0] unconditionally. [AUDIT] the old guard used
		// FinalizePass::isEmpty(), which is false whenever m_ImageUsages is non-empty, so
		// it did NOT protect the [0] access on an empty m_PresentBackBuffers (OOB read).
		if (!graph->GetFinalizePass().m_PresentBackBuffers.empty())
		{
			graph_probe::Span present(CA_GRAPH_STAGE("present"));
			PresentWindows(*graph);
		}

		if (m_SubmitFailed || m_Submission.status == GraphStatus::DeviceLost) return;
		if (!m_Submission.Failed())
			FinishExternalTextureReadbacks();
		m_Quarantine = false;
		if (!m_Submission.Failed())
			m_Submission.status = m_Submission.submissions ? GraphStatus::Success : GraphStatus::Empty;
		if (m_Submission.deferred && !m_Submission.points.Empty())
			return;

		// Task 3.8: Clear descriptor set references (pool will be reset on next Aquire)
		for (auto& [resourceSet, instance] : m_ShaderResourceInstances)
		{
			if (instance)
			{
				instance->Release();
			}
		}

		// Task 3.6: Reset frame-level temporary data
		Reset();

		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanGraphExecutor: Prepare={}us, Execute={}us, Batches={}",
				m_PrepareTime, m_ExecuteTime, m_ExecutionBatches.size());
	}

	void VulkanGraphExecutor::Prepare(GPUGraph const& graph)
	{
		InitArraySizes(graph);
		// Build shader binding instances FIRST so CollectResources can see their usages
		// (BuildShaderUsageMaps) when registering graph resources. This lets a resource that is
		// both vertex-bound and shader-storage-bound get the union of usages, so the bound
		// VkBuffer carries VK_BUFFER_USAGE_STORAGE_BUFFER_BIT (avoids 00331) and the handle
		// resolves to a bound resource (avoids the BuildDescriptors skip-write / 08114).
		CollectShaderBindings(graph);
		BuildShaderUsageMaps();
		CollectResources(graph);
		// D-A: feed RAST shader SRV/UAV bindings into RWState. Collected AFTER CollectShaderBindings
		// (so binding instances exist) and after BuildShaderUsageMaps. Runs regardless of
		// CollectResources ordering — both write m_RasterPassRWStates via insert-or-Combine.
		RegisterRasterShaderResources(graph);
		RegisterComputeResources(graph);
		RegisterCBufferUsageStates(graph);
	}

	void VulkanGraphExecutor::BuildShaderUsageMaps()
	{
		m_BufferUsage.clear();
		m_ImageUsage.clear();

		for (auto& [resourceSet, instance] : m_ShaderResourceInstances)
		{
			if (!instance) continue;

			for (auto const& binding : instance->GetBufferBindings())
			{
				EBufferUsageFlags usage = (binding.resourceUsages == EResourceUsage::eShaderUnorderedAccess)
					? EBufferUsage::eUnorderedAccess : EBufferUsage::eStructuredBuffer;
				for (auto const& handle : binding.bindings)
					if (handle.IsIntternal()) m_BufferUsage[handle] |= usage;
			}

			for (auto const& binding : instance->GetImageBindings())
			{
				ETextureAccessTypeFlags access = (binding.resourceUsages == EResourceUsage::eShaderUnorderedAccess)
					? ETextureAccessType::eUnorderedAccess : ETextureAccessType::eSampled;
				for (auto const& [handle, view] : binding.bindings)
					if (handle.IsIntternal()) m_ImageUsage[handle] |= access;
			}
		}
	}

	void VulkanGraphExecutor::RegisterRasterShaderResources(GPUGraph const& graph)
	{
		// D-A: for each RAST pass, feed every shader SRV/UAV binding into the pass RWState. This is
		// the RAST analog of RegisterComputeResources: a graph resource bound ONLY by a raster
		// shader (never an attachment/vertex/index) was previously missing from
		// m_ImageLifetimes/m_BufferLifetimes, so it never got a lifetime nor a bound VkObject —
		// that is the 缺口 A that D1/D3 alone cannot fix. Mirror D3D12
		// addPassShaderInstancesResourcesRWStates (RAST L478): no Internal/External/Backbuffer
		// filtering — external/backbuffer shader bindings only enter the lifetime tables (for
		// barriers) and are never aliased (they're not in m_LocalResources).
		for (size_t passID = 0; passID < graph.GetRenderPasses().size(); ++passID)
		{
			auto& passData = m_RasterPassGPUData[passID];
			auto& passRWState = m_RasterPassRWStates[passID];

			for (auto& batchData : passData.drawcallBatchs)
			{
				auto* pBindingInstance = batchData.pResourceBindingInstance;
				if (!pBindingInstance) continue;

				vk::PipelineStageFlags stages =
					vk::PipelineStageFlagBits::eVertexShader | vk::PipelineStageFlagBits::eFragmentShader;

				for (auto& imageBinding : pBindingInstance->GetImageBindings())
					for (auto& [imageHandle, textureView] : imageBinding.bindings)
						passRWState.SetImageRWState(imageHandle, stages,
							ComputeAccessToVulkanAccess(imageBinding.bindingInfo.accessType),
							ComputeAccessToImageLayout(imageBinding.bindingInfo.accessType),
							EGPUQueueType::eDirect);

				for (auto& bufferBinding : pBindingInstance->GetBufferBindings())
					for (auto& bufferHandle : bufferBinding.bindings)
						passRWState.SetBufferRWState(bufferHandle, stages,
							ComputeAccessToVulkanAccess(bufferBinding.bindingInfo.accessType),
							EGPUQueueType::eDirect);
			}
		}
	}

	void VulkanGraphExecutor::RegisterGraphResources(GPUGraph const& graph)
	{
		// One lifetime per full handle. Only the scheduled operations determine the
		// inclusive interval; pass IDs from different passes are unrelated.
		for (auto const& [image, usageRange] : m_ImageLifetimes)
		{
			if (!image.IsIntternal() || usageRange.states.empty()) continue;
			auto const resourceId = m_LocalResourceManager.RegisterTemporaryTexture(
				GetDescriptor(graph, image), m_ImageUsage.at(image), usageRange.states.front().batchID);
			m_LocalResourceManager.RegisterTextureHandle(image, resourceId);
			m_LocalResourceManager.MarkResourceUse(resourceId, usageRange.states.back().batchID);
		}

		// External handles share the lifetime table. Their pointer hashes must
		// not decide which of two simultaneous graph buffers gets the first slot.
		using Entry = decltype(m_BufferLifetimes)::value_type;
		castl::vector<Entry const*> orderedBuffers;
		for (auto const& entry : m_BufferLifetimes)
			if (entry.first.IsIntternal() && !entry.second.states.empty()) orderedBuffers.push_back(&entry);
		std::sort(orderedBuffers.begin(), orderedBuffers.end(), [](Entry const* a, Entry const* b)
		{
			auto const first = a->second.states.front().batchID;
			auto const second = b->second.states.front().batchID;
			if (first != second) return first < second;
			auto const& left = a->first.GetKey().Get();
			auto const& right = b->first.GetKey().Get();
			if (left.name.Get() != right.name.Get()) return left.name.Get() < right.name.Get();
			if (left.threadID != right.threadID) return left.threadID < right.threadID;
			return left.uniqueID < right.uniqueID;
		});
		for (auto const* entry : orderedBuffers)
		{
			auto const& [buffer, usageRange] = *entry;
			auto const resourceId = m_LocalResourceManager.RegisterTemporaryBuffer(
				GetDescriptor(graph, buffer), m_BufferUsage.at(buffer), usageRange.states.front().batchID);
			m_LocalResourceManager.RegisterBufferHandle(buffer, resourceId);
			m_LocalResourceManager.MarkResourceUse(resourceId, usageRange.states.back().batchID);
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (gs_layout::enabled() && buffer.GetType() == BufferHandle::BufferType::Internal
				&& m_LocalResourceManager.GetBufferSize(buffer) >= 2 * 65536)
			{
				auto const& first = usageRange.states.front();
				auto const& last = usageRange.states.back();
				auto const shaderAccess = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite;
				if (usageRange.states.size() != 2 || last.batchID != first.batchID + 1
					|| first.state.stageFlags != vk::PipelineStageFlagBits::eComputeShader
					|| last.state.stageFlags != vk::PipelineStageFlagBits::eComputeShader
					|| !first.state.Write() || (first.state.accessFlags & ~shaderAccess)
					|| last.state.accessFlags != vk::AccessFlagBits::eShaderRead
					|| first.state.queueType != last.state.queueType)
					throw std::runtime_error("GS03 expected consecutive same-queue shader write and read of a temporary buffer");

				for (auto const* use : {&first, &last})
				{
					uint32_t bindingCount = 0;
					for (auto const pass : m_ExecutionBatches[use->batchID].computePassRefs)
						for (auto const& dispatch : m_ComputePassGPUData[pass].dispatchs)
						{
							auto const* instance = dispatch.pResourceBindingInstance;
							if (!instance) continue;
							for (auto const& binding : instance->GetBufferBindings())
								for (auto const& handle : binding.bindings)
									if (handle == buffer)
									{
										if (ComputeAccessToVulkanAccess(binding.bindingInfo.accessType) != use->state.accessFlags)
											throw std::runtime_error("GS03 temporary buffer dispatch access differs from batch access");
										++bindingCount;
									}
						}
					if (bindingCount != 1)
						throw std::runtime_error("GS03 expected exactly one dispatch binding per temporary-buffer use");
				}
				m_LocalResourceManager.SelectControlledPlacement(resourceId, first.batchID, last.batchID);
			}
#endif
		}
	}

	void VulkanGraphExecutor::AddAliasedResourceMemoryDependencies()
	{
		auto const& allocations = m_LocalResourceManager.GetPlacements();
#if defined(CA_SHADER_LIFETIME_PROBES)
		auto const* mode = std::getenv("CASCADED_VK_CONSERVATIVE");
		bool const conservative = gs_trace::enabled() && mode && mode[0] == '1' && !mode[1];
		GS_EVENT("alias_mode conservative=%u", unsigned(conservative));
#else
		constexpr bool conservative = false;
#endif
		struct AllocationUse
		{
			uint64_t id;
			VkDeviceMemory memory;
			uint64_t offset;
			uint64_t size;
			uint32_t firstBatch;
			uint32_t lastBatch;
			bool buffer;
		};
		castl::vector<AllocationUse> uses;
		uses.reserve(allocations.size());
		for (auto const& [id, bound] : allocations)
		{
			auto const& local = *bound.localResource;
			uses.push_back({id, bound.memory, bound.BindOffset(), bound.requirements.size,
				local.firstUseBatch, local.lastUseBatch, bool(bound.buffer)});
		}
		std::sort(uses.begin(), uses.end(), [](auto const& a, auto const& b)
		{
			return a.memory == b.memory ? a.offset < b.offset : std::less<VkDeviceMemory>{}(a.memory, b.memory);
		});

		auto const granularity = GetApp()->GetDeviceLimits().bufferImageGranularity;
		castl::vector<uint8_t> emitted(m_ExecutionBatches.size(), 0);
		for (size_t i = 0; i < uses.size(); ++i)
		{
			auto const& first = uses[i];
			for (size_t j = i + 1; j < uses.size(); ++j)
			{
				auto const& second = uses[j];
				if (first.memory != second.memory) break;
				if (second.offset - first.offset >= first.size)
				{
					if ((first.offset + first.size - 1) / granularity < second.offset / granularity) break;
					if (first.buffer == second.buffer) continue;
					throw std::logic_error("Incompatible Vulkan graph resources share a granularity page");
				}
				if (first.buffer != second.buffer)
					throw std::logic_error("Mixed Vulkan graph resources overlap");
				auto const& oldUse = first.firstBatch < second.firstBatch ? first : second;
				auto const& newUse = first.firstBatch < second.firstBatch ? second : first;
				if (oldUse.lastBatch >= newUse.firstBatch || newUse.firstBatch >= m_ExecutionBatches.size())
					throw std::logic_error("Concurrent or unscheduled Vulkan graph aliases");

				// Aliasing currently tracks a batch lifetime, so preserve the predecessor
				// prefixes on both queues that may have used the previous allocation.
				GS_EVENT("alias_edge old=%llu new=%llu batch=%u", gs_trace::id(oldUse.id), gs_trace::id(newUse.id), newUse.firstBatch);
				graph_probe::Span alias(CA_GRAPH_STAGE("aliasBoundary"));
				auto& batch = m_ExecutionBatches[newUse.firstBatch];
				vk::MemoryBarrier memory(vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
					vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite);
				// One identical global memory barrier per destination collector.
				// Retain each predecessor, including those on the other queue.
				bool const add = conservative || !emitted[newUse.firstBatch];
				emitted[newUse.firstBatch] = 1;
				if (add) batch.aquireBarriers.AddMemoryBarrier(memory);
				batch.directPlan.DependOnOtherQueue(oldUse.lastBatch);
				if (batch.NeedsComputeCommands())
				{
					if (add) batch.computeAquireBarriers.AddMemoryBarrier(memory);
					batch.computePlan.DependOnOtherQueue(oldUse.lastBatch);
				}
			}
		}
	}

	void VulkanGraphExecutor::RegisterCBufferForAliasing()
	{
		for (auto const* source : m_ConstantOrder)
		{
			auto const& lifetime = m_CBufferLifetimes.at(source);
			if (lifetime.lifeTime.empty())
				throw std::invalid_argument("Missing Vulkan constant lifetime");
			auto const desc = GPUBufferDescriptor::Create(1, static_cast<uint32_t>(source->GetCBufferSize()));
			auto const resourceId = m_ConstantBufferManager.GetOrCreateResourceId(
				source, m_LocalResourceManager, desc, *lifetime.lifeTime.begin());
			auto const both = EGPUQueueTypeFlags(EGPUQueueType::eDirect) | EGPUQueueType::eCompute;
			if (lifetime.queueTypes == both)
				m_LocalResourceManager.ShareBufferBetweenQueues(resourceId, m_GraphicsQueueFamily, m_ComputeQueueFamily);
			m_LocalResourceManager.MarkResourceUse(resourceId, *lifetime.lifeTime.rbegin());
		}
	}

	void VulkanGraphExecutor::RegisterCBufferUsageStates(GPUGraph const& graph)
	{
		auto remember = [&](auto const& binding) {
			if (!m_CBufferLifetimes.try_emplace(binding.source).second) return;
			auto const size = binding.source->GetCBufferSize();
			if (!size || size > GetApp()->GetDeviceLimits().maxUniformBufferRange)
				throw std::invalid_argument(std::string(binding.bindingInfo.cbufferStructName.c_str()) + " invalid Vulkan uniform buffer range");
			m_ConstantOrder.push_back(binding.source);
		};

		for (size_t passID = 0; passID < graph.GetRenderPasses().size(); ++passID)
		{
			auto& passData = m_RasterPassGPUData[passID];
			auto& passRWState = m_RasterPassRWStates[passID];

			for (auto& batchData : passData.drawcallBatchs)
			{
				auto* pBindingInstance = batchData.pResourceBindingInstance;
				if (!pBindingInstance) continue;

				for (auto& cbuffer : pBindingInstance->GetCBufferBindings())
				{
					if (!cbuffer.source) continue;
					remember(cbuffer);
					vk::PipelineStageFlags stages = vk::PipelineStageFlagBits::eVertexShader | vk::PipelineStageFlagBits::eFragmentShader;
					passRWState.SetCBufferUsageState(cbuffer.source, stages, EGPUQueueType::eDirect);
				}
			}
		}

		for (size_t passID = 0; passID < graph.GetComputePasses().size(); ++passID)
		{
			auto& computePass = graph.GetComputePasses()[passID];
			auto& passData = m_ComputePassGPUData[passID];
			auto& passRWState = m_ComputePassRWStates[passID];
			EGPUQueueType queueType = (computePass.asyncCompute && m_ComputeQueueFamily != static_cast<int>(vk::QueueFamilyIgnored)) ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;

			for (auto& dispatchData : passData.dispatchs)
			{
				auto* pBindingInstance = dispatchData.pResourceBindingInstance;
				if (!pBindingInstance) continue;

				for (auto& cbuffer : pBindingInstance->GetCBufferBindings())
				{
					if (!cbuffer.source) continue;
					remember(cbuffer);
					vk::PipelineStageFlags stages = vk::PipelineStageFlagBits::eComputeShader;
					passRWState.SetCBufferUsageState(cbuffer.source, stages, queueType);
				}
			}
		}
	}

	void VulkanGraphExecutor::InitArraySizes(GPUGraph const& graph)
	{
		m_RasterPassRWStates.resize(graph.GetRenderPasses().size());
		m_RasterPassGPUData.resize(graph.GetRenderPasses().size());

		for (size_t rasterPassID = 0; rasterPassID < graph.GetRenderPasses().size(); ++rasterPassID)
		{
			auto& pass = graph.GetRenderPasses()[rasterPassID];
			auto& passData = m_RasterPassGPUData[rasterPassID];
			passData.drawcallBatchs.resize(pass.GetDrawCallBatches().size());
			for (size_t batchID = 0; batchID < pass.GetDrawCallBatches().size(); ++batchID)
			{
				passData.drawcallBatchs[batchID].drawcalls.resize(
					pass.GetDrawCallBatches()[batchID].m_DrawCalls.size());
			}
		}

		m_ComputePassRWStates.resize(graph.GetComputePasses().size());
		m_ComputePassGPUData.resize(graph.GetComputePasses().size());
		for (size_t computePassID = 0; computePassID < graph.GetComputePasses().size(); ++computePassID)
		{
			auto& pass = graph.GetComputePasses()[computePassID];
			auto& passData = m_ComputePassGPUData[computePassID];
			passData.dispatchs.resize(pass.dispatchs.size());
		}

		m_TransferPassRWStates.resize(graph.GetDataTransfers().size());
	}

	void VulkanGraphExecutor::CollectResources(GPUGraph const& graph)
	{
		for (size_t passID = 0; passID < graph.GetRenderPasses().size(); ++passID)
		{
			auto& renderPass = graph.GetRenderPasses()[passID];
			auto& passRWState = m_RasterPassRWStates[passID];

			int attachmentID = 0;
			for (auto& attachment : renderPass.GetAttachments())
			{
				ETextureAccessTypeFlags attachmentAccess = (attachmentID == renderPass.GetDepthAttachmentIndex())
					? ETextureAccessType::eDepthStencil : ETextureAccessType::eRT;
				if (attachment.IsIntternal()) m_ImageUsage[attachment] |= attachmentAccess;

				if (attachmentID == renderPass.GetDepthAttachmentIndex())
				{
					passRWState.SetImageRWState(attachment,
						vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests,
						vk::AccessFlagBits::eDepthStencilAttachmentRead | vk::AccessFlagBits::eDepthStencilAttachmentWrite,
						vk::ImageLayout::eDepthStencilAttachmentOptimal,
						EGPUQueueType::eDirect);
				}
				else
				{
					passRWState.SetImageRWState(attachment,
						vk::PipelineStageFlagBits::eColorAttachmentOutput,
						vk::AccessFlagBits::eColorAttachmentRead | vk::AccessFlagBits::eColorAttachmentWrite,
						vk::ImageLayout::eColorAttachmentOptimal,
						EGPUQueueType::eDirect);
				}
				++attachmentID;
			}

			for (auto& batch : renderPass.GetDrawCallBatches())
			{
				for (auto& drawcall : batch.m_DrawCalls)
				{
					if (drawcall.GetDrawInfo().drawIndexed)
					{
						auto& indexBuffer = drawcall.GetIndexBuffer().indexBufferHandle;
						if (indexBuffer.IsIntternal()) m_BufferUsage[indexBuffer] |= EBufferUsage::eIndexBuffer;
						passRWState.SetBufferRWState(indexBuffer,
							vk::PipelineStageFlagBits::eVertexInput,
							vk::AccessFlagBits::eIndexRead, EGPUQueueType::eDirect);
					}

					for (auto& vertBuf : drawcall.GetVertexBuffers())
					{
						auto& vertBuffer = vertBuf.second;
						if (vertBuffer.IsIntternal()) m_BufferUsage[vertBuffer] |= EBufferUsage::eVertexBuffer;
						passRWState.SetBufferRWState(vertBuffer,
							vk::PipelineStageFlagBits::eVertexInput,
							vk::AccessFlagBits::eVertexAttributeRead, EGPUQueueType::eDirect);
					}
				}
			}
		}

		for (size_t passID = 0; passID < graph.GetDataTransfers().size(); ++passID)
		{
			auto& transferPass = graph.GetDataTransfers()[passID];
			auto& passRWState = m_TransferPassRWStates[passID];

			for (auto const& copy : transferPass.m_ExternalTextureTransfers)
			{
				if (copy.target.IsValid() && copy.target.IsIntternal()) m_ImageUsage[copy.target] |= ETextureAccessType::eTransferDst;
				if (copy.target.IsValid())
					passRWState.SetImageRWState(copy.target, vk::PipelineStageFlagBits::eTransfer,
						vk::AccessFlagBits::eTransferWrite, vk::ImageLayout::eTransferDstOptimal, EGPUQueueType::eDirect);
			}

			for (auto& bufferWrites : transferPass.m_BufferDataUploads)
			{
				auto& uploadBuffer = bufferWrites.first;
				if (uploadBuffer.IsIntternal()) m_BufferUsage[uploadBuffer] |= EBufferUsage::eDataDst;
				passRWState.SetBufferRWState(uploadBuffer,
					vk::PipelineStageFlagBits::eTransfer,
					vk::AccessFlagBits::eTransferWrite, EGPUQueueType::eDirect);
			}

			for (auto& imgWrites : transferPass.m_ImageDataUploads)
			{
				if (imgWrites.first.IsIntternal())
					// The graph-local allocator also creates a default image view for every
					// internal image. Preserve its view-capable usage even for a copy-only graph.
					m_ImageUsage[imgWrites.first] |= ETextureAccessTypeFlags(ETextureAccessType::eTransferDst) | ETextureAccessType::eSampled;
				passRWState.SetImageRWState(imgWrites.first,
					vk::PipelineStageFlagBits::eTransfer, vk::AccessFlagBits::eTransferWrite,
					vk::ImageLayout::eTransferDstOptimal, EGPUQueueType::eDirect);
			}
		}

		if (!graph.GetFinalizePass().isEmpty())
		{
			for (auto& img : graph.GetFinalizePass().m_ImageUsages)
			{
				if (img.first.IsIntternal()) m_ImageUsage[img.first] |= img.second | ETextureAccessType::eSampled;
				m_FinalizePassRWState.SetImageRWState(img.first,
					vk::PipelineStageFlagBits::eFragmentShader,
					vk::AccessFlagBits::eShaderRead,
					vk::ImageLayout::eShaderReadOnlyOptimal, EGPUQueueType::eDirect);
			}
			for (auto& backBuffer : graph.GetFinalizePass().m_PresentBackBuffers)
			{
				m_FinalizePassRWState.SetImageRWState(backBuffer,
					vk::PipelineStageFlagBits::eBottomOfPipe,
					vk::AccessFlagBits::eNone,
					vk::ImageLayout::ePresentSrcKHR, EGPUQueueType::eDirect);
			}
		}

	}

	void VulkanGraphExecutor::CollectShaderBindings(GPUGraph const& graph)
	{
		auto createOrGetBindingInstance = [&](VulkanShaderResourceSet const& resourceSet)
			-> VulkanResourceBindingInstance*
		{
			// Look up by the full content key (not only resourceSet.hash): two passes with equal hash
			// but different per-pass structs must NOT collapse onto the first instance. operator==
			// compares the resourceDic content, so a hash-only lookup here would still bind the wrong
			// constants (the bug this change fixes).
			auto it = m_ShaderResourceInstances.find(resourceSet);
			if (it != m_ShaderResourceInstances.end())
				return it->second.get();

			auto bindingInstance = castl::make_shared<VulkanResourceBindingInstance>();
			GetApp()->InitSubObj(bindingInstance.get());
			bindingInstance->Init(resourceSet);
			m_ShaderResourceInstances[resourceSet] = bindingInstance;
			return bindingInstance.get();
		};

		for (size_t passID = 0; passID < graph.GetRenderPasses().size(); ++passID)
		{
			auto& renderPass = graph.GetRenderPasses()[passID];
			auto& passData = m_RasterPassGPUData[passID];

			for (size_t batchID = 0; batchID < renderPass.GetDrawCallBatches().size(); ++batchID)
			{
				auto& batch = renderPass.GetDrawCallBatches()[batchID];
				auto& batchData = passData.drawcallBatchs[batchID];

				auto pipelineData = PipelineDescData::CombindDescData(renderPass.GetPipelineStates(), batch.pipelineStateDesc);
				ShaderInfo const& shaderInfo = pipelineData.m_ShaderInfo;
				if (!shaderInfo.isValid()) continue;

				castl::vector<ShaderStructDic const*> shaderStructs;
				if (!batch.FrozenParameters().empty())
					shaderStructs.push_back(&batch.FrozenParameters());
				if (!renderPass.FrozenParameters().empty())
					shaderStructs.push_back(&renderPass.FrozenParameters());

				VulkanShaderResourceSet resourceSet;
				resourceSet.Init(GetApp(), shaderInfo, graph.ShaderVersion(shaderInfo, batch), shaderStructs);
				batchData.pResourceBindingInstance = createOrGetBindingInstance(resourceSet);
			}
		}

		for (size_t passID = 0; passID < graph.GetComputePasses().size(); ++passID)
		{
			auto& computePass = graph.GetComputePasses()[passID];
			auto& passData = m_ComputePassGPUData[passID];

			for (size_t dispatchID = 0; dispatchID < computePass.dispatchs.size(); ++dispatchID)
			{
				auto& dispatch = computePass.dispatchs[dispatchID];
				auto& dispatchData = passData.dispatchs[dispatchID];

				ShaderInfo const& shaderInfo = dispatch.m_ShaderInfo;
				if (!shaderInfo.isValid()) continue;

				castl::vector<ShaderStructDic const*> shaderStructs;
				if (!dispatch.FrozenParameters().empty())
					shaderStructs.push_back(&dispatch.FrozenParameters());
				if (!computePass.FrozenParameters().empty())
					shaderStructs.push_back(&computePass.FrozenParameters());

				VulkanShaderResourceSet resourceSet;
				resourceSet.Init(GetApp(), shaderInfo, graph.ShaderVersion(shaderInfo, dispatch), shaderStructs);
				dispatchData.pResourceBindingInstance = createOrGetBindingInstance(resourceSet);
			}
		}
	}

	void VulkanGraphExecutor::RegisterComputeResources(GPUGraph const& graph)
	{
		for (size_t passID = 0; passID < graph.GetComputePasses().size(); ++passID)
		{
			auto& computePass = graph.GetComputePasses()[passID];
			auto& passRWState = m_ComputePassRWStates[passID];
			EGPUQueueType queueType = (computePass.asyncCompute && m_ComputeQueueFamily != static_cast<int>(vk::QueueFamilyIgnored)) ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;

			for (auto& dispatchData : m_ComputePassGPUData[passID].dispatchs)
			{
				auto* pBindingInstance = dispatchData.pResourceBindingInstance;
				if (!pBindingInstance) continue;

				for (auto& imageBinding : pBindingInstance->GetImageBindings())
				{
					for (auto& [imageHandle, textureView] : imageBinding.bindings)
					{
						passRWState.SetImageRWState(imageHandle,
							vk::PipelineStageFlagBits::eComputeShader,
							ComputeAccessToVulkanAccess(imageBinding.bindingInfo.accessType),
							ComputeAccessToImageLayout(imageBinding.bindingInfo.accessType),
							queueType);
					}
				}

				for (auto& bufferBinding : pBindingInstance->GetBufferBindings())
				{
					for (auto& bufferHandle : bufferBinding.bindings)
					{
						passRWState.SetBufferRWState(bufferHandle,
							vk::PipelineStageFlagBits::eComputeShader,
							ComputeAccessToVulkanAccess(bufferBinding.bindingInfo.accessType),
							queueType);
					}
				}
			}
		}
	}

	void VulkanGraphExecutor::BuildDependencyFreeBatches(GPUGraph const& graph)
	{
		using EGraphStageType = GPUGraph::EGraphStageType;

		bool hasFinalBatch = !graph.GetFinalizePass().isEmpty();
		auto& stages = graph.GetGraphStages();
		size_t stageCount = stages.size() + (hasFinalBatch ? 1 : 0);

		castl::vector<VulkanPassDependency> passDeps;
		passDeps.reserve(stageCount);
		castl::list<VulkanPassDependency*> pendingDependencies;

		size_t stageID = 0;
		for (stageID = 0; stageID < stages.size(); ++stageID)
		{
			auto stage = stages[stageID];
			auto passID = graph.GetPassIndices()[stageID];

			switch (stage)
			{
			case EGraphStageType::eRenderPass:
				passDeps.emplace_back(m_RasterPassRWStates[passID], passID, stage);
				break;
			case EGraphStageType::eComputePass:
				passDeps.emplace_back(m_ComputePassRWStates[passID], passID, stage);
				break;
			case EGraphStageType::eTransferPass:
				passDeps.emplace_back(m_TransferPassRWStates[passID], passID, stage);
				passDeps.back().ordersTransfers = !graph.GetDataTransfers()[passID].m_ExternalTextureTransfers.empty();
				break;
			}
			pendingDependencies.push_back(&passDeps.back());
		}

		if (hasFinalBatch)
		{
			passDeps.emplace_back(m_FinalizePassRWState, 0, EGraphStageType::eFinalPass);
			pendingDependencies.push_back(&passDeps.back());
		}

		for (size_t prevPass = 0; prevPass < passDeps.size(); ++prevPass)
			for (size_t latterPass = prevPass + 1; latterPass < passDeps.size(); ++latterPass)
				passDeps[prevPass].CheckAddSuccessor(&passDeps[latterPass]);

		while (!pendingDependencies.empty())
		{
			VulkanGPUExecutionBatch& newBatch = m_ExecutionBatches.emplace_back();
			newBatch.anyComputeQueueOperations = false;

			castl::vector<VulkanPassDependency*> passFreeDeps;
			auto depItr = pendingDependencies.begin();

			while (depItr != pendingDependencies.end())
			{
				VulkanPassDependency* dep = *depItr;
				if (dep->DepsFree())
				{
					depItr = pendingDependencies.erase(depItr);
					passFreeDeps.push_back(dep);
					dep->batchIndex = static_cast<uint32_t>(m_ExecutionBatches.size() - 1);
					newBatch.batchRWStates.Append(dep->rwState);

					switch (dep->passType)
					{
					case EGraphStageType::eRenderPass:
						newBatch.rasterPassRefs.push_back(dep->passID);
						break;
					case EGraphStageType::eComputePass:
						if (graph.GetComputePasses()[dep->passID].asyncCompute &&
							m_ComputeQueueFamily != static_cast<int>(vk::QueueFamilyIgnored))
						{
							dep->queue = EGPUQueueType::eCompute;
							newBatch.anyComputeQueueOperations = true;
						}
						newBatch.computePassRefs.push_back(dep->passID);
						break;
					case EGraphStageType::eTransferPass:
						newBatch.transferPassRefs.push_back(dep->passID);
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

			for (VulkanPassDependency* dep : passFreeDeps)
				dep->RemoveSelfDeps();
		}
		for (auto const& producer : passDeps)
			for (auto const* consumer : producer.successors)
				if (producer.queue != consumer->queue)
					m_ExecutionBatches[consumer->batchIndex].Plan(consumer->queue)
						.DependOnOtherQueue(producer.batchIndex);
	}

	void VulkanGraphExecutor::BuildResourceUsageRanges()
	{
		for (uint32_t batchID = 0; batchID < m_ExecutionBatches.size(); ++batchID)
		{
			auto& batch = m_ExecutionBatches[batchID];
			auto& rwStates = batch.batchRWStates;

			for (auto& imageRWState : rwStates.imageRWStates)
				m_ImageLifetimes[imageRWState.first].Expand(batchID, imageRWState.second);

			for (auto& bufferRWState : rwStates.bufferRWStates)
				m_BufferLifetimes[bufferRWState.first].Expand(batchID, bufferRWState.second);

			for (auto cbufferStruct : rwStates.cBufferUsageStates)
				m_CBufferLifetimes[cbufferStruct.first].Encapsule(batchID, cbufferStruct.second);
		}
	}

	// Task 8.1: Map ETextureFormat to vk::ImageAspectFlags for barrier subresourceRange
	static vk::ImageAspectFlags GetImageAspectMask(ImageHandle const& image, GPUGraph const& graph)
	{
		GPUTextureDescriptor desc = GetDescriptor(graph, image);
		switch (desc.format)
		{
		case ETextureFormat::E_D24_UNORM_S8_UINT:
		case ETextureFormat::E_D32_SFLOAT_S8_UINT:
			return vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil;
		case ETextureFormat::E_D32_SFLOAT:
		case ETextureFormat::E_D16_UNORM:
			return vk::ImageAspectFlagBits::eDepth;
		default:
			return vk::ImageAspectFlagBits::eColor;
		}
	}

	bool VulkanGraphExecutor::AllocateAliasedResources()
	{
		auto const result = m_LocalResourceManager.AllocateAliasedResources();
		if (result && GetApp()->MemoryStatistics().Enabled())
			m_CurrentFrameContext->GetResourceManager().GetStagingMemoryManager().RecordAliasStatistics(
				m_LocalResourceManager.CaptureAliasStatistics());
		return result;
	}

	void VulkanGraphExecutor::TrackExternalAccess(GPUResourceAccess& access, VulkanResourceState state,
		VulkanResourceUsageRangeData const& range)
	{
		auto [entry, inserted] = m_ExternalAccessIndices.emplace(&access, m_ExternalAccesses.size());
		if (inserted)
			m_ExternalAccesses.push_back({&access, access, {}});

		bool first = true;
		for (auto const& use : range.states)
		{
			auto const& next = use.state;
			bool const ownershipChange = state.queueType != next.queueType;
			bool const initialized = state.isImage ? state.imageLayout != vk::ImageLayout::eUndefined
				: static_cast<bool>(state.accessFlags);
			bool const writeOrTransition = next.Write() || ownershipChange ||
				state.imageLayout != next.imageLayout || state.accessFlags != next.accessFlags;
			m_ExecutionBatches[use.batchID].Plan(next.queueType).externalUses.push_back(
				{entry->second, writeOrTransition, first && initialized && ownershipChange});
			first = false;
			state = next;
		}
	}

	void VulkanGraphExecutor::PrepareBatchResourceBarriers(GPUGraph const& graph)
	{
		// D-C cross-alias: insert vkMemoryBarrier dependencies at each aliased-resource transition
		// BEFORE the per-resource image/buffer barriers are built, so the memory dependency and the
		// layout transition are both present at the later alias's first-use batch.
		AddAliasedResourceMemoryDependencies();

		for (auto& pair : m_ImageLifetimes)
		{
			ImageHandle const& image = pair.first;
			VulkanResourceState cachedState = VulkanResourceState::InitializedImageState();

			// Task 2.2: Read back cachedState from the resource object (align with D3D12)
			switch (image.GetType())
			{
			case ImageHandle::ImageType::External:
				cachedState = image.GetTexturePtr<VulkanTexture>()->GetResourceState();
				break;
			case ImageHandle::ImageType::Backbuffer:
				cachedState = image.GetWindowPtr<VulkanWindowHandle>()->GetCurrentBackBufferResourceState();
				break;
			case ImageHandle::ImageType::Internal:
				break;
			}

			VulkanResourceUsageRangeData const& usageRanges = pair.second;
			if (image.GetType() == ImageHandle::ImageType::External)
			{
				auto& access = image.GetTexturePtr<VulkanTexture>()->GraphAccess();
				TrackExternalAccess(access, cachedState, usageRanges);
				GS_EVENT("bind res=%llu obj=%llu kind=2 external=1 view=%llu",
					gs_trace::id(static_cast<VkImage>(image.GetTexturePtr<VulkanTexture>()->GetImage())), gs_trace::id(&access),
					gs_trace::id(static_cast<VkImageView>(image.GetTexturePtr<VulkanTexture>()->GetImageView())));
			}
			else if (image.GetType() == ImageHandle::ImageType::Backbuffer)
				TrackExternalAccess(image.GetWindowPtr<VulkanWindowHandle>()->CurrentImageAccess(), cachedState, usageRanges);

			for (int bid = 0; bid < usageRanges.states.size(); ++bid)
			{
				auto& batchAndState = usageRanges.states[bid];
				int currentBatchID = batchAndState.batchID;
				VulkanResourceState const& currentState = batchAndState.state;
				GS_EVENT("use res=%llu q=%u batch=%u access=%llu write=%u kind=2",
					gs_trace::id(static_cast<VkImage>(m_LocalResourceManager.GetTexture(image))), unsigned(currentState.queueType),
					unsigned(currentBatchID), gs_trace::id(static_cast<VkAccessFlags>(currentState.accessFlags)), unsigned(currentState.Write()));

				bool isFirstState = bid == 0;
				int lastBatchID = isFirstState ? -1 : usageRanges.states[bid - 1].batchID;
				bool stateHaveGap = isFirstState ? false : ((currentBatchID - lastBatchID) > 1);
				VulkanResourceState const& lastState = isFirstState ? cachedState : usageRanges.states[bid - 1].state;

				bool qfotNeeded = GetQueueFamilyIndex(lastState.queueType) != GetQueueFamilyIndex(currentState.queueType);
				if (isFirstState && cachedState.imageLayout == vk::ImageLayout::eUndefined)
					qfotNeeded = false;

				// The preceding graph has already been recorded. Append its release separately.
				if (qfotNeeded && isFirstState && image.GetType() != ImageHandle::ImageType::Internal)
				{
					int srcFamily = GetQueueFamilyIndex(lastState.queueType);
					int dstFamily = GetQueueFamilyIndex(currentState.queueType);

					auto& dstBatch = m_ExecutionBatches[currentBatchID];
					VulkanRenderStateBarriers& acquireContainer =
						(currentState.queueType == EGPUQueueType::eCompute)
						? dstBatch.computeAquireBarriers : dstBatch.aquireBarriers;

					vk::ImageMemoryBarrier acquireBarrier{};
					acquireBarrier.srcAccessMask = {};
					acquireBarrier.dstAccessMask = currentState.accessFlags;
					acquireBarrier.oldLayout = lastState.imageLayout;
					acquireBarrier.newLayout = currentState.imageLayout;
					acquireBarrier.srcQueueFamilyIndex = srcFamily;
					acquireBarrier.dstQueueFamilyIndex = dstFamily;
					acquireBarrier.image = m_LocalResourceManager.GetTexture(image);
					if (!acquireBarrier.image) continue;
					acquireBarrier.subresourceRange.aspectMask = GetImageAspectMask(image, graph);
					acquireBarrier.subresourceRange.baseMipLevel = 0;
					acquireBarrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
					acquireBarrier.subresourceRange.baseArrayLayer = 0;
					acquireBarrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
					auto releaseBarrier = acquireBarrier;
					releaseBarrier.srcAccessMask = lastState.accessFlags;
					releaseBarrier.dstAccessMask = {};
					dstBatch.Plan(currentState.queueType).ownershipImages.push_back(releaseBarrier);
					acquireContainer.AddImageBarrier(image, acquireBarrier);
				}

				// QFOT release+acquire for non-first-state cross-queue transitions
				if (qfotNeeded && !isFirstState)
				{
					int srcFamily = GetQueueFamilyIndex(lastState.queueType);
					int dstFamily = GetQueueFamilyIndex(currentState.queueType);

					// Release on src queue family
					{
						auto& srcBatch = m_ExecutionBatches[lastBatchID];
						VulkanRenderStateBarriers& releaseContainer =
							(lastState.queueType == EGPUQueueType::eCompute)
							? srcBatch.computeReleaseBarriers : srcBatch.releaseBarriers;

						vk::ImageMemoryBarrier releaseBarrier{};
						releaseBarrier.srcAccessMask = lastState.accessFlags;
						releaseBarrier.dstAccessMask = {};
						releaseBarrier.oldLayout = lastState.imageLayout;
						releaseBarrier.newLayout = currentState.imageLayout;
						releaseBarrier.srcQueueFamilyIndex = srcFamily;
						releaseBarrier.dstQueueFamilyIndex = dstFamily;
						releaseBarrier.image = m_LocalResourceManager.GetTexture(image);
						if (!releaseBarrier.image) continue;
						releaseBarrier.subresourceRange.aspectMask = GetImageAspectMask(image, graph);
						releaseBarrier.subresourceRange.baseMipLevel = 0;
						releaseBarrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
						releaseBarrier.subresourceRange.baseArrayLayer = 0;
						releaseBarrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
						releaseContainer.AddImageBarrier(image, releaseBarrier);
					}

					// Acquire on dst queue family
					{
						auto& dstBatch = m_ExecutionBatches[currentBatchID];
						VulkanRenderStateBarriers& acquireContainer =
							(currentState.queueType == EGPUQueueType::eCompute)
							? dstBatch.computeAquireBarriers : dstBatch.aquireBarriers;

						vk::ImageMemoryBarrier acquireBarrier{};
						acquireBarrier.srcAccessMask = {};
						acquireBarrier.dstAccessMask = currentState.accessFlags;
						acquireBarrier.oldLayout = lastState.imageLayout;
						acquireBarrier.newLayout = currentState.imageLayout;
						acquireBarrier.srcQueueFamilyIndex = srcFamily;
						acquireBarrier.dstQueueFamilyIndex = dstFamily;
						acquireBarrier.image = m_LocalResourceManager.GetTexture(image);
						if (!acquireBarrier.image) continue;
						acquireBarrier.subresourceRange.aspectMask = GetImageAspectMask(image, graph);
						acquireBarrier.subresourceRange.baseMipLevel = 0;
						acquireBarrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
						acquireBarrier.subresourceRange.baseArrayLayer = 0;
						acquireBarrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
						acquireContainer.AddImageBarrier(image, acquireBarrier);
					}
				}

				// Task 11.3: Skip duplicate regular barrier if QFOT acquire already emitted; route by queueType
				bool const qfotAcquireEmitted = qfotNeeded && (!isFirstState || image.GetType() != ImageHandle::ImageType::Internal);
				if (qfotAcquireEmitted)
					continue;

				if (lastState.accessFlags == currentState.accessFlags &&
					lastState.imageLayout == currentState.imageLayout && !lastState.Write())
					continue;

				auto& currentBatch = m_ExecutionBatches[currentBatchID];

				vk::ImageMemoryBarrier barrier{};
				barrier.srcAccessMask = lastState.accessFlags;
				barrier.dstAccessMask = currentState.accessFlags;
				barrier.oldLayout = lastState.imageLayout;
				barrier.newLayout = currentState.imageLayout;
				barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.image = m_LocalResourceManager.GetTexture(image);
				if (!barrier.image) continue;
				barrier.subresourceRange.aspectMask = GetImageAspectMask(image, graph);
				barrier.subresourceRange.baseMipLevel = 0;
				barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
				barrier.subresourceRange.baseArrayLayer = 0;
				barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

				// Task 11.1/11.4: Route regular barrier by queueType
				if (stateHaveGap)
				{
					// Same-queue gap: only need acquire barrier, skip redundant release
					VulkanRenderStateBarriers& acquireContainer = (currentState.queueType == EGPUQueueType::eCompute)
						? currentBatch.computeAquireBarriers : currentBatch.aquireBarriers;
					acquireContainer.AddImageBarrier(image, barrier);
				}
				else
				{
					VulkanRenderStateBarriers& acquireContainer = (currentState.queueType == EGPUQueueType::eCompute)
						? currentBatch.computeAquireBarriers : currentBatch.aquireBarriers;
					acquireContainer.AddImageBarrier(image, barrier);
				}
			}
		}

		for (auto& pair : m_BufferLifetimes)
		{
			BufferHandle const& buffer = pair.first;
			VulkanResourceUsageRangeData const& usageRanges = pair.second;
			VulkanResourceState cachedState = VulkanResourceState::InitializedBufferState();

			// Task 2.2: Read back cachedState for External buffers
			if (buffer.GetType() == BufferHandle::BufferType::External)
			{
				auto* native = buffer.GetBufferPtr<VulkanBuffer>();
				cachedState = native->GetResourceState();
				TrackExternalAccess(native->GraphAccess(), cachedState, usageRanges);
#ifdef CA_SHADER_LIFETIME_PROBES
				if (gs_trace::enabled())
				{
					VmaAllocationInfo allocation{};
					if (native->GetAllocation())
						GetApp()->GetMemoryManager().GetAllocationInfo(native->GetAllocation(), &allocation);
					GS_EVENT("bind res=%llu obj=%llu kind=1 external=1 heap=%llu begin=%llu end=%llu wrapper=%llu",
						gs_trace::id(static_cast<VkBuffer>(m_LocalResourceManager.GetBuffer(buffer))),
						gs_trace::id(&native->GraphAccess()), gs_trace::id(allocation.deviceMemory),
						gs_trace::id(allocation.offset), gs_trace::id(allocation.offset + allocation.size),
						gs_trace::id(buffer.GetExternalManagedBuffer().get()));
				}
#endif
			}

			for (int bid = 0; bid < usageRanges.states.size(); ++bid)
			{
				auto& batchAndState = usageRanges.states[bid];
				int currentBatchID = batchAndState.batchID;
				VulkanResourceState const& currentState = batchAndState.state;
				GS_EVENT("use res=%llu q=%u batch=%u access=%llu write=%u kind=1",
					gs_trace::id(static_cast<VkBuffer>(m_LocalResourceManager.GetBuffer(buffer))), unsigned(currentState.queueType),
					unsigned(currentBatchID), gs_trace::id(static_cast<VkAccessFlags>(currentState.accessFlags)), unsigned(currentState.Write()));

				bool isFirstState = bid == 0;
				int lastBatchID = isFirstState ? -1 : usageRanges.states[bid - 1].batchID;
				bool stateHaveGap = isFirstState ? false : ((currentBatchID - lastBatchID) > 1);
				VulkanResourceState const& lastState = isFirstState ? cachedState : usageRanges.states[bid - 1].state;

				bool qfotNeeded = GetQueueFamilyIndex(lastState.queueType) != GetQueueFamilyIndex(currentState.queueType);
				if (isFirstState && !cachedState.accessFlags)
					qfotNeeded = false;

				// Append the release on the last owner before the destination acquires.
				if (qfotNeeded && isFirstState && buffer.GetType() == BufferHandle::BufferType::External)
				{
					int srcFamily = GetQueueFamilyIndex(lastState.queueType);
					int dstFamily = GetQueueFamilyIndex(currentState.queueType);

					auto& dstBatch = m_ExecutionBatches[currentBatchID];
					VulkanRenderStateBarriers& acquireContainer =
						(currentState.queueType == EGPUQueueType::eCompute)
						? dstBatch.computeAquireBarriers : dstBatch.aquireBarriers;

					vk::BufferMemoryBarrier acquireBarrier{};
					acquireBarrier.srcAccessMask = {};
					acquireBarrier.dstAccessMask = currentState.accessFlags;
					acquireBarrier.srcQueueFamilyIndex = srcFamily;
					acquireBarrier.dstQueueFamilyIndex = dstFamily;
					acquireBarrier.buffer = m_LocalResourceManager.GetBuffer(buffer);
					if (!acquireBarrier.buffer) continue;
					acquireBarrier.offset = 0;
					acquireBarrier.size = VK_WHOLE_SIZE;
					auto releaseBarrier = acquireBarrier;
					releaseBarrier.srcAccessMask = lastState.accessFlags;
					releaseBarrier.dstAccessMask = {};
					dstBatch.Plan(currentState.queueType).ownershipBuffers.push_back(releaseBarrier);
					acquireContainer.AddBufferBarrier(buffer, acquireBarrier);
				}

				// QFOT release+acquire for non-first-state cross-queue transitions
				if (qfotNeeded && !isFirstState)
				{
					int srcFamily = GetQueueFamilyIndex(lastState.queueType);
					int dstFamily = GetQueueFamilyIndex(currentState.queueType);

					// Release on src queue family
					{
						auto& srcBatch = m_ExecutionBatches[lastBatchID];
						VulkanRenderStateBarriers& releaseContainer =
							(lastState.queueType == EGPUQueueType::eCompute)
							? srcBatch.computeReleaseBarriers : srcBatch.releaseBarriers;

						vk::BufferMemoryBarrier releaseBarrier{};
						releaseBarrier.srcAccessMask = lastState.accessFlags;
						releaseBarrier.dstAccessMask = {};
						releaseBarrier.srcQueueFamilyIndex = srcFamily;
						releaseBarrier.dstQueueFamilyIndex = dstFamily;
						releaseBarrier.buffer = m_LocalResourceManager.GetBuffer(buffer);
						if (!releaseBarrier.buffer) continue;
						releaseBarrier.offset = 0;
						releaseBarrier.size = VK_WHOLE_SIZE;
						releaseContainer.AddBufferBarrier(buffer, releaseBarrier);
					}

					// Acquire on dst queue family
					{
						auto& dstBatch = m_ExecutionBatches[currentBatchID];
						VulkanRenderStateBarriers& acquireContainer =
							(currentState.queueType == EGPUQueueType::eCompute)
							? dstBatch.computeAquireBarriers : dstBatch.aquireBarriers;

						vk::BufferMemoryBarrier acquireBarrier{};
						acquireBarrier.srcAccessMask = {};
						acquireBarrier.dstAccessMask = currentState.accessFlags;
						acquireBarrier.srcQueueFamilyIndex = srcFamily;
						acquireBarrier.dstQueueFamilyIndex = dstFamily;
						acquireBarrier.buffer = m_LocalResourceManager.GetBuffer(buffer);
						if (!acquireBarrier.buffer) continue;
						acquireBarrier.offset = 0;
						acquireBarrier.size = VK_WHOLE_SIZE;
						acquireContainer.AddBufferBarrier(buffer, acquireBarrier);
					}
				}

				// Task 11.3: Skip duplicate regular barrier if QFOT acquire already emitted
				if (qfotNeeded && (!isFirstState || buffer.GetType() == BufferHandle::BufferType::External))
					continue;

				if (lastState.accessFlags == currentState.accessFlags && !lastState.Write())
					continue;

				auto& currentBatch = m_ExecutionBatches[currentBatchID];

				vk::BufferMemoryBarrier barrier{};
				barrier.srcAccessMask = lastState.accessFlags;
				barrier.dstAccessMask = currentState.accessFlags;
				barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.buffer = m_LocalResourceManager.GetBuffer(buffer);
				if (!barrier.buffer) continue;
				barrier.offset = 0;
				barrier.size = VK_WHOLE_SIZE;

				// Task 11.2/11.4: Route regular barrier by queueType
				if (stateHaveGap)
				{
					// Same-queue gap: only need acquire barrier, skip redundant release
					VulkanRenderStateBarriers& acquireContainer = (currentState.queueType == EGPUQueueType::eCompute)
						? currentBatch.computeAquireBarriers : currentBatch.aquireBarriers;
					acquireContainer.AddBufferBarrier(buffer, barrier);
				}
				else
				{
					VulkanRenderStateBarriers& acquireContainer = (currentState.queueType == EGPUQueueType::eCompute)
						? currentBatch.computeAquireBarriers : currentBatch.aquireBarriers;
					acquireContainer.AddBufferBarrier(buffer, barrier);
				}
			}
		}

		for (auto const* pStruct : m_ConstantOrder)
		{
			auto const& cbufferUsage = m_CBufferLifetimes.at(pStruct);
			if (cbufferUsage.lifeTime.empty()) continue;

			uint64_t resourceId = m_ConstantBufferManager.GetResourceId(pStruct);
			if (resourceId == 0) continue;
			int initialBatchID = *cbufferUsage.lifeTime.begin();
			auto& initialBatch = m_ExecutionBatches[initialBatchID];
			EGPUQueueTypeFlags queueFlags = cbufferUsage.queueTypes;
			initialBatch.GetCBufferBarriers(queueFlags).AddCBuffer(resourceId, pStruct);
			auto const both = EGPUQueueTypeFlags(EGPUQueueType::eDirect) | EGPUQueueType::eCompute;
			if (queueFlags == both)
			{
				for (auto batchIndex : cbufferUsage.lifeTime)
				{
					auto& batch = m_ExecutionBatches[batchIndex];
					auto const use = batch.batchRWStates.cBufferUsageStates.find(pStruct);
					if (use == batch.batchRWStates.cBufferUsageStates.end() ||
						!(use->second & EGPUQueueTypeFlags(EGPUQueueType::eCompute))) continue;
					if (batchIndex == initialBatchID)
						batch.computePlan.waitsForDirectUpload = true;
					else
						batch.computePlan.DependOnOtherQueue(initialBatchID);
				}
			}
		}
	}

	static RenderBackend_Vulkan::RenderPassCacheKey RenderPassKey(GPUGraph const& graph, RenderPass const& pass)
	{
		RenderBackend_Vulkan::RenderPassCacheKey key{};
		auto const& attachments = pass.GetAttachments();
		for (size_t i = 0; i < attachments.size(); ++i)
		{
			auto format = VulkanTexture::ConvertFormat(GetDescriptor(graph, attachments[i]).format);
			if (static_cast<int>(i) == pass.GetDepthAttachmentIndex())
			{
				key.hasDepth = true;
				key.depthFormat = format;
			}
			else key.colorFormats.push_back(format);
			auto const& config = pass.GetAttachmentConfig(i);
			switch (config.loadOp)
			{
			case EAttachmentLoadOp::eLoad: key.loadOps.push_back(vk::AttachmentLoadOp::eLoad); break;
			case EAttachmentLoadOp::eClear: key.loadOps.push_back(vk::AttachmentLoadOp::eClear); break;
			case EAttachmentLoadOp::eDontCare: key.loadOps.push_back(vk::AttachmentLoadOp::eDontCare); break;
			}
			key.storeOps.push_back(config.storeOp == EAttachmentStoreOp::eStore ?
				vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare);
		}
		return key;
	}

	// Preserve the underlying driver exception (especially DeviceLost) while
	// distinguishing recording errors from a rejection or a failed submit.
	template<class Create>
	static auto RequireRasterObject(GraphSubmissionResult& submission, size_t pass, char const* stage, Create create)
	{
		try
		{
			auto object = create();
			if (!object) throw std::runtime_error("missing required raster object");
			return object;
		}
		catch (std::exception const& error)
		{
			submission.Fail(GraphError::Recording);
			GS_EVENT("raster_failure pass=%u stage=%s", unsigned(pass), stage);
			CA_LOG_ERR("Vulkan raster pass {} failed at {}: {}", pass, stage, error.what());
			throw;
		}
	}

	void VulkanGraphExecutor::BuildPipelineStates(GPUGraph const& graph)
	{
		auto pApp = GetApp();
		auto pipelineCache = pApp->GetPipelineCache();

		// Helper to map StencilStates to VkStencilOpState
		auto FillVkStencilOpState = [](DepthStencilStates::StencilStates const& src) -> vk::StencilOpState
		{
			vk::StencilOpState result{};
			result.failOp = EStencilOpToVkStencilOp(src.failOp);
			result.passOp = EStencilOpToVkStencilOp(src.passOp);
			result.depthFailOp = EStencilOpToVkStencilOp(src.depthFailOp);
			result.compareOp = ECompareOpToVkCompareOp(src.compareOp);
			result.compareMask = src.compareMask;
			result.writeMask = src.writeMask;
			result.reference = src.reference;
			return result;
		};

		for (size_t passID = 0; passID < graph.GetRenderPasses().size(); ++passID)
		{
			auto& rasterPass = graph.GetRenderPasses()[passID];
			auto& rasterPassData = m_RasterPassGPUData[passID];

			auto const& attachments = rasterPass.GetAttachments();
			if (attachments.empty()) continue;

			for (size_t batchID = 0; batchID < rasterPass.GetDrawCallBatches().size(); ++batchID)
			{
				auto& batch = rasterPass.GetDrawCallBatches()[batchID];
				auto& batchData = rasterPassData.drawcallBatchs[batchID];

				auto pipelineData = PipelineDescData::CombindDescData(rasterPass.GetPipelineStates(), batch.pipelineStateDesc);
				ShaderInfo const& shaderInfo = pipelineData.m_ShaderInfo;
				if (!shaderInfo.isValid()) continue;

				auto const version = graph.ShaderVersion(shaderInfo, batch);
				VulkanShaderFileInfo const* pFileInfo = pApp->GetShaderFileInfo(shaderInfo, version);
				if (pFileInfo == nullptr) continue;

				cahash::sha256_hash::result_type vertexProgramHash{};
				cahash::sha256_hash::result_type fragmentProgramHash{};
				cacore::NameHash vertexEntryPointName;
				cacore::NameHash fragmentEntryPointName;
				bool hasVertex = false;
				bool hasFragment = false;

				for (auto const& programInfo : pFileInfo->entryPointToShaderProgram)
				{
					if (programInfo.shaderType == ECompileShaderType::eVert)
					{
						vertexProgramHash = programInfo.programHash;
						vertexEntryPointName = programInfo.entryPointName;
						hasVertex = true;
					}
					else if (programInfo.shaderType == ECompileShaderType::eFrag)
					{
						fragmentProgramHash = programInfo.programHash;
						fragmentEntryPointName = programInfo.entryPointName;
						hasFragment = true;
					}
				}

				if (!hasVertex || !hasFragment)
				{
					CA_LOG_WARN("VulkanGraphExecutor: Shader missing vertex or fragment entry point, skipping pipeline creation");
					continue;
				}

				vk::ShaderModule vertexShaderModule = pApp->GetOrCreateShaderModule(version, vertexProgramHash);
				vk::ShaderModule fragmentShaderModule = pApp->GetOrCreateShaderModule(version, fragmentProgramHash);
				if (!vertexShaderModule || !fragmentShaderModule)
				{
					CA_LOG_WARN("VulkanGraphExecutor: Failed to create shader module(s), skipping pipeline creation");
					continue;
				}

				vk::PipelineLayout pipelineLayout = pApp->GetOrCreatePipelineLayout(version, pFileInfo->shaderBindingInfo);
				if (!pipelineLayout)
				{
					CA_LOG_WARN("VulkanGraphExecutor: Failed to create pipeline layout, skipping pipeline creation");
					continue;
				}

				vk::PipelineShaderStageCreateInfo vertexShaderStage{};
				vertexShaderStage.stage = vk::ShaderStageFlagBits::eVertex;
				vertexShaderStage.module = vertexShaderModule;
				vertexShaderStage.pName = vertexEntryPointName.c_str();

				vk::PipelineShaderStageCreateInfo fragmentShaderStage{};
				fragmentShaderStage.stage = vk::ShaderStageFlagBits::eFragment;
				fragmentShaderStage.module = fragmentShaderModule;
				fragmentShaderStage.pName = fragmentEntryPointName.c_str();

				auto const& inputAssemblyData = pipelineData.m_InputAssemblyStates.Get();
				auto const& pipelineStateData = pipelineData.m_PipelineStates.Get();

				// ===== Vertex Input State (deterministic single-pass algorithm) =====
				vk::PipelineVertexInputStateCreateInfo vertexInputState{};
				castl::vector<vk::VertexInputBindingDescription> vertexBindings;
				castl::vector<vk::VertexInputAttributeDescription> vertexAttributes;
				{
					// D3D12-style: scan all streams for semantic match, binding index by stream name
					castl::vector<cacore::NameHash> seenStreamKeys;

					if (!pFileInfo->reflectionData.m_VertexAttributes.empty())
					{
						if (batch.m_VertexInputDescs.empty())
						{
							CA_LOG_WARN("VulkanGraphExecutor: Shader has {} vertex attributes but batch has no vertex input descriptors",
								pFileInfo->reflectionData.m_VertexAttributes.size());
						}

						for (auto const& reflAttr : pFileInfo->reflectionData.m_VertexAttributes)
						{
							cacore::NameHash semanticNameHash(reflAttr.m_SematicName);

							// Scan all registered streams for matching semanticName + sematicIndex
							bool found = false;
							for (auto const& streamPair : batch.m_VertexInputDescs)
							{
								auto const& slotDesc = streamPair.second.Get();
								for (auto const& attr : slotDesc.attributes)
								{
									if (attr.semanticName == semanticNameHash && attr.sematicIndex == reflAttr.m_SematicIndex)
									{
										// Find or create binding index by stream name (map key)
										cacore::NameHash const& streamName = streamPair.first;
										int bindingIdx = -1;
										for (size_t k = 0; k < seenStreamKeys.size(); ++k)
										{
											if (seenStreamKeys[k] == streamName)
											{
												bindingIdx = static_cast<int>(k);
												break;
											}
										}
										if (bindingIdx < 0)
										{
											bindingIdx = static_cast<int>(seenStreamKeys.size());
											seenStreamKeys.push_back(streamName);

											vk::VertexInputBindingDescription binding{};
											binding.binding = static_cast<uint32_t>(bindingIdx);
											binding.stride = slotDesc.stride;
											binding.inputRate = slotDesc.perInstance
												? vk::VertexInputRate::eInstance
												: vk::VertexInputRate::eVertex;
											vertexBindings.push_back(binding);
										}

										vk::VertexInputAttributeDescription vkAttr{};
										vkAttr.location = reflAttr.m_Location;
										vkAttr.binding = static_cast<uint32_t>(bindingIdx);
										vkAttr.format = EVertexInputFormatToVkFormat(attr.format);
										vkAttr.offset = attr.offset;
										vertexAttributes.push_back(vkAttr);
										found = true;
										break;
									}
								}
								if (found) break;
							}
							if (!found)
							{
								CA_LOG_WARN("VulkanGraphExecutor: No vertex input found for shader attribute {}[{}]",
									reflAttr.m_SematicName, reflAttr.m_SematicIndex);
							}
						}
					}

					vertexInputState.vertexBindingDescriptionCount = static_cast<uint32_t>(vertexBindings.size());
					vertexInputState.pVertexBindingDescriptions = vertexBindings.data();
					vertexInputState.vertexAttributeDescriptionCount = static_cast<uint32_t>(vertexAttributes.size());
					vertexInputState.pVertexAttributeDescriptions = vertexAttributes.data();

					// F37: publish the binding order so RecordRenderPass binds vertex buffers
					// in the same sequence (indices must match the pipeline's bindings).
					batchData.vertexBindingStreamOrder = seenStreamKeys;
				}

				vk::PipelineInputAssemblyStateCreateInfo inputAssemblyState{};
				inputAssemblyState.topology = ETopologyToVkTopology(inputAssemblyData.topology);

				vk::PipelineViewportStateCreateInfo viewportState{};
				viewportState.viewportCount = 1;
				viewportState.scissorCount = 1;

				// ===== Dynamic State (VK_DYNAMIC_STATE_VIEWPORT + VK_DYNAMIC_STATE_SCISSOR) =====
				vk::DynamicState dynamicStates[] = { vk::DynamicState::eViewport, vk::DynamicState::eScissor };
				vk::PipelineDynamicStateCreateInfo dynamicState{};
				dynamicState.dynamicStateCount = 2;
				dynamicState.pDynamicStates = dynamicStates;

				vk::PipelineRasterizationStateCreateInfo rasterizationState{};
				rasterizationState.polygonMode = EPolygonModeToVkPolygonMode(pipelineStateData.rasterizationStates.polygonMode);
				rasterizationState.cullMode = ECullModeToVkCullModeFlags(pipelineStateData.rasterizationStates.cullMode);
				rasterizationState.frontFace = EFrontFaceToVkFrontFace(pipelineStateData.rasterizationStates.frontFace);
				rasterizationState.lineWidth = 1.0f;
				// unify-depth-clamp-switch: honor the shared enableDepthClamp field. true = depth-clamp
				// (render z<0 clamped to z=0) instead of clipping primitives to the z planes; false (default)
				// = standard near-plane clipping (z<0 culled). Requires the depthClamp device feature enabled
				// (VUID-VkPipelineRasterizationStateCreateInfo-depthClampEnable-00782).
				rasterizationState.depthClampEnable = pipelineStateData.rasterizationStates.enableDepthClamp ? VK_TRUE : VK_FALSE;

				vk::PipelineMultisampleStateCreateInfo multisampleState{};
				multisampleState.rasterizationSamples = VulkanTexture::ConvertSampleCount(pipelineStateData.msCount);

				// ===== Depth-Stencil State (shared between GPL and Monolithic) =====
				vk::PipelineDepthStencilStateCreateInfo depthStencilState{};
				{
					auto const& ds = pipelineStateData.depthStencilStates;
					depthStencilState.depthTestEnable = ds.depthTestEnable ? VK_TRUE : VK_FALSE;
					depthStencilState.depthWriteEnable = ds.depthWriteEnable ? VK_TRUE : VK_FALSE;
					depthStencilState.depthCompareOp = ECompareOpToVkCompareOp(ds.depthCompareOp);
					depthStencilState.stencilTestEnable = ds.stencilTestEnable ? VK_TRUE : VK_FALSE;
					depthStencilState.front = FillVkStencilOpState(ds.stencilStateFront);
					depthStencilState.back = FillVkStencilOpState(ds.stencilStateBack);
				}

				// ===== RenderPass (shared between GPL and Monolithic) =====
				auto rpKey = RenderPassKey(graph, rasterPass);
				auto renderPass = RequireRasterObject(m_Submission, passID, "pipeline_render_pass",
					[&] { return GetApp()->GetOrCreateRenderPass(rpKey); });

				// ===== MRT Blend State =====
				uint32_t attachmentCount = rasterPass.GetColorAttachmentCount();
				castl::vector<vk::PipelineColorBlendAttachmentState> blendAttachments;
				blendAttachments.resize(attachmentCount);
				for (uint32_t i = 0; i < attachmentCount; ++i)
				{
					auto const& src = pipelineStateData.colorAttachments.attachmentBlendStates[i];
					auto& dst = blendAttachments[i];
					dst.blendEnable = src.blendEnable ? VK_TRUE : VK_FALSE;
					dst.srcColorBlendFactor = EBlendFactorToVkBlendFactor(src.sourceColorBlendFactor);
					dst.dstColorBlendFactor = EBlendFactorToVkBlendFactor(src.destColorBlendFactor);
					dst.srcAlphaBlendFactor = EBlendFactorToVkBlendFactor(src.sourceAlphaBlendFactor);
					dst.dstAlphaBlendFactor = EBlendFactorToVkBlendFactor(src.destAlphaBlendFactor);
					dst.colorBlendOp = EBlendOpToVkBlendOp(src.colorBlendOp);
					dst.alphaBlendOp = EBlendOpToVkBlendOp(src.alphaBlendOp);
					dst.colorWriteMask = EColorChannelMaskToVkColorComponentFlags(src.channelMask);
				}

				vk::PipelineColorBlendStateCreateInfo colorBlendState{};
				colorBlendState.logicOpEnable = VK_FALSE;
				colorBlendState.logicOp = vk::LogicOp::eClear;
				colorBlendState.attachmentCount = attachmentCount;
				colorBlendState.pAttachments = blendAttachments.data();

				// Fill RenderStateCombination for cache lookup
				RenderStateCombination stateCombo;
				stateCombo.vertexBindings = vertexBindings;
				stateCombo.vertexAttributes = vertexAttributes;
				stateCombo.topology = inputAssemblyState.topology;
				stateCombo.blendAttachments = blendAttachments;
				stateCombo.depthFormat = rpKey.depthFormat;
				stateCombo.colorFormats = rpKey.colorFormats;
				stateCombo.sampleCount = multisampleState.rasterizationSamples;
				stateCombo.depthTestEnable = pipelineStateData.depthStencilStates.depthTestEnable;
				stateCombo.depthWriteEnable = pipelineStateData.depthStencilStates.depthWriteEnable;
				stateCombo.stencilTestEnable = pipelineStateData.depthStencilStates.stencilTestEnable;
				stateCombo.depthCompareOp = depthStencilState.depthCompareOp;
				stateCombo.stencilFront = depthStencilState.front;
				stateCombo.stencilBack = depthStencilState.back;
				stateCombo.primitiveRestartEnable = inputAssemblyData.topology == ETopology::eTriangleStrip ||
					inputAssemblyData.topology == ETopology::eLineStrip;
				// Copy rasterization state from the converted vk struct (same convention as topology/
				// sampleCount/depthCompareOp/stencil above). Without these the cache key would miss
				// cullMode/frontFace/polygonMode/depthClampEnable and two passes sharing a shader but
				// differing in rasterization would bind the first-built VkPipeline.
				stateCombo.polygonMode = rasterizationState.polygonMode;
				stateCombo.cullMode = rasterizationState.cullMode;
				stateCombo.frontFace = rasterizationState.frontFace;
				stateCombo.depthClampEnable = rasterizationState.depthClampEnable ? true : false;
				stateCombo.vertexShaderHash = vertexProgramHash;
				if (hasFragment)
					stateCombo.fragmentShaderHash = fragmentProgramHash;

				auto& pipelineLibrary = pApp->GetPipelineLibrary(version);
				auto& pipelineLibraryCache = pApp->GetPipelineLibraryCache(version);
				size_t cacheKey = cacore::hash_combine(pipelineLibraryCache.GenerateHashKey(stateCombo), shaderInfo.path.GetHash());
				batchData.pipeline = pipelineLibraryCache.TryGetCachedPipeline(cacheKey);

				if (!batchData.pipeline)
				{
					if (pipelineLibrary.IsSupported())
					{
						// ===== GPL Path =====
						auto vertexInputLib = pipelineLibrary.CreateVertexInputLibrary(
							vertexInputState, inputAssemblyState, pipelineCache);
						auto preRasterLib = pipelineLibrary.CreatePreRasterizationLibrary(
							vertexShaderStage, nullptr, nullptr, nullptr,
							pipelineLayout,
								viewportState, rasterizationState, &dynamicState, pipelineCache);
						auto fragmentLib = pipelineLibrary.CreateFragmentLibrary(
							fragmentShaderStage, pipelineLayout, renderPass, &depthStencilState, pipelineCache);
						auto fragmentOutputLib = pipelineLibrary.CreateFragmentOutputLibrary(
							multisampleState, &depthStencilState, colorBlendState, renderPass, pipelineCache);

						PipelineLibraryParts parts{};
						parts.vertexInputLibrary = vertexInputLib;
						parts.preRasterizationLibrary = preRasterLib;
						parts.fragmentLibrary = fragmentLib;
						parts.fragmentOutputLibrary = fragmentOutputLib;
						parts.isComplete = true;

						batchData.pipeline = pipelineLibrary.LinkPipeline(
							parts, pipelineLayout, renderPass, 0, pipelineCache);

						if (!batchData.pipeline)
						{
							// F25: do NOT destroy the library parts here — every Create*Library
							// pushes its handle into VulkanPipelineLibrary::m_CreatedPipelines,
							// which owns destruction at Release(). Destroying them here would
							// double-destroy the same handles later.
							CA_LOG_ERR("BuildPipelineStates: GPL LinkPipeline failed; library parts stay owned by "
								"VulkanPipelineLibrary::Release");
						}
					}
					else
					{
						// ===== Monolithic Path =====
						vk::PipelineShaderStageCreateInfo stages[] = { vertexShaderStage, fragmentShaderStage };

						vk::GraphicsPipelineCreateInfo createInfo{};
						createInfo.stageCount = 2;
						createInfo.pStages = stages;
						createInfo.pVertexInputState = &vertexInputState;
						createInfo.pInputAssemblyState = &inputAssemblyState;
						createInfo.pViewportState = &viewportState;
						createInfo.pDynamicState = &dynamicState;
						createInfo.pRasterizationState = &rasterizationState;
						createInfo.pMultisampleState = &multisampleState;
						createInfo.pDepthStencilState = &depthStencilState;
						createInfo.pColorBlendState = &colorBlendState;
						createInfo.layout = pipelineLayout;
						createInfo.renderPass = renderPass;

						batchData.pipeline = pipelineLibrary.CreateMonolithicPipeline(
							createInfo, pipelineCache);
					}

					if (batchData.pipeline)
						pipelineLibraryCache.CachePipeline(cacheKey, batchData.pipeline);
				}

				batchData.pipelineLayout = pipelineLayout;
			}
		}

		for (size_t passID = 0; passID < graph.GetComputePasses().size(); ++passID)
		{
			auto& computePass = graph.GetComputePasses()[passID];
			auto& computePassData = m_ComputePassGPUData[passID];

			for (size_t dispatchID = 0; dispatchID < computePass.dispatchs.size(); ++dispatchID)
			{
				auto& dispatch = computePass.dispatchs[dispatchID];
				auto& dispatchData = computePassData.dispatchs[dispatchID];

				ShaderInfo const& shaderInfo = dispatch.m_ShaderInfo;
				if (!shaderInfo.isValid()) continue;

				auto const version = graph.ShaderVersion(shaderInfo, dispatch);
				VulkanShaderFileInfo const* pFileInfo = pApp->GetShaderFileInfo(shaderInfo, version);
				if (pFileInfo == nullptr) continue;

				cahash::sha256_hash::result_type computeProgramHash{};
				cacore::NameHash computeEntryPointName;
				bool hasCompute = false;

				for (auto const& programInfo : pFileInfo->entryPointToShaderProgram)
				{
					if (programInfo.shaderType == ECompileShaderType::eComp &&
						(dispatch.kernelName.empty() || programInfo.entryPointName.Get() == dispatch.kernelName))
					{
						computeProgramHash = programInfo.programHash;
						computeEntryPointName = programInfo.entryPointName;
						hasCompute = true;
						break;
					}
				}

				if (!hasCompute) continue;

				vk::ShaderModule computeShaderModule = pApp->GetOrCreateShaderModule(version, computeProgramHash);
				if (!computeShaderModule)
				{
					CA_LOG_WARN("VulkanGraphExecutor: Failed to create compute shader module, skipping pipeline creation");
					continue;
				}
				vk::PipelineLayout pipelineLayout = pApp->GetOrCreatePipelineLayout(version, pFileInfo->shaderBindingInfo);
				if (!pipelineLayout)
				{
					CA_LOG_WARN("VulkanGraphExecutor: Failed to create compute pipeline layout, skipping pipeline creation");
					continue;
				}

				vk::PipelineShaderStageCreateInfo computeShaderStage{};
				computeShaderStage.stage = vk::ShaderStageFlagBits::eCompute;
				computeShaderStage.module = computeShaderModule;
				computeShaderStage.pName = computeEntryPointName.c_str();

				vk::ComputePipelineCreateInfo createInfo{};
				createInfo.layout = pipelineLayout;
				createInfo.stage = computeShaderStage;

				dispatchData.pipeline = pApp->GetOrCreateComputePipeline(version, shaderInfo.path, createInfo);
				dispatchData.pipelineLayout = pipelineLayout;
			}
		}
	}

	// Task 3.3: CommandBuffer from FrameContext's CommandListManager
	void VulkanGraphExecutor::Execute(GPUGraph const& graph)
	{
		// Do not flatten a graph containing a second queue. In particular,
		// ownership transfers can require compute commands even without a dispatch.
		const bool merge = m_ExecutionBatches.size() > 1 && !forceBatchSubmissions &&
			std::none_of(m_ExecutionBatches.begin(), m_ExecutionBatches.end(),
				[](auto const& batch) { return batch.NeedsComputeCommands(); });
		castl::vector<vk::CommandBuffer> combined;
		try
		{
			if (merge) combined.reserve(m_ExecutionBatches.size());
			for (auto& batch : m_ExecutionBatches)
			{
				RecordBatchCommands(batch, graph, !combined.empty());
				if (m_SubmitFailed || m_Submission.Failed()) return;
				if (merge) combined.push_back(batch.directCommandBuffer);
			}
		}
		catch (vk::SystemError const&)
		{
			m_Submission.Fail(GraphError::Recording);
			throw;
		}
		catch (std::bad_alloc const&)
		{
			m_Submission.Fail(GraphError::Recording);
			throw;
		}
		SubmitBatches(graph, combined);
	}

	// Task 3.3: Get CommandBuffer from FrameContext's CommandListManager
	// Task 3.5: Staging buffer allocation via LinearMemoryManager
	void VulkanGraphExecutor::RecordBatchCommands(VulkanGPUExecutionBatch& batch, GPUGraph const& graph, bool afterDirectBatch)
	{
		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanGraphExecutor: RecordBatchCommands entry");
		auto& resourceManager = m_CurrentFrameContext->GetResourceManager();
		auto& cmdListManager = resourceManager.GetCommandListManager();
		auto device = GetDevice();
		auto& stagingManager = resourceManager.GetStagingMemoryManager();

		auto uploadCBufferBarriers = [&](VulkanCBufferInitializeBarriers& cbufferBarriers, vk::CommandBuffer targetCmdBuf, bool isComputeCmdBuf)
		{
			if (!cbufferBarriers.AnyBarrier()) return;

			// F33: on the compute command buffer the dst stage must not include
			// VERTEX_SHADER/FRAGMENT_SHADER (compute-only queue families don't support
			// graphics stages) — COMPUTE_SHADER covers the uniform read there.
			vk::PipelineStageFlags dstStages = isComputeCmdBuf
				? vk::PipelineStageFlagBits::eComputeShader
				: (vk::PipelineStageFlagBits::eVertexShader | vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader);

			for (auto& [resourceId, pStruct] : cbufferBarriers.cbufferData)
			{
				if (!pStruct) continue;

				uint64_t bufferSize = pStruct->GetCBufferSize();
				if (bufferSize == 0) continue;
				vk::Buffer gpuBuffer = m_LocalResourceManager.GetBuffer(resourceId);
				if (!gpuBuffer)
				{
					m_Submission.Fail(GraphError::Recording);
					throw std::runtime_error("Missing Vulkan uniform buffer");
				}

				auto stagingAlloc = stagingManager.AllocUploadStagingBuffer(bufferSize, 1);
				if (!stagingAlloc.buffer || !stagingAlloc.mappedPtr || stagingAlloc.size < bufferSize)
				{
					m_Submission.Fail(GraphError::Recording);
					throw std::runtime_error("Vulkan uniform staging allocation failed");
				}

				pStruct->UploadConstants({static_cast<unsigned char*>(stagingAlloc.mappedPtr), static_cast<size_t>(bufferSize)});

				if (!stagingManager.Flush(stagingAlloc))
				{
					m_Submission.Fail(GraphError::Recording);
					throw std::runtime_error("Vulkan uniform staging flush failed");
				}
				vk::BufferCopy copyRegion{};
				copyRegion.srcOffset = stagingAlloc.offset;
				copyRegion.dstOffset = 0;
				copyRegion.size = bufferSize;
				targetCmdBuf.copyBuffer(stagingAlloc.buffer, gpuBuffer, 1, &copyRegion);
				GS_EVENT("constant_copy cmd=%llu dst=%llu src=%llu srcoffset=%llu size=%llu",
					gs_trace::id(static_cast<VkCommandBuffer>(targetCmdBuf)), gs_trace::id(static_cast<VkBuffer>(gpuBuffer)),
					gs_trace::id(static_cast<VkBuffer>(stagingAlloc.buffer)), copyRegion.srcOffset, copyRegion.size);

				vk::BufferMemoryBarrier barrier{};
				barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
				barrier.dstAccessMask = vk::AccessFlagBits::eUniformRead;
				barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.buffer = gpuBuffer;
				barrier.offset = 0;
				barrier.size = bufferSize;

				targetCmdBuf.pipelineBarrier(
					vk::PipelineStageFlagBits::eTransfer,
					dstStages,
					vk::DependencyFlags{},
					{}, barrier, {});
#if defined(CA_SHADER_LIFETIME_PROBES)
				TraceBarrier(targetCmdBuf, vk::PipelineStageFlagBits::eTransfer, dstStages, barrier);
#endif
			}
		};

		// Task 4.1: Determine if compute command buffer is needed
		const bool needsComputeCmdBuf = batch.NeedsComputeCommands();

		if (needsComputeCmdBuf)
		{
			batch.computeCommandBuffer = cmdListManager.ComputeCommand();

			vk::CommandBufferBeginInfo cBeginInfo{};
			cBeginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
			batch.computeCommandBuffer.begin(cBeginInfo);
			GS_EVENT("record cmd=%llu q=%u batch=%llu",
				gs_trace::id(static_cast<VkCommandBuffer>(batch.computeCommandBuffer)), unsigned(EGPUQueueType::eCompute),
				gs_trace::id(&batch - m_ExecutionBatches.data()));

			// Task 4.2: computeAquireBarriers first on compute queue
			if (batch.computeAquireBarriers.AnyBarrier())
				batch.computeAquireBarriers.ExecuteBarriers(batch.computeCommandBuffer, true);

			// Upload compute CBuffer data on compute command buffer
			uploadCBufferBarriers(batch.computeCBufferBarriers, batch.computeCommandBuffer, true);
		}

		// === Direct command buffer ===
		batch.directCommandBuffer = cmdListManager.GraphicsCommand();

		vk::CommandBufferBeginInfo beginInfo{};
		beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
		batch.directCommandBuffer.begin(beginInfo);
		GS_EVENT("record cmd=%llu q=%u batch=%llu",
			gs_trace::id(static_cast<VkCommandBuffer>(batch.directCommandBuffer)), unsigned(EGPUQueueType::eDirect),
			gs_trace::id(&batch - m_ExecutionBatches.data()));
		if (afterDirectBatch)
		{
			// Submission order alone is not a memory dependency. Cover writes
			// including partially overlapping aliases before layout transitions.
			vk::MemoryBarrier boundary{};
			boundary.srcAccessMask = vk::AccessFlagBits::eMemoryWrite;
			boundary.dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite;
			batch.directCommandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands,
				vk::PipelineStageFlagBits::eAllCommands, {}, boundary, {}, {});
			GS_EVENT("barrier_call cmd=%llu scope=2", gs_trace::id(static_cast<VkCommandBuffer>(batch.directCommandBuffer)));
#if defined(CA_SHADER_LIFETIME_PROBES)
			TraceBarrier(batch.directCommandBuffer, vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eAllCommands, boundary);
#endif
		}

		// 计时（任务 3.1）：本批次从哪个槽位开始写时间戳。普通 ExecuteGraph 的 m_pTiming 为空，
		// 整段计时逻辑不执行（design D6）。
		uint32_t const timingSlotBeginDirect = (m_pTiming != nullptr) ? m_pTiming->SlotCount(false) : 0;
		uint32_t const timingSlotBeginCompute = (m_pTiming != nullptr) ? m_pTiming->SlotCount(true) : 0;

		if (batch.aquireBarriers.AnyBarrier())
			batch.aquireBarriers.ExecuteBarriers(batch.directCommandBuffer);


		// Upload direct CBuffer data on direct command buffer
		uploadCBufferBarriers(batch.cbufferBarriers, batch.directCommandBuffer, false);


		// Task 4.4: If no compute cmd buf, upload compute CBuffer data on direct (fallback)
		if (!needsComputeCmdBuf)
			uploadCBufferBarriers(batch.computeCBufferBarriers, batch.directCommandBuffer, false);


		for (int rasterPassID : batch.rasterPassRefs)
			RecordRenderPass(batch, rasterPassID, graph);


		// RecordComputePass routes to computeCommandBuffer when available
		for (int computePassID : batch.computePassRefs)
			RecordComputePass(batch, computePassID, graph, graph.GetComputePasses()[computePassID].asyncCompute && m_ComputeQueueFamily != static_cast<int>(vk::QueueFamilyIgnored));

		for (int transferPassID : batch.transferPassRefs)
			RecordTransferPass(batch, transferPassID, graph);

		if (batch.releaseBarriers.AnyBarrier())
			batch.releaseBarriers.ExecuteBarriers(batch.directCommandBuffer);

		// 查询结果复制必须在 endRenderPass() 之后、命令缓冲区 end() 之前（design D10）。
		if (m_pTiming != nullptr)
		{
			m_pTiming->CopyRecordedRange(batch.directCommandBuffer, false, timingSlotBeginDirect);
		}
		batch.directCommandBuffer.end();

		// === Finalize compute command buffer ===
		if (needsComputeCmdBuf)
		{
			// Task 4.2: computeReleaseBarriers last on compute queue
			if (batch.computeReleaseBarriers.AnyBarrier())
				batch.computeReleaseBarriers.ExecuteBarriers(batch.computeCommandBuffer, true);

			if (m_pTiming != nullptr)
			{
				m_pTiming->CopyRecordedRange(batch.computeCommandBuffer, true, timingSlotBeginCompute);
			}
			batch.computeCommandBuffer.end();
		}
		// The command pool still owns the buffer, but an empty graphics recording
		// does not constitute a second queue of work for a compute-only batch.
		if (needsComputeCmdBuf && !batch.hasFinalizePass && batch.rasterPassRefs.empty() &&
			batch.transferPassRefs.empty() && !batch.aquireBarriers.AnyBarrier() &&
			!batch.releaseBarriers.AnyBarrier() && !batch.cbufferBarriers.AnyBarrier() &&
			std::all_of(batch.computePassRefs.begin(), batch.computePassRefs.end(),
				[&](uint32_t pass) { return graph.GetComputePasses()[pass].asyncCompute; }))
			batch.directCommandBuffer = nullptr;
	}

	void VulkanGraphExecutor::RecordRenderPass(VulkanGPUExecutionBatch& batch,
		uint32_t rasterPassID, GPUGraph const& graph)
	{
		auto& rasterPass = graph.GetRenderPasses()[rasterPassID];
		auto& rasterData = m_RasterPassGPUData[rasterPassID];
		auto cmdBuf = batch.directCommandBuffer;

		auto const& attachments = rasterPass.GetAttachments();
		if (attachments.empty())
		{
			auto const& batches = rasterPass.GetDrawCallBatches();
			RequireRasterObject(m_Submission, rasterPassID, "attachments", [&] {
				return std::none_of(batches.begin(), batches.end(),
					[](auto const& draws) { return !draws.m_DrawCalls.empty(); });
			});
			return;
		}

		GPUTextureDescriptor firstAttachmentDesc = GetDescriptor(graph, attachments[0]);

		vk::Viewport viewport{ 0.0f, static_cast<float>(firstAttachmentDesc.height), static_cast<float>(firstAttachmentDesc.width),
			-static_cast<float>(firstAttachmentDesc.height), 0.0f, 1.0f };
		vk::Rect2D scissor{ {0, 0}, {firstAttachmentDesc.width, firstAttachmentDesc.height} };
		cmdBuf.setViewport(0, viewport);
		cmdBuf.setScissor(0, scissor);

		// Build render pass cache key
		auto rpKey = RenderPassKey(graph, rasterPass);
		auto renderPass = RequireRasterObject(m_Submission, rasterPassID, "render_pass",
			[&] { return GetApp()->GetOrCreateRenderPass(rpKey); });
		castl::vector<vk::ImageView> attachmentViews;
		attachmentViews.reserve(attachments.size());
		for (auto& attachment : attachments)
			attachmentViews.push_back(RequireRasterObject(m_Submission, rasterPassID, "attachment_view",
				[&] { return m_LocalResourceManager.GetTextureView(attachment); }));

		auto framebuffer = RequireRasterObject(m_Submission, rasterPassID, "framebuffer", [&] {
			bool const graphOwned = m_Submission.deferred || std::any_of(attachments.begin(), attachments.end(),
				[](ImageHandle const& image) { return image.IsIntternal(); });
			if (!graphOwned)
				return GetApp()->GetOrCreateFramebuffer(renderPass, attachmentViews,
					firstAttachmentDesc.width, firstAttachmentDesc.height, m_InsertedFramebuffers);
			vk::FramebufferCreateInfo info({}, renderPass, attachmentViews,
				firstAttachmentDesc.width, firstAttachmentDesc.height, 1);
			auto owned = GetApp()->CreateFramebuffer(info, true);
			if (!owned) return vk::Framebuffer{};
			m_RecordedFramebuffers.push_back(*owned);
			return owned.release();
		});

		castl::vector<vk::ClearValue> clearValues;
		for (size_t i = 0; i < attachments.size(); ++i)
		{
			auto const& config = rasterPass.GetAttachmentConfig(i);
			vk::ClearValue clearValue{};
			if (static_cast<int>(i) == rasterPass.GetDepthAttachmentIndex())
			{
				clearValue.depthStencil.depth = config.clearValue.depthStencil.depth;
				clearValue.depthStencil.stencil = config.clearValue.depthStencil.stencil;
			}
			else
			{
				clearValue.color.float32[0] = config.clearValue.color.r;
				clearValue.color.float32[1] = config.clearValue.color.g;
				clearValue.color.float32[2] = config.clearValue.color.b;
				clearValue.color.float32[3] = config.clearValue.color.a;
			}
			clearValues.push_back(clearValue);
		}

		vk::RenderPassBeginInfo renderPassBegin{};
		renderPassBegin.renderPass = renderPass;
		renderPassBegin.framebuffer = framebuffer;
		renderPassBegin.renderArea.offset = vk::Offset2D{ 0, 0 };
		renderPassBegin.renderArea.extent = vk::Extent2D{ firstAttachmentDesc.width, firstAttachmentDesc.height };
		renderPassBegin.clearValueCount = static_cast<uint32_t>(clearValues.size());
		renderPassBegin.pClearValues = clearValues.data();

		// 计时（任务 3.1）：起点在 beginRenderPass **之前**（render pass 外），终点在 endRenderPass 之后。
		if (m_pTiming != nullptr)
		{
			m_pTiming->RecordPassBegin(cmdBuf, false, EGPUTimedPassType::eRender, rasterPassID,
				GetRenderPassTimingName(graph, rasterPassID), EGPUQueueType::eDirect);
		}

		PassLabel label(GetDevice(), cmdBuf, [&] {
			auto const* role = graph.GetFinalizePass().m_PresentBackBuffers.empty() ? "main/" : "presentGraph/";
			return castl::string(role) + GetRenderPassTimingName(graph, rasterPassID);
		});
		cmdBuf.beginRenderPass(renderPassBegin, vk::SubpassContents::eInline);
#if defined(CA_SHADER_LIFETIME_PROBES)
		for (size_t i = 0; i < attachments.size(); ++i)
		{
			auto const& handle = attachments[i];
			auto* texture = handle.GetType() == ImageHandle::ImageType::External ? handle.GetTexturePtr<VulkanTexture>() : nullptr;
			GS_EVENT("attachment cmd=%llu res=%llu slot=%u view=%llu owner=%llu clear=%u", gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)),
				gs_trace::id(static_cast<VkImage>(m_LocalResourceManager.GetTexture(handle))), unsigned(i),
				gs_trace::id(static_cast<VkImageView>(attachmentViews[i])), gs_trace::id(texture ? &texture->GraphAccess() : nullptr),
				unsigned(rpKey.loadOps[i] == vk::AttachmentLoadOp::eClear));
			IV_EVENT("rt_begin cmd=%llu pass=%u slot=%u fb=%llu rp=%llu view=%llu load=%u store=%u",
				gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)), unsigned(rasterPassID), unsigned(i),
				gs_trace::id(static_cast<VkFramebuffer>(renderPassBegin.framebuffer)),
				gs_trace::id(static_cast<VkRenderPass>(renderPassBegin.renderPass)), gs_trace::id(static_cast<VkImageView>(attachmentViews[i])),
				unsigned(rpKey.loadOps[i]), unsigned(rpKey.storeOps[i]));
		}
#endif

		for (size_t batchID = 0; batchID < rasterPass.GetDrawCallBatches().size(); ++batchID)
		{
			auto& drawcallBatch = rasterPass.GetDrawCallBatches()[batchID];
			auto& batchData = rasterData.drawcallBatchs[batchID];

			if (drawcallBatch.m_DrawCalls.empty()) continue;
			RequireRasterObject(m_Submission, rasterPassID, "pipeline", [&] { return batchData.pipeline; });
			cmdBuf.bindPipeline(vk::PipelineBindPoint::eGraphics, batchData.pipeline);

			if (batchData.pResourceBindingInstance && batchData.pipelineLayout)
			{
				auto descriptorSets = batchData.pResourceBindingInstance->GetDescriptorSetsSorted();
				if (!descriptorSets.empty())
				{
					uint32_t firstSet = descriptorSets[0].first;
					castl::vector<vk::DescriptorSet> sets;
					sets.push_back(descriptorSets[0].second);

					for (uint32_t i = 1; i <= descriptorSets.size(); ++i)
					{
						bool isContinuation = (i < descriptorSets.size())
							&& (descriptorSets[i].first == descriptorSets[i - 1].first + 1);

						if (!isContinuation)
						{
							cmdBuf.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
								batchData.pipelineLayout, firstSet,
								static_cast<uint32_t>(sets.size()), sets.data(), 0, nullptr);
#ifdef CA_SHADER_LIFETIME_PROBES
							if (transient_interval_trace::enabled())
								for (uint32_t s = 0; s < sets.size(); ++s)
									IV_EVENT("graphics_descriptor cmd=%llu table=%llu slot=%u", gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)),
										gs_trace::id(static_cast<VkDescriptorSet>(sets[s])), firstSet + s);
#endif
							sets.clear();
							if (i < descriptorSets.size())
							{
								firstSet = descriptorSets[i].first;
								sets.push_back(descriptorSets[i].second);
							}
						}
						else
						{
							sets.push_back(descriptorSets[i].second);
						}
					}
				}
			}

			for (size_t drawcallID = 0; drawcallID < drawcallBatch.m_DrawCalls.size(); ++drawcallID)
			{
				auto& drawcall = drawcallBatch.m_DrawCalls[drawcallID];
				auto& drawInfo = drawcall.GetDrawInfo();

				auto const& vertBuffers = drawcall.GetVertexBuffers();
				if (!vertBuffers.empty())
				{
					// F37/F37a: bind each stream at its EXPLICIT pipeline binding index
					// (= position in batchData.vertexBindingStreamOrder, which matches
					// BuildPipelineStates' seenStreamKeys). Binding a compacted list at
					// firstBinding=0 would misalign indices when a drawcall lacks some
					// streams from the order.
					auto const& order = batchData.vertexBindingStreamOrder;
					for (size_t oi = 0; oi < order.size(); ++oi)
					{
						auto it = vertBuffers.find(order[oi]);
						if (it == vertBuffers.end()) continue;
						vk::Buffer buffer = m_LocalResourceManager.GetBuffer(it->second);
						if (!buffer) continue;
						vk::DeviceSize zero = 0;
						cmdBuf.bindVertexBuffers(static_cast<uint32_t>(oi), buffer, zero);
						GS_EVENT("vertex cmd=%llu res=%llu", gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)), gs_trace::id(static_cast<VkBuffer>(buffer)));
					}
					// Fallback: streams registered after pipeline build (absent from the
					// order) append after the ordered slots, in map order.
					uint32_t fallbackBinding = static_cast<uint32_t>(order.size());
					for (auto const& [name, bufferHandle] : vertBuffers)
					{
						bool alreadyBound = false;
						for (auto const& streamName : order)
						{
							if (streamName == name) { alreadyBound = true; break; }
						}
						if (alreadyBound) continue;
						vk::Buffer buffer = m_LocalResourceManager.GetBuffer(bufferHandle);
						if (!buffer) continue;
						vk::DeviceSize zero = 0;
						cmdBuf.bindVertexBuffers(fallbackBinding, buffer, zero);
						GS_EVENT("vertex cmd=%llu res=%llu", gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)), gs_trace::id(static_cast<VkBuffer>(buffer)));
						++fallbackBinding;
					}
				}

				auto const& vp = drawcall.GetViewPort();
				if (vp.Valid())
				{
					vk::Viewport dynViewport{ static_cast<float>(vp->x), static_cast<float>(vp->y + vp->height),
						static_cast<float>(vp->width), -static_cast<float>(vp->height), 0.0f, 1.0f };
					cmdBuf.setViewport(0, dynViewport);
				}
				auto const& sc = drawcall.GetScissor();
				if (sc.Valid())
				{
					vk::Rect2D dynScissor{ {sc->x, sc->y}, {static_cast<uint32_t>(sc->width), static_cast<uint32_t>(sc->height)} };
					cmdBuf.setScissor(0, dynScissor);
				}

				if (drawInfo.drawIndexed)
				{
					auto const& indexBufferData = drawcall.GetIndexBuffer();
					if (indexBufferData.IsValid())
					{
						vk::Buffer indexBuffer = m_LocalResourceManager.GetBuffer(indexBufferData.indexBufferHandle);
						if (indexBuffer)
						{
							vk::IndexType indexType = indexBufferData.indexBufferType == EIndexBufferType::e16
								? vk::IndexType::eUint16 : vk::IndexType::eUint32;
							cmdBuf.bindIndexBuffer(indexBuffer, indexBufferData.indexBufferOffset, indexType);
							GS_EVENT("index cmd=%llu res=%llu", gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)), gs_trace::id(static_cast<VkBuffer>(indexBuffer)));
						}
					}
					cmdBuf.drawIndexed(drawInfo.indexCount, drawInfo.instanceCount,
						drawInfo.indexOffset, drawInfo.vertexOffset, drawInfo.firstInstanceID);
				}
				else
				{
					cmdBuf.draw(drawInfo.vertexCount, drawInfo.instanceCount,
						drawInfo.vertexOffset, drawInfo.firstInstanceID);
#if defined(CA_SHADER_LIFETIME_PROBES)
					if (placement_probe::traceBlocks)
						std::printf("[block] draw pass=%u\n", unsigned(rasterPassID));
#endif
				}
				GS_EVENT("draw cmd=%llu indexed=%u count=%u instances=%u",
					gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)), unsigned(drawInfo.drawIndexed),
					unsigned(drawInfo.drawIndexed ? drawInfo.indexCount : drawInfo.vertexCount), unsigned(drawInfo.instanceCount));
			}
		}

		cmdBuf.endRenderPass();

		if (m_pTiming != nullptr)
		{
			m_pTiming->RecordPassEnd(cmdBuf, false);
		}
	}

	void VulkanGraphExecutor::RecordComputePass(VulkanGPUExecutionBatch& batch,
		uint32_t computePassID, GPUGraph const& graph, bool asyncCompute)
	{
		auto& computePass = graph.GetComputePasses()[computePassID];
		auto& computeData = m_ComputePassGPUData[computePassID];

		// Task 7.2: Per-pass routing -- asyncCompute && computeCmdBuf -> compute, else -> direct
		vk::CommandBuffer targetCmdBuf = (asyncCompute && batch.computeCommandBuffer)
			? batch.computeCommandBuffer : batch.directCommandBuffer;

		// 计时（任务 3.1）：用哪个查询池取决于实际记录在哪个命令缓冲区；结果里的 queue 反映实际队列
		// —— compute 命令缓冲区提交到独立计算队列时才报 eCompute，回退到图形队列时如实报 eDirect
		// （spec 场景二）。
		PassLabel label(GetDevice(), targetCmdBuf, [&] { return GetComputePassTimingName(computePassID); });
		bool const onComputeCommandBuffer = (batch.computeCommandBuffer != vk::CommandBuffer{})
			&& (targetCmdBuf == batch.computeCommandBuffer);
		if (m_pTiming != nullptr)
		{
			auto const& queueContext = GetApp()->GetQueueContext();
			EGPUQueueType const reportedQueue = (onComputeCommandBuffer
				&& queueContext.GetComputeQueueFamily() != queueContext.GetGraphicsQueueFamily())
				? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
			m_pTiming->RecordPassBegin(targetCmdBuf, onComputeCommandBuffer, EGPUTimedPassType::eCompute,
				computePassID, GetComputePassTimingName(computePassID), reportedQueue);
		}

		for (size_t dispatchID = 0; dispatchID < computePass.dispatchs.size(); ++dispatchID)
		{
			auto& dispatch = computePass.dispatchs[dispatchID];
			auto& dispatchData = computeData.dispatchs[dispatchID];

			if (!dispatchData.pipeline) continue;
			targetCmdBuf.bindPipeline(vk::PipelineBindPoint::eCompute, dispatchData.pipeline);

			if (dispatchData.pResourceBindingInstance && dispatchData.pipelineLayout)
			{
				auto descriptorSets = dispatchData.pResourceBindingInstance->GetDescriptorSetsSorted();
				if (!descriptorSets.empty())
				{
					uint32_t firstSet = descriptorSets[0].first;
					castl::vector<vk::DescriptorSet> sets;
					sets.push_back(descriptorSets[0].second);

					for (uint32_t i = 1; i <= descriptorSets.size(); ++i)
					{
						bool isContinuation = (i < descriptorSets.size())
							&& (descriptorSets[i].first == descriptorSets[i - 1].first + 1);

						if (!isContinuation)
						{
							targetCmdBuf.bindDescriptorSets(vk::PipelineBindPoint::eCompute,
								dispatchData.pipelineLayout, firstSet,
								static_cast<uint32_t>(sets.size()), sets.data(), 0, nullptr);
#ifdef CA_SHADER_LIFETIME_PROBES
							for (uint32_t s = 0; s < sets.size(); ++s)
								GS_EVENT("descriptor cmd=%llu table=%llu slot=%u", gs_trace::id(static_cast<VkCommandBuffer>(targetCmdBuf)),
									gs_trace::id(static_cast<VkDescriptorSet>(sets[s])), firstSet + s);
#endif
							sets.clear();
							if (i < descriptorSets.size())
							{
								firstSet = descriptorSets[i].first;
								sets.push_back(descriptorSets[i].second);
							}
						}
						else
						{
							sets.push_back(descriptorSets[i].second);
						}
					}
				}
			}

			if (dispatch.x > 0 && dispatch.y > 0 && dispatch.z > 0)
			{
				targetCmdBuf.dispatch(dispatch.x, dispatch.y, dispatch.z);
				GS_EVENT("dispatch cmd=%llu pass=%u x=%u y=%u z=%u", gs_trace::id(static_cast<VkCommandBuffer>(targetCmdBuf)), unsigned(computePassID),
					unsigned(dispatch.x), unsigned(dispatch.y), unsigned(dispatch.z));
			}
		}

		// Only inject memory barrier if compute pass actually writes to UAV/storage resources
		bool hasUAVWrite = false;
		if (computePassID < m_ComputePassRWStates.size())
		{
			auto& rwState = m_ComputePassRWStates[computePassID];
			for (auto& [handle, state] : rwState.imageRWStates)
			{
				if (state.Write()) { hasUAVWrite = true; break; }
			}
			if (!hasUAVWrite)
			{
				for (auto& [handle, state] : rwState.bufferRWStates)
				{
					if (state.Write()) { hasUAVWrite = true; break; }
				}
			}
		}

		if (!computePass.dispatchs.empty() && hasUAVWrite)
		{
			vk::MemoryBarrier memoryBarrier{};
			memoryBarrier.srcAccessMask = vk::AccessFlagBits::eShaderWrite;
			memoryBarrier.dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eTransferRead;

			// F34: dst stage must not include FRAGMENT_SHADER when recorded on the compute
			// command buffer (compute-only queue families don't support graphics stages).
			// COMPUTE_SHADER | TRANSFER is legal on both direct and compute queues.
			targetCmdBuf.pipelineBarrier(
				vk::PipelineStageFlagBits::eComputeShader,
				vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eTransfer,
				vk::DependencyFlags{}, 1, &memoryBarrier, 0, nullptr, 0, nullptr);
#if defined(CA_SHADER_LIFETIME_PROBES)
			TraceBarrier(targetCmdBuf, vk::PipelineStageFlagBits::eComputeShader,
				vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eTransfer, memoryBarrier);
#endif
		}

		if (m_pTiming != nullptr)
		{
			m_pTiming->RecordPassEnd(targetCmdBuf, onComputeCommandBuffer);
		}
	}

	void VulkanGraphExecutor::PrepareExternalTextureTransfers(GPUGraph const& graph)
	{
		auto const device = GetDevice();
		auto& memoryManager = GetApp()->GetMemoryManager();
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		for (auto const& pass : graph.GetDataTransfers())
		{
			m_ImportedTextureOffsets.push_back(m_ImportedTextures.size());
			for (auto const& transfer : pass.m_ExternalTextureTransfers)
			{
				auto const& source = transfer.source;
				if (!source.handle ||
					source.kind != ExternalTextureHandleKind::D3D11TextureNT || !source.width || !source.height ||
					(source.format != ETextureFormat::E_B8G8R8A8_UNORM && source.format != ETextureFormat::E_R8G8B8A8_UNORM))
					throw std::invalid_argument("Invalid external texture source");
				if (!GetApp()->ValidateExternalTextureDescription(source))
					throw std::invalid_argument("External texture description validation failed");

				vk::Image target;
				if (transfer.target.IsValid())
				{
					auto owned = transfer.target.GetExternalManagedTexture();
					auto* texture = dynamic_cast<VulkanTexture*>(owned.get());
					if (!texture || texture->GetApp() != GetApp() || !texture->GetImage() || !texture->GetImageView() ||
						!(texture->GetAccessType() & ETextureAccessTypeFlags(ETextureAccessType::eTransferDst)))
						throw std::invalid_argument("External texture copy requires a local transfer destination");
					auto const& desc = texture->GetDescriptor();
					if (desc != GPUTextureDescriptor::Create(source.width, source.height, source.format))
						throw std::invalid_argument("External texture destination description differs from source");
					target = texture->GetImage();
				}
				auto const& readback = transfer.readback;
				if (readback) readback->ready = false;
				if ((!target && !readback) || (readback && (!readback->width || readback->x >= source.width ||
					readback->y >= source.height || readback->width > source.width - readback->x ||
					readback->bytes.size() != uint64_t{readback->width} * 4)))
					throw std::invalid_argument("Invalid external texture readback region");

				auto const handleType = vk::ExternalMemoryHandleTypeFlagBits::eD3D11Texture;
				auto const format = VulkanTexture::ConvertFormat(source.format);
				vk::PhysicalDeviceExternalImageFormatInfo externalFormat(handleType);
				vk::PhysicalDeviceImageFormatInfo2 formatInfo(format, vk::ImageType::e2D, vk::ImageTiling::eOptimal,
					vk::ImageUsageFlagBits::eTransferSrc, {}, &externalFormat);
				vk::ExternalImageFormatProperties externalProperties{};
				vk::ImageFormatProperties2 formatProperties{};
				formatProperties.pNext = &externalProperties;
				auto const formatResult = GetPhysicalDevice().getImageFormatProperties2(&formatInfo, &formatProperties);
				auto const maxExtent = formatProperties.imageFormatProperties.maxExtent;
				if (formatResult != vk::Result::eSuccess || maxExtent.width < source.width || maxExtent.height < source.height ||
					!(externalProperties.externalMemoryProperties.externalMemoryFeatures & vk::ExternalMemoryFeatureFlagBits::eImportable))
					throw std::invalid_argument("Unsupported external image format or extent");

				ImportedTexture imported;
				vk::ExternalMemoryImageCreateInfo externalImage(handleType);
				vk::Extent3D const extent(source.width, source.height, 1);
				vk::ImageCreateInfo imageInfo({}, vk::ImageType::e2D, format, extent, 1, 1, vk::SampleCountFlagBits::e1,
					vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eTransferSrc, vk::SharingMode::eExclusive);
				imageInfo.pNext = &externalImage;
				imported.image = device.createImageUnique(imageInfo);
				auto const requirements = device.getImageMemoryRequirements(*imported.image);
				auto const handle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(source.handle));
				vk::MemoryWin32HandlePropertiesKHR handleProperties{};
				if (device.getMemoryWin32HandlePropertiesKHR(handleType, handle, &handleProperties) != vk::Result::eSuccess)
					throw std::invalid_argument("Cannot query external texture handle properties");
				auto const memoryTypes = requirements.memoryTypeBits & handleProperties.memoryTypeBits;
				if (!memoryTypes) throw std::invalid_argument("No compatible memory type for external texture");
				vk::MemoryDedicatedAllocateInfo dedicated(*imported.image);
				vk::ImportMemoryWin32HandleInfoKHR importInfo(handleType, handle, nullptr, &dedicated);
				auto const importMemoryType = static_cast<uint32_t>(std::countr_zero(memoryTypes));
				vk::MemoryAllocateInfo allocation(requirements.size, importMemoryType, &importInfo);
				imported.memory = device.allocateMemoryUnique(allocation);
				device.bindImageMemory(*imported.image, *imported.memory, 0);
				imported.importStatistics = memoryManager.TrackExternalImport(importMemoryType, requirements.alignment);
				imported.target = target;
				imported.extent = extent;
				if (readback)
				{
					imported.readback = readback;
					imported.readbackBuffer = device.createBufferUnique(
						vk::BufferCreateInfo({}, readback->bytes.size(), vk::BufferUsageFlagBits::eTransferDst));
					auto const req = device.getBufferMemoryRequirements(*imported.readbackBuffer);
					auto const properties = GetPhysicalDevice().getMemoryProperties();
					auto const flags = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
					uint32_t index = 0;
					for (; index < properties.memoryTypeCount; ++index)
						if ((req.memoryTypeBits & (1u << index)) && (properties.memoryTypes[index].propertyFlags & flags) == flags)
							break;
					if (index == properties.memoryTypeCount)
						throw std::runtime_error("No coherent readback memory for external texture");
					imported.readbackMemory = device.allocateMemoryUnique(vk::MemoryAllocateInfo(req.size, index));
					imported.readbackStatistics = memoryManager.TrackDirectReadback(index, readback->bytes.size(),
						static_cast<VkMemoryRequirements>(req));
					device.bindBufferMemory(*imported.readbackBuffer, *imported.readbackMemory, 0);
				}
				m_ImportedTextures.push_back(std::move(imported));
			}
		}
		m_ImportedTextureOffsets.push_back(m_ImportedTextures.size());
	}

	void VulkanGraphExecutor::RecordExternalTextureTransfers(vk::CommandBuffer commands, uint32_t passIndex)
	{
		for (auto i = m_ImportedTextureOffsets[passIndex]; i < m_ImportedTextureOffsets[passIndex + 1]; ++i)
		{
			auto const& imported = m_ImportedTextures[i];
			auto const& readback = imported.readback;
			vk::ImageMemoryBarrier acquire({}, vk::AccessFlagBits::eTransferRead, vk::ImageLayout::eGeneral,
				vk::ImageLayout::eTransferSrcOptimal, VK_QUEUE_FAMILY_EXTERNAL,
				static_cast<uint32_t>(m_GraphicsQueueFamily), *imported.image,
				vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));
			commands.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer,
				{}, {}, {}, acquire);

			vk::ImageSubresourceLayers const layers(vk::ImageAspectFlagBits::eColor, 0, 0, 1);
			if (imported.target)
			{
				vk::ImageCopy region(layers, {}, layers, {}, imported.extent);
				commands.copyImage(*imported.image, acquire.newLayout, imported.target, vk::ImageLayout::eTransferDstOptimal, region);
			}
			if (readback)
			{
				vk::BufferImageCopy region(0, 0, 0, layers,
					vk::Offset3D(static_cast<int32_t>(readback->x), static_cast<int32_t>(readback->y), 0),
					vk::Extent3D(readback->width, 1, 1));
				commands.copyImageToBuffer(*imported.image, acquire.newLayout, *imported.readbackBuffer, region);
				vk::MemoryBarrier host(vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eHostRead);
				commands.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost, {}, host, {}, {});
			}

			auto release = acquire;
			release.srcAccessMask = vk::AccessFlagBits::eTransferRead;
			release.dstAccessMask = {};
			release.oldLayout = acquire.newLayout;
			release.newLayout = acquire.oldLayout;
			std::swap(release.srcQueueFamilyIndex, release.dstQueueFamilyIndex);
			commands.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eBottomOfPipe,
				{}, {}, {}, release);
		}
	}

	void VulkanGraphExecutor::FinishExternalTextureReadbacks()
	{
		auto const device = GetDevice();
		for (auto const& imported : m_ImportedTextures)
		{
			if (!imported.readback) continue;
			auto& bytes = imported.readback->bytes;
			auto const* mapped = device.mapMemory(*imported.readbackMemory, 0, bytes.size());
			std::memcpy(bytes.data(), mapped, bytes.size());
			device.unmapMemory(*imported.readbackMemory);
		}
		for (auto const& imported : m_ImportedTextures)
			if (imported.readback) imported.readback->ready = true;
	}

	bool VulkanGraphExecutor::PrepareBufferUploads(GPUGraph const& graph)
	{
		graph_probe::Span recording(CA_GRAPH_STAGE("recordBufferUploads"));
		auto& staging = m_CurrentFrameContext->GetResourceManager().GetStagingMemoryManager();
		auto const& holder = graph.GetUploadDataHolder();
		m_BufferUploads.resize(graph.GetDataTransfers().size());
		auto fail = [&](BufferHandle const& target, char const* reason)
		{
			CA_LOG_ERR("Vulkan buffer upload to {}: {}", target.GetName(), reason);
			m_Submission.Fail(GraphError::Recording);
			return false;
		};
		for (size_t pass = 0; pass < m_BufferUploads.size(); ++pass)
		{
			for (auto const& [handle, data] : graph.GetDataTransfers()[pass].m_BufferDataUploads)
			{
				auto const target = m_LocalResourceManager.GetBuffer(handle);
				auto const width = m_LocalResourceManager.GetBufferSize(handle);
				if (!target || !data.dataSize || data.dstOffset > width ||
					data.dataSize > width - data.dstOffset || data.dataSize > SIZE_MAX)
					return fail(handle, "missing buffer or invalid destination range");

				void const* source = data.storage.get();
				if (!source && data.copied)
				{
					if (data.dataIndex > holder.m_Data.size() ||
						data.dataSize > holder.m_Data.size() - data.dataIndex)
						return fail(handle, "invalid graph upload data range");
					source = holder.GetPtr(data.dataIndex);
				}
				else if (!source)
					source = data.pData;
				if (!source) return fail(handle, "missing source data");

				VulkanLinearMemoryManager::StagingAllocation allocation;
				try { allocation = staging.AllocUploadStagingBuffer(data.dataSize, 1); }
				catch (std::bad_alloc const&) { return fail(handle, "could not allocate staging memory"); }
				if (!allocation.buffer || !allocation.mappedPtr || allocation.size < data.dataSize)
					return fail(handle, "could not allocate mapped staging memory");

				memcpy(allocation.mappedPtr, source, static_cast<size_t>(data.dataSize));
				if (!staging.Flush(allocation)) return fail(handle, "could not flush mapped buffer data");
				m_BufferUploads[pass].push_back({allocation.buffer, target,
					vk::BufferCopy{allocation.offset, data.dstOffset, data.dataSize}});
			}
		}
		return true;
	}

	// Reserve and fill all image sources before acquiring a swapchain image.
	// A failed allocation must not leave a valid buffer copy looking like a
	// successful mixed transfer. Backbuffer destinations are resolved later.
	bool VulkanGraphExecutor::PrepareImageUploads(GPUGraph const& graph)
	{
		auto const& transfers = graph.GetDataTransfers();
		auto const& holder = graph.GetUploadDataHolder();
		auto& staging = m_CurrentFrameContext->GetResourceManager().GetStagingMemoryManager();
		auto fail = [&](char const* reason) {
			CA_LOG_ERR("Vulkan image upload: {}", reason);
			m_Submission.Fail(GraphError::Recording);
			return false;
		};
		try
		{
			for (size_t pass = 0; pass < transfers.size(); ++pass)
			{
				auto const& images = transfers[pass].m_ImageDataUploads;
				if (images.empty()) continue;
				if (m_ImageUploads.empty()) m_ImageUploads.resize(transfers.size());
				auto& sources = m_ImageUploads[pass];
				sources.reserve(images.size());
				for (auto const& [handle, data] : images)
				{
					if (handle.GetType() == ImageHandle::ImageType::Backbuffer)
					{
						auto const& present = graph.GetFinalizePass().m_PresentBackBuffers;
						if (std::find(present.begin(), present.end(), handle) == present.end())
							return fail("backbuffer upload requires presentation in the same graph");
						auto* window = handle.GetWindowPtr<VulkanWindowHandle>();
						if (!window->SupportsBackbufferUpload())
							return fail("swapchain image does not support this color upload");
					}
					else if (!m_LocalResourceManager.GetTexture(handle)) return fail("missing destination");
					auto const desc = GetDescriptor(graph, handle);
					auto const texel = GetImageByteSize(1, 1, desc.format);
					auto const depth = desc.textureType == ETextureType::e3D ? desc.layers : 1u;
					auto const pixels = uint64_t(desc.width) * desc.height;
					if (!texel || !pixels || !depth || FormatHasDepth(desc.format) || desc.samples != EMultiSampleCount::e1 ||
						data.dstOffset || pixels > UINT64_MAX / depth || (pixels * depth) > UINT64_MAX / texel)
						return fail("unsupported color image copy range");
					auto const bytes = pixels * depth * texel;
					if (bytes > SIZE_MAX || data.dataSize < bytes) return fail("short image source");
					void const* source = data.pData;
					if (data.copied)
					{
						if (data.dataIndex > holder.m_Data.size() || data.dataSize > holder.m_Data.size() - data.dataIndex)
							return fail("invalid graph source range");
						source = holder.GetPtr(data.dataIndex);
					}
					if (!source) return fail("missing source data");
					auto const allocation = staging.AllocUploadStagingBuffer(bytes, texel);
					if (!allocation.buffer || !allocation.mappedPtr || allocation.size < bytes)
						return fail("could not allocate mapped staging memory");
					memcpy(allocation.mappedPtr, source, static_cast<size_t>(bytes));
					if (!staging.Flush(allocation)) return fail("could not flush mapped image data");
					vk::BufferImageCopy region{};
					region.bufferOffset = allocation.offset;
					region.imageSubresource = vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, 0, 0, 1);
					region.imageExtent = vk::Extent3D(desc.width, desc.height, depth);
					sources.push_back({allocation.buffer, region, bytes, desc.format});
				}
			}
		}
		catch (std::bad_alloc const&) { return fail("could not prepare staging memory"); }
		return true;
	}

	void VulkanGraphExecutor::RecordTransferPass(VulkanGPUExecutionBatch& batch,
		uint32_t transferPassID, GPUGraph const& graph)
	{
		auto& transferPass = graph.GetDataTransfers()[transferPassID];
		auto cmdBuf = batch.directCommandBuffer;
		if (!transferPass.m_ExternalTextureTransfers.empty())
			RecordExternalTextureTransfers(cmdBuf, transferPassID);
		auto device = GetDevice();
		PassLabel label(device, cmdBuf, [] { return castl::string("transfer"); });
		for (auto const& upload : m_BufferUploads[transferPassID])
		{
			cmdBuf.copyBuffer(upload.source, upload.target, 1, &upload.region);
			GS_EVENT("copy cmd=%llu src=%llu dst=%llu srcoffset=%llu dstoffset=%llu size=%llu",
				gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)), gs_trace::id(static_cast<VkBuffer>(upload.source)),
				gs_trace::id(static_cast<VkBuffer>(upload.target)), gs_trace::id(upload.region.srcOffset),
				gs_trace::id(upload.region.dstOffset), gs_trace::id(upload.region.size));

			vk::BufferMemoryBarrier barrier{};
			barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
			barrier.dstAccessMask = vk::AccessFlagBits::eVertexAttributeRead |
				vk::AccessFlagBits::eIndexRead | vk::AccessFlagBits::eShaderRead;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.buffer = upload.target;
			barrier.offset = upload.region.dstOffset;
			barrier.size = upload.region.size;

			// F38: dstAccessMask includes eShaderRead — cover ALL stages that perform it
			// (VERTEX_SHADER / COMPUTE_SHADER read uniforms & buffers too, not just
			// VERTEX_INPUT attribute fetch and FRAGMENT_SHADER).
			cmdBuf.pipelineBarrier(
				vk::PipelineStageFlagBits::eTransfer,
				vk::PipelineStageFlagBits::eVertexInput | vk::PipelineStageFlagBits::eVertexShader
					| vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader,
				vk::DependencyFlags{}, 0, nullptr, 1, &barrier, 0, nullptr);
#if defined(CA_SHADER_LIFETIME_PROBES)
			TraceBarrier(cmdBuf, vk::PipelineStageFlagBits::eTransfer,
				vk::PipelineStageFlagBits::eVertexInput | vk::PipelineStageFlagBits::eVertexShader
					| vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader, barrier);
#endif
		}

		// The graph collector owns the transition into transfer-destination layout and the
		// transition to the next consumer. Only repeated writes inside this pass need ordering here.
		std::unordered_set<VkImage> written;
		bool const checkWrites = transferPass.m_ImageDataUploads.size() > 1 || !transferPass.m_ExternalTextureTransfers.empty();
		if (checkWrites)
			for (auto const& external : transferPass.m_ExternalTextureTransfers)
				if (external.target.IsValid())
					written.insert(static_cast<VkImage>(m_LocalResourceManager.GetTexture(external.target)));
		for (size_t i = 0; i < transferPass.m_ImageDataUploads.size(); ++i)
		{
			auto const target = m_LocalResourceManager.GetTexture(transferPass.m_ImageDataUploads[i].first);
			if (!target)
			{
				m_Submission.Fail(GraphError::Recording);
				m_SubmitFailed = true;
				return;
			}
			auto const& upload = m_ImageUploads[transferPassID][i];
			if (checkWrites && !written.insert(static_cast<VkImage>(target)).second)
			{
				auto const transfer = vk::PipelineStageFlagBits::eTransfer;
				vk::ImageMemoryBarrier barrier(vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eTransferWrite,
					vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferDstOptimal,
					VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, target,
					vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1));
				cmdBuf.pipelineBarrier(transfer, transfer, {}, {}, {}, barrier);
#if defined(CA_SHADER_LIFETIME_PROBES)
				TraceBarrier(cmdBuf, transfer, transfer, barrier);
#endif
			}
			cmdBuf.copyBufferToImage(upload.source, target, vk::ImageLayout::eTransferDstOptimal, 1, &upload.region);
			GS_EVENT("copyimage cmd=%llu src=%llu dst=%llu srcoffset=%llu width=%u height=%u size=%llu format=%u",
				gs_trace::id(static_cast<VkCommandBuffer>(cmdBuf)), gs_trace::id(static_cast<VkBuffer>(upload.source)),
				gs_trace::id(static_cast<VkImage>(target)), gs_trace::id(upload.region.bufferOffset),
				upload.region.imageExtent.width, upload.region.imageExtent.height, upload.bytes, unsigned(upload.format));
		}
	}

	void VulkanGraphExecutor::SubmitBatches(GPUGraph const& graph, castl::vector<vk::CommandBuffer> const& combined)
	{
		graph_probe::Span submit(CA_GRAPH_STAGE("submit"));
		m_SubmittedShaders.Prepare(graph);
		auto device = GetDevice();
		auto const& queueContext = GetApp()->GetQueueContext();
		auto graphicsQueue = device.getQueue(queueContext.GetGraphicsQueueFamily(), 0);
		auto& resourceManager = m_CurrentFrameContext->GetResourceManager();

		// Task 10.2: Extract window semaphore sync logic to lambda
		// Pre-compute first batch that touches swapchain images (for acquire semaphore wait)
		int firstSwapchainBatch = -1;
		for (size_t idx = 0; idx < m_ExecutionBatches.size() && firstSwapchainBatch < 0; ++idx)
		{
			for (auto const& pair : m_ExecutionBatches[idx].batchRWStates.imageRWStates)
			{
				if (pair.first.GetType() == ImageHandle::ImageType::Backbuffer)
				{
					firstSwapchainBatch = static_cast<int>(idx);
					break;
				}
			}
		}

		// Acquire semaphore wait: only on the first batch that touches swapchain images
		// Iterate over windows (not all sync entries) — only window-indexed acquire
		// semaphores were signaled by AcquireNextImage; pushing unsignaled ones would hang.
		auto addAcquireWait = [&](int batchIdx,
			castl::vector<vk::Semaphore>& outWaitSems,
			castl::vector<vk::PipelineStageFlags>& outWaitStages)
		{
			if (batchIdx != firstSwapchainBatch) return;
			auto const& finalizePass = graph.GetFinalizePass();
			for (size_t w = 0; w < finalizePass.m_PresentBackBuffers.size(); ++w)
			{
				VulkanWindowHandle* pWindow = finalizePass.m_PresentBackBuffers[w].GetWindowPtr<VulkanWindowHandle>();
				// F3a/F36b: skip windows that never acquired this frame — null / invalid
				// windows and acquire-failed windows all have an UNSIGNALED acquire
				// semaphore; waiting on it would hang the GPU.
				if (!pWindow || !pWindow->IsValid() || pWindow->IsAcquireFailed()) continue;
				outWaitSems.push_back(m_CurrentFrameContext->GetAcquireSync(static_cast<uint32_t>(w)));
				// The swapchain layout transition can precede color output,
				// including on the mixed-queue and single-batch paths.
				outWaitStages.push_back(vk::PipelineStageFlagBits::eAllCommands);
			}
		};

		// Signal present on the submission containing the finalize pass.
		// D3: index by (window position, ACQUIRED image index) — the present
		// semaphore must be per swapchain image (VUID-00067); the acquire side
		// remains window-position indexed.
		auto addPresentSignal = [&](bool hasFinalizePass,
			castl::vector<vk::Semaphore>& outSignalSems)
		{
			if (!hasFinalizePass) return;
			auto const& finalizePass = graph.GetFinalizePass();
			for (size_t w = 0; w < finalizePass.m_PresentBackBuffers.size(); ++w)
			{
				VulkanWindowHandle* pWindow = finalizePass.m_PresentBackBuffers[w].GetWindowPtr<VulkanWindowHandle>();
				// R3-1: mirror addAcquireWait's guard — a window whose acquire failed (or
				// that is invalid) gets NO present from PresentWindows this frame, so its
				// present semaphore must NOT be signaled here either: the binary semaphore
				// would stay signaled across frames and re-signaling it next frame violates
				// VUID-vkQueueSubmit-pSignalSemaphores-00067 (must be unsignaled at signal).
				if (!pWindow || !pWindow->IsValid() || pWindow->IsAcquireFailed()) continue;
				outSignalSems.push_back(pWindow->GetPresentSemaphore());
			}
		};

		auto wireSubmitSync = [&](vk::SubmitInfo& submitInfo,
			castl::vector<vk::Semaphore>& waitSems,
			castl::vector<vk::Semaphore>& signalSems,
			castl::vector<vk::PipelineStageFlags>& waitStages)
		{
			submitInfo.waitSemaphoreCount = static_cast<uint32_t>(waitSems.size());
			submitInfo.pWaitSemaphores = waitSems.empty() ? nullptr : waitSems.data();
			submitInfo.pWaitDstStageMask = waitStages.empty() ? nullptr : waitStages.data();
			submitInfo.signalSemaphoreCount = static_cast<uint32_t>(signalSems.size());
			submitInfo.pSignalSemaphores = signalSems.empty() ? nullptr : signalSems.data();
		};

		uint64_t admittedWaits[2]{};
		auto submitQueue = [&](vk::Queue queue, EGPUQueueType type, vk::SubmitInfo const& info,
			vk::Fence fence, GPUCompletionSet const& waits, GPUCompletionSet& point)
		{
			try
			{
				graph_probe::Span dispatch(CA_GRAPH_STAGE("dispatch"));
				auto const producer = type == EGPUQueueType::eDirect ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
				auto& admitted = admittedWaits[type == EGPUQueueType::eDirect ? 0 : 1];
				auto const required = waits.Value(producer);
				GPUCompletionSet newWait;
				// vkQueueSubmit's all-commands wait also covers later submissions
				// on this queue, so a covered point needs no second wait.
				if (required > admitted)
				{
					newWait.owner = waits.owner;
					newWait.generation = waits.generation;
					newWait.Add({producer, required});
				}
				auto const signal = GetApp()->SubmitGraphBatch(queue, type, info,
					m_Submission.deferred ? vk::Fence{} : fence, newWait);
				m_Quarantine = true;
				admitted = std::max(admitted, required);
				m_Submission.Submitted(type);
				m_Submission.Signaled(type);
				m_Submission.points.Add(signal);
				point.owner = m_Submission.points.owner;
				point.generation = m_Submission.points.generation;
				point.Add(signal);
				return true;
			}
			catch (vk::DeviceLostError const&)
			{
				m_Submission.Fail(GraphError::DeviceLost);
			}
			catch (vk::SystemError const& error)
			{
				CA_LOG_ERR("VulkanGraphExecutor: queue submit failed: {}", error.what());
				m_Submission.Fail(GraphError::Submit);
			}
			catch (std::exception const& error)
			{
				CA_LOG_ERR("VulkanGraphExecutor: timeline admission failed: {}", error.what());
				m_Submission.Fail(GraphError::Submit);
			}
			m_SubmitFailed = true;
			return false;
		};

		auto complete = [&](EGPUQueueType type, vk::Fence fence)
		{
			if (m_Submission.deferred) return;
#ifndef NDEBUG
			if (m_FailGraphWait)
			{
				m_FailGraphWait = false;
				m_Submission.Fail(GraphError::Wait);
				m_SubmitFailed = true;
				m_Quarantine = true;
				return;
			}
#endif
			bool fenceCompleted = false;
			try
			{
				graph_probe::Span wait(CA_GRAPH_STAGE("batchWait"));
				auto const result = device.waitForFences(fence, VK_TRUE, 5000000000ULL);
				GS_EVENT("wait q=%u fence=%llu gen=%llu value=0 ok=%u kind=2 cpu=1",
					unsigned(type), gs_trace::id(static_cast<VkFence>(fence)), gs_trace::id(m_Submission.points.generation),
					unsigned(result == vk::Result::eSuccess));
				if (result == vk::Result::eSuccess)
				{
					m_Submission.Completed(type);
					fenceCompleted = true;
					device.resetFences(fence);
					return;
				}
				m_Submission.Fail(result == vk::Result::eTimeout ? GraphError::Timeout : GraphError::Wait);
			}
			catch (vk::DeviceLostError const&)
			{
				m_Submission.Fail(GraphError::DeviceLost);
			}
			catch (vk::SystemError const& error)
			{
				CA_LOG_ERR("VulkanGraphExecutor: fence handling failed: {}", error.what());
				m_Submission.Fail(fenceCompleted ? GraphError::Signal : GraphError::Wait);
			}
			m_SubmitFailed = true;
			m_Quarantine = true;
		};

		auto queueFence = [&](EGPUQueueType type)
		{
			return type == EGPUQueueType::eDirect ? resourceManager.GetDirectFence() : resourceManager.GetComputeFence();
		};
		auto opposite = [](EGPUQueueType type)
		{
			return type == EGPUQueueType::eDirect ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
		};
		auto queueHandle = [&](EGPUQueueType type)
		{
			return type == EGPUQueueType::eDirect ? graphicsQueue : device.getQueue(m_ComputeQueueFamily, 0);
		};
		auto prepareWaits = [&](VulkanBatchQueuePlan const& plan, EGPUQueueType type, GPUCompletionSet& waits)
		{
			GPUCompletionSet releaseWaits;
			for (auto const& use : plan.externalUses)
			{
				auto& resource = m_ExternalAccesses[use.resource];
				auto& target = use.needsOwnershipRelease ? releaseWaits : waits;
				target.Merge(resource.pending.Dependencies(use.writeOrTransition));
			}

			if (!plan.ownershipImages.empty() || !plan.ownershipBuffers.empty())
			{
				// Submit the old owner's release just before the batch that will
				// acquire it. Only this batch waits for its signal.
				auto const source = opposite(type);
				auto& commands = resourceManager.GetCommandListManager();
				auto command = source == EGPUQueueType::eDirect ? commands.GraphicsCommand() : commands.ComputeCommand();
				commands.BeginCommandBuffer(command);
				command.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eBottomOfPipe,
					{}, {}, plan.ownershipBuffers, plan.ownershipImages);
#if defined(CA_SHADER_LIFETIME_PROBES)
				if (gs_trace::enabled())
				{
					for (auto const& barrier : plan.ownershipBuffers)
						TraceBarrier(command, vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eBottomOfPipe, barrier);
					for (auto const& barrier : plan.ownershipImages)
						TraceBarrier(command, vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eBottomOfPipe, barrier);
				}
#endif
				commands.EndCommandBuffer(command);
				vk::SubmitInfo release{};
				release.commandBufferCount = 1;
				release.pCommandBuffers = &command;
				GPUCompletionSet releasePoint;
				if (!submitQueue(queueHandle(source), source, release, queueFence(source), releaseWaits, releasePoint))
					return false;
#ifndef NDEBUG
				if (failGraphHandoff)
				{
					failGraphHandoff = false;
					m_Submission.Fail(GraphError::Submit);
					m_SubmitFailed = true;
					return false;
				}
#endif
				waits.Merge(releasePoint);
				complete(source, queueFence(source));
				if (m_SubmitFailed) return false;
			}

			if (plan.otherQueuePredecessor != UINT32_MAX)
			{
				// A pass dependency names a real source batch. An alias boundary
				// can name a batch with no source-queue work, so use its latest
				// available source-queue prefix in that case.
				auto const source = opposite(type);
				for (auto i = plan.otherQueuePredecessor + 1; i != 0; --i)
				{
					auto const& point = m_ExecutionBatches[i - 1].Plan(source).point;
					if (point.Empty()) continue;
					waits.Merge(point);
					break;
				}
			}
			return true;
		};
		auto recordUses = [&](VulkanBatchQueuePlan const& plan, GPUCompletionSet const& point)
		{
			for (auto const& use : plan.externalUses)
			{
				auto& resource = m_ExternalAccesses[use.resource];
				resource.pending.Publish(use.writeOrTransition, point);
				resource.uses.Merge(point);
			}
		};
		auto configureWindowSync = [&](vk::SubmitInfo& info, int batchIndex, bool finalize,
			castl::vector<vk::Semaphore>& waits, castl::vector<vk::Semaphore>& signals,
			castl::vector<vk::PipelineStageFlags>& stages)
		{
			addAcquireWait(batchIndex, waits, stages);
			addPresentSignal(finalize, signals);
			wireSubmitSync(info, waits, signals, stages);
		};

		if (!combined.empty())
		{
			// All recorded graphics batches share this one submission signal.
			GPUCompletionSet dependencies, point;
			bool finalize = false;
			for (auto const& batch : m_ExecutionBatches)
			{
				if (!prepareWaits(batch.directPlan, EGPUQueueType::eDirect, dependencies))
					return;
				finalize |= batch.hasFinalizePass;
			}
			castl::vector<vk::Semaphore> waits, signals;
			castl::vector<vk::PipelineStageFlags> stages;
			vk::SubmitInfo info{};
			info.commandBufferCount = static_cast<uint32_t>(combined.size());
			info.pCommandBuffers = combined.data();
			configureWindowSync(info, firstSwapchainBatch, finalize, waits, signals, stages);

			auto const fence = resourceManager.GetDirectFence();
			if (submitQueue(graphicsQueue, EGPUQueueType::eDirect, info, fence, dependencies, point))
			{
				for (auto const& batch : m_ExecutionBatches)
				{
					m_SubmittedShaders.Accept(graph, batch, false, false);
					recordUses(batch.directPlan, point);
				}
				complete(EGPUQueueType::eDirect, fence);
			}
			return;
		}

		for (size_t i = 0; i < m_ExecutionBatches.size(); ++i)
		{
			auto& batch = m_ExecutionBatches[i];
			auto submitBatch = [&](EGPUQueueType type, vk::CommandBuffer command)
			{
				if (!command || m_SubmitFailed) return;
				auto& plan = batch.Plan(type);
				GPUCompletionSet dependencies;
				if (plan.waitsForDirectUpload)
					dependencies.Merge(batch.directPlan.point);
				if (!prepareWaits(plan, type, dependencies))
					return;

				vk::SubmitInfo info{};
				info.commandBufferCount = 1;
				info.pCommandBuffers = &command;
				castl::vector<vk::Semaphore> waits, signals;
				castl::vector<vk::PipelineStageFlags> stages;
				if (type == EGPUQueueType::eDirect)
					configureWindowSync(info, static_cast<int>(i), batch.hasFinalizePass, waits, signals, stages);
				auto const fence = queueFence(type);
				if (!submitQueue(queueHandle(type), type, info, fence, dependencies, plan.point))
					return;
				auto accepted = m_SubmittedShaders.Accept(graph, batch, type == EGPUQueueType::eCompute,
					static_cast<bool>(batch.computeCommandBuffer));
				recordUses(plan, plan.point);
#ifdef CA_SHADER_LIFETIME_PROBES
				if (accepted && std::exchange(failAfterShaderSubmission, false))
				{
					m_Submission.Fail(GraphError::Submit);
					m_SubmitFailed = true;
					m_Quarantine = true;
					return;
				}
#else
				(void)accepted;
#endif
				// Synchronous submissions may need this fence for the next
				// ownership release in the same batch.
				complete(type, fence);
			};

			// The upload for a uniform buffer shared by both queues is
			// recorded on graphics. Its same-batch compute consumer is the
			// only reason to submit graphics ahead of compute in this batch.
			if (batch.computePlan.waitsForDirectUpload)
			{
				submitBatch(EGPUQueueType::eDirect, batch.directCommandBuffer);
				submitBatch(EGPUQueueType::eCompute, batch.computeCommandBuffer);
			}
			else
			{
				submitBatch(EGPUQueueType::eCompute, batch.computeCommandBuffer);
				submitBatch(EGPUQueueType::eDirect, batch.directCommandBuffer);
			}
			if (m_SubmitFailed) return;
		}
	}

		void VulkanGraphExecutor::ApplyExternalResourceStates()
	{
		GS_EVENT("apply_states");
		for (auto& pair : m_ImageLifetimes)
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
					auto texturePtr = image.GetTexturePtr<VulkanTexture>();
					texturePtr->SetResourceState(lastState.state);
					break;
				}
				case ImageHandle::ImageType::Backbuffer:
				{
					auto pWindow = image.GetWindowPtr<VulkanWindowHandle>();
					pWindow->ApplyCurrentBackBufferResourceState(lastState.state);
					break;
				}
				}
			}
		}

		for (auto& pair : m_BufferLifetimes)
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
					auto bufPtr = buffer.GetBufferPtr<VulkanBuffer>();
					bufPtr->SetResourceState(lastState.state);
					break;
				}
				}
			}
		}
	}

	void VulkanGraphExecutor::PresentWindows(GPUGraph const& graph)
	{
		auto device = GetDevice();
		auto const& queueContext = GetApp()->GetQueueContext();
		for (auto& backBufferImage : graph.GetFinalizePass().m_PresentBackBuffers)
		{
			auto* window = backBufferImage.GetWindowPtr<VulkanWindowHandle>();
			int const presentFamily = queueContext.FindPresentQueueFamily(window->GetSurface());
			if (presentFamily < 0)
			{
				m_Submission.Fail(GraphError::Present);
				m_SubmitFailed = true;
				return;
			}

			GetApp()->CaptureRequestedBackbuffer(window);
			++m_Submission.presentAttempts;
			auto const presented = window->Present(device.getQueue(presentFamily, 0), window->GetPresentSemaphore());
			if (presented == vk::Result::eSuccess || presented == vk::Result::eSuboptimalKHR)
				++m_Submission.presentSuccesses;
			else if (presented == vk::Result::eErrorDeviceLost)
			{
				m_Submission.Fail(GraphError::DeviceLost);
				return;
			}
			else
				m_Submission.Fail(GraphError::Present);
		}
	}

	// Task 3.6: Reset() now only clears frame-level temporary data.
	// m_Fences, m_Semaphores, m_DescriptorPool, m_PendingStagingBuffers REMOVED.
	void VulkanGraphExecutor::Reset()
	{
		ReleaseRecordedFramebuffers();
		m_LocalResourceManager.ReleaseAllResources();
		m_RasterPassRWStates.clear();
		m_ComputePassRWStates.clear();
		m_TransferPassRWStates.clear();
		m_ExecutionBatches.clear();
		m_ImageLifetimes.clear();
		m_BufferLifetimes.clear();
		m_CBufferLifetimes.clear();
		m_ConstantOrder.clear();
		m_ConstantBufferManager.Clear();
		m_RasterPassGPUData.clear();
		m_ComputePassGPUData.clear();
		m_ShaderResourceInstances.clear();
		m_CurrentGraph.reset();
	}

	// ===================== vulkan-gpu-queries 任务 3.1：Vulkan 逐 pass 计时 =====================
	// 实现放在这个已有 .cpp 里（不新增 .cpp）：新增源文件只有重新 configure 才会进 CMake 的
	// `file(GLOB_RECURSE ...)`，而本机当前连不上依赖的远端、无法重新 configure。理由同
	// `CRenderBackend.h` 里那段注释。

	VulkanGPUTiming::~VulkanGPUTiming()
	{
		ReleasePools();
	}

	VulkanGPUTiming::PoolState* VulkanGPUTiming::GetPool(bool computeCommandBuffer)
	{
		return computeCommandBuffer ? &m_ComputePool : &m_DirectPool;
	}

	VulkanGPUTiming::PoolState const* VulkanGPUTiming::GetPool(bool computeCommandBuffer) const
	{
		return computeCommandBuffer ? &m_ComputePool : &m_DirectPool;
	}

	void VulkanGPUTiming::ReleasePools()
	{
		RenderBackend_Vulkan* pApp = GetApp();
		for (PoolState* pPool : { &m_DirectPool, &m_ComputePool })
		{
			if (pApp != nullptr)
			{
				try
				{
					if (pPool->queryPool)
					{
						pApp->GetVulkanDevice().destroyQueryPool(pPool->queryPool);
					}
				}
				catch (vk::SystemError const& e)
				{
					CA_LOG_ERR("VulkanGPUTiming: 销毁查询池失败：{}", e.what());
				}
				if (pPool->readbackBuffer && pPool->readbackAllocation != VK_NULL_HANDLE)
				{
					pApp->GetMemoryManager().FreeBuffer(pPool->readbackBuffer, pPool->readbackAllocation);
				}
			}
			pPool->queryPool = vk::QueryPool{};
			pPool->readbackBuffer = vk::Buffer{};
			pPool->readbackAllocation = VK_NULL_HANDLE;
			pPool->pMapped = nullptr;
		}
	}

	bool VulkanGPUTiming::InitPool(RenderBackend_Vulkan* pBackend, PoolState& pool, uint32_t passCount, int queueFamily)
	{
		if (passCount == 0)
		{
			return true; // 未使用的命令缓冲区不创建任何资源（design D4）
		}

		auto const queueFamilies = pBackend->GetVulkanPhysicalDevice().getQueueFamilyProperties();
		if (queueFamily < 0 || queueFamily >= static_cast<int>(queueFamilies.size()))
		{
			CA_LOG_ERR("VulkanGPUTiming: 队列族 {} 不存在，无法创建计时查询", queueFamily);
			return false;
		}
		uint32_t const validBits = queueFamilies[queueFamily].timestampValidBits;
		if (validBits == 0)
		{
			CA_LOG_ERR("当前后端不支持计时：队列族 {} 的 timestampValidBits 为 0", queueFamily);
			return false;
		}
		pool.timestampValidBits = validBits;
		pool.slotCount = passCount * 2; // 每条 pass 一对 begin/end

		auto device = pBackend->GetVulkanDevice();
		vk::QueryPoolCreateInfo queryInfo{};
		queryInfo.queryType = vk::QueryType::eTimestamp;
		queryInfo.queryCount = pool.slotCount;
		try
		{
			pool.queryPool = device.createQueryPool(queryInfo);
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("VulkanGPUTiming: 创建时间戳查询池失败：{}", e.what());
			return false;
		}
		if (!pool.queryPool)
		{
			CA_LOG_ERR("VulkanGPUTiming: 创建时间戳查询池返回空句柄");
			return false;
		}

		// 宿主可见的回读缓冲：必须带 TRANSFER_DST（design D10），64 位结果按 8 字节对齐。
		vk::BufferCreateInfo bufferInfo{};
		bufferInfo.size = static_cast<vk::DeviceSize>(pool.slotCount) * sizeof(uint64_t);
		bufferInfo.usage = vk::BufferUsageFlagBits::eTransferDst;
		bufferInfo.sharingMode = vk::SharingMode::eExclusive;

		VmaAllocationCreateInfo allocInfo{};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
		allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
		VmaAllocationInfo allocResult{};
		pool.readbackAllocation = pBackend->GetMemoryManager().AllocateBuffer(
			bufferInfo, allocInfo, pool.readbackBuffer, &allocResult, nullptr, gpu_memory::Purpose::Readback);
		if (!pool.readbackBuffer || pool.readbackAllocation == VK_NULL_HANDLE)
		{
			CA_LOG_ERR("VulkanGPUTiming: 创建计时回读缓冲失败");
			return false;
		}
		pool.pMapped = allocResult.pMappedData;
		if (pool.pMapped == nullptr)
		{
			pool.pMapped = pBackend->GetMemoryManager().MapMemory(pool.readbackAllocation);
		}
		if (pool.pMapped == nullptr)
		{
			CA_LOG_ERR("VulkanGPUTiming: 映射计时回读缓冲失败（宿主不可见？）");
			return false;
		}
		pool.ticks.resize(pool.slotCount, 0);
		return true;
	}

	std::unique_ptr<VulkanGPUTiming> VulkanGPUTiming::Create(
		RenderBackend_Vulkan* pBackend,
		GPUGraph const& graph,
		uint64_t submissionID)
	{
		graph_probe::Span query(CA_GRAPH_STAGE("gpuQuery"));
		if (pBackend == nullptr)
		{
			CA_LOG_ERR("VulkanGPUTiming: 后端为空，无法计时");
			return nullptr;
		}

		auto const& queueContext = pBackend->GetQueueContext();
		int const graphicsFamily = queueContext.GetGraphicsQueueFamily();
		int const computeFamily = queueContext.GetComputeQueueFamily();

		// 按命令缓冲区统计 pass 数：渲染 pass 走 direct；显式异步计算 pass 走 compute 命令缓冲区；
		// 未请求异步的计算 pass 走 direct（与 VulkanGraphExecutor::RecordComputePass 的路由一致）。
		uint32_t directPassCount = static_cast<uint32_t>(graph.GetRenderPasses().size());
		uint32_t computePassCount = 0;
		for (auto const& pass : graph.GetComputePasses())
		{
			if (pass.asyncCompute)
			{
				++computePassCount;
			}
			else
			{
				++directPassCount;
			}
		}
		if (directPassCount == 0 && computePassCount == 0)
		{
			CA_LOG_ERR("VulkanGPUTiming: 这张图没有可计时的渲染 / 计算 pass（传输与 finalize pass 不计时）");
			return nullptr;
		}

		float const timestampPeriod = pBackend->GetVulkanPhysicalDevice().getProperties().limits.timestampPeriod;
		if (!(timestampPeriod > 0.0f))
		{
			CA_LOG_ERR("当前后端不支持计时：timestampPeriod = {}（无效）", timestampPeriod);
			return nullptr;
		}

		auto pTiming = std::unique_ptr<VulkanGPUTiming>(new VulkanGPUTiming());
		pBackend->InitSubObj(pTiming.get());
		pTiming->m_SubmissionID = submissionID;
		pTiming->m_TimestampPeriod = timestampPeriod;
		if (!pTiming->InitPool(pBackend, pTiming->m_DirectPool, directPassCount, graphicsFamily))
		{
			return nullptr;
		}
		if (!pTiming->InitPool(pBackend, pTiming->m_ComputePool, computePassCount, computeFamily))
		{
			return nullptr;
		}
		return pTiming;
	}

	uint32_t VulkanGPUTiming::SlotCount(bool computeCommandBuffer) const
	{
		PoolState const* pPool = GetPool(computeCommandBuffer);
		return (pPool != nullptr) ? pPool->nextSlot : 0;
	}

	void VulkanGPUTiming::RecordPassBegin(vk::CommandBuffer cmdBuf, bool computeCommandBuffer,
		EGPUTimedPassType passType, uint32_t passIndex, castl::string const& name,
		EGPUQueueType reportedQueue)
	{
		PoolState* pPool = GetPool(computeCommandBuffer);
		if (cmdBuf == vk::CommandBuffer{} || pPool == nullptr || !pPool->queryPool)
		{
			return;
		}

		if (!pPool->resetRecorded)
		{
			// 写时间戳之前、render pass 外初始化本次查询（design D10）。整池只重置一次：
			// 后续命令缓冲区继续往更高的槽位写，不能再次重置，否则会抹掉前面批次的结果。
			cmdBuf.resetQueryPool(pPool->queryPool, 0, pPool->slotCount);
			pPool->resetRecorded = true;
		}

		if (pPool->nextSlot + 1 >= pPool->slotCount)
		{
			CA_LOG_ERR("VulkanGPUTiming: {} 池的查询槽位超出分配（已用 {} / 共 {}），本条 pass 不计时",
				computeCommandBuffer ? "compute" : "direct", pPool->nextSlot, pPool->slotCount);
			return;
		}

		uint32_t const beginSlot = pPool->nextSlot;
		pPool->nextSlot += 2;
		cmdBuf.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, pPool->queryPool, beginSlot);

		PendingPass pending{};
		pending.passType = passType;
		pending.passIndex = passIndex;
		pending.queue = reportedQueue;
		pending.name = name;
		pending.beginSlot = beginSlot;
		pending.computeCommandBuffer = computeCommandBuffer;
		m_PendingPasses.push_back(pending);
		pPool->openSlot = beginSlot;
	}

	void VulkanGPUTiming::RecordPassEnd(vk::CommandBuffer cmdBuf, bool computeCommandBuffer)
	{
		PoolState* pPool = GetPool(computeCommandBuffer);
		if (cmdBuf == vk::CommandBuffer{} || pPool == nullptr || !pPool->queryPool)
		{
			return;
		}
		if (pPool->openSlot == UINT32_MAX)
		{
			CA_LOG_ERR("VulkanGPUTiming: {} 池的 pass 终点找不到对应起点，跳过（不写脏数据）",
				computeCommandBuffer ? "compute" : "direct");
			return;
		}
		cmdBuf.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, pPool->queryPool, pPool->openSlot + 1);
		pPool->openSlot = UINT32_MAX;
	}

	void VulkanGPUTiming::CopyRecordedRange(vk::CommandBuffer cmdBuf, bool computeCommandBuffer, uint32_t slotBegin)
	{
		PoolState* pPool = GetPool(computeCommandBuffer);
		if (cmdBuf == vk::CommandBuffer{} || pPool == nullptr || !pPool->queryPool || !pPool->readbackBuffer)
		{
			return;
		}
		uint32_t const slotEnd = pPool->nextSlot;
		if (slotEnd <= slotBegin)
		{
			return;
		}
		// 64 位结果 + WAIT_BIT：64 位保证换算拿到完整时间戳，WAIT_BIT 让时间戳写入纳入复制的执行依赖
		// （design D10）。偏移与步长都按 8 字节对齐（slotBegin * sizeof(uint64_t)、stride = 8）。
		cmdBuf.copyQueryPoolResults(pPool->queryPool, slotBegin, slotEnd - slotBegin, pPool->readbackBuffer,
			static_cast<vk::DeviceSize>(slotBegin) * sizeof(uint64_t), sizeof(uint64_t),
			vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait);
	}

	bool VulkanGPUTiming::Finish(RenderBackend_Vulkan* pBackend)
	{
		if (m_Ready)
		{
			return !m_Passes.empty();
		}
		if (pBackend == nullptr)
		{
			return false;
		}

		// 等到 GPU 完成之后才允许 CPU 读（design D10）。SubmitBatches 已等待所提交的队列完成，
		// 这里的 waitIdle 是显式兜底：结果对象不依赖帧上下文的 fence（design D5）。
		try
		{
			pBackend->GetVulkanDevice().waitIdle();
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("VulkanGPUTiming: 等待 GPU 完成失败：{}", e.what());
			m_Passes.clear();
			return false;
		}

		VmaAllocator const allocator = pBackend->GetMemoryManager().GetAllocator();
		for (PoolState* pPool : { &m_DirectPool, &m_ComputePool })
		{
			if (!pPool->queryPool || !pPool->readbackBuffer)
			{
				continue;
			}
			if (pPool->readbackAllocation != VK_NULL_HANDLE && allocator != VK_NULL_HANDLE)
			{
				// 非一致映射内存按既有内存管理方式失效缓存（design D10）。
				vmaInvalidateAllocation(allocator, pPool->readbackAllocation, 0, VK_WHOLE_SIZE);
			}
			if (pPool->pMapped == nullptr)
			{
				CA_LOG_ERR("VulkanGPUTiming: 回读缓冲没有映射指针，无法读取计时结果");
				m_Passes.clear();
				return false;
			}
			pPool->ticks.resize(pPool->slotCount);
			memcpy(pPool->ticks.data(), pPool->pMapped,
				static_cast<size_t>(pPool->slotCount) * sizeof(uint64_t));
		}

		m_Passes.clear();
		m_Passes.reserve(m_PendingPasses.size());
		for (auto const& pending : m_PendingPasses)
		{
			PoolState const* pPool = GetPool(pending.computeCommandBuffer);
			if (pPool == nullptr || pending.beginSlot + 1 >= pPool->ticks.size())
			{
				CA_LOG_ERR("VulkanGPUTiming: pass（类型 {}，序号 {}）的查询槽位 {} 没有落进回读范围",
					static_cast<uint32_t>(pending.passType), pending.passIndex, pending.beginSlot);
				m_Passes.clear();
				return false;
			}

			// timestampValidBits 可能少于 64 位：按掩码取有效位（design D7）。
			uint32_t const bits = (pPool->timestampValidBits == 0) ? 64u : pPool->timestampValidBits;
			uint64_t const mask = (bits >= 64) ? ~0ull : ((1ull << bits) - 1ull);
			uint64_t const beginTicks = pPool->ticks[pending.beginSlot] & mask;
			uint64_t const endTicks = pPool->ticks[pending.beginSlot + 1] & mask;
			uint64_t const beginNs = static_cast<uint64_t>(
				static_cast<double>(beginTicks) * static_cast<double>(m_TimestampPeriod) + 0.5);
			uint64_t const endNs = static_cast<uint64_t>(
				static_cast<double>(endTicks) * static_cast<double>(m_TimestampPeriod) + 0.5);
			if (endNs < beginNs)
			{
				CA_LOG_ERR("VulkanGPUTiming: pass（类型 {}，序号 {}）的结束时间早于开始时间（{} ns < {} ns），计时显式失败",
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
