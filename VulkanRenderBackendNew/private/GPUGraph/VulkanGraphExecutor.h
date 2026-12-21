#pragma once
#include <GraphSubmission.h>
#include <ShaderSubmission.h>
#include <Utils/VulkanSubobjectBase.h>
#include <GPUGraph/VulkanResourceState.h>
#include <GPUGraph/VulkanGraphLocalResourceManager.h>
#include <GPUGraph/VulkanPassRWState.h>
#include <GPUGraph/VulkanResourceBindingInstance.h>
#include <GPUGraph/VulkanConstantBufferManager.h>
#include <CASTL/CAVector.h>
#include <CASTL/CAUnorderedMap.h>
#include <CASTL/CASet.h>
#include <CASTL/CADeque.h>
#include <GPUGraph.h>
#include <ResourceManagement/VulkanFrameManager.h>

namespace graphics_backend
{
	// Forward declarations
	class VulkanBuffer;
	class VulkanTexture;
	class VulkanShaderStruct;
	class VulkanGPUTiming;

	// Get descriptor from image handle
	GPUTextureDescriptor GetDescriptor(GPUGraph const& graph, ImageHandle const& image);
	GPUBufferDescriptor GetDescriptor(GPUGraph const& graph, BufferHandle const& buffer);

	// Per-pass read/write state tracking (Vulkan executor-specific)
	class VulkanExecutorRWState
	{
	public:
		castl::unordered_map<ImageHandle, VulkanResourceState> imageRWStates;
		castl::unordered_map<BufferHandle, VulkanResourceState> bufferRWStates;
		castl::unordered_map<VulkanConstantSource const*, EGPUQueueTypeFlags> cBufferUsageStates;
		EGPUQueueTypeFlags batchResourceQueueTypes = EGPUQueueTypeFlags{};

		bool Depends(VulkanExecutorRWState const& successor) const;
		void Append(VulkanExecutorRWState const& other);

		void SetImageRWState(ImageHandle const& image, vk::PipelineStageFlags stages,
			vk::AccessFlags access, vk::ImageLayout layout, EGPUQueueType queueType);
		void SetBufferRWState(BufferHandle const& buffer, vk::PipelineStageFlags stages,
			vk::AccessFlags access, EGPUQueueType queueType);
		void SetCBufferUsageState(VulkanConstantSource const* source,
			vk::PipelineStageFlags stages, EGPUQueueType queueType);
	};

	// Dependency tracking
	class VulkanPassDependency
	{
	public:
		VulkanExecutorRWState const& rwState;
		uint32_t passID;
		GPUGraph::EGraphStageType passType;
		uint32_t predecessorCount = 0;
		bool ordersTransfers = false;
		uint32_t batchIndex = 0;
		EGPUQueueType queue = EGPUQueueType::eDirect;
		castl::vector<VulkanPassDependency*> successors;

		VulkanPassDependency(VulkanExecutorRWState const& rwState, uint32_t passID, GPUGraph::EGraphStageType passType)
			: rwState(rwState), passID(passID), passType(passType) {}

		bool DepsFree() const { return predecessorCount == 0; }
		void RemoveSelfDeps();
		void CheckAddSuccessor(VulkanPassDependency* successor);
	};

	// Resource usage range tracking
	struct VulkanResourceUsageRangeData
	{
		struct BatchAndState
		{
			uint32_t batchID;
			VulkanResourceState state;
		};
		castl::vector<BatchAndState> states;

		void Expand(uint32_t batchID, VulkanResourceState const& state) {
			states.push_back({ batchID, state });
		}
	};

	struct VulkanCBufferUsageData
	{
		castl::set<uint32_t> lifeTime;
		EGPUQueueTypeFlags queueTypes = EGPUQueueTypeFlags{};

		void Encapsule(uint32_t batchID, EGPUQueueTypeFlags flags) {
			lifeTime.insert(batchID);
			queueTypes |= flags;
		}
	};

	// Render pass GPU data
	struct VulkanRenderPassGPUData
	{
		struct DrawCallGPUData
		{
			vk::Viewport defaultViewport;
			vk::Rect2D defaultScissor;
			castl::vector<castl::pair<VertexInputsDescriptor, BufferHandle>> inputAssemblyBindingBuffers;
		};

		struct DrawCallBatchGPUData
		{
			vk::PrimitiveTopology topology;
			vk::Pipeline pipeline;
			vk::PipelineLayout pipelineLayout;
			VulkanResourceBindingInstance const* pResourceBindingInstance = nullptr;
			castl::vector<DrawCallGPUData> drawcalls;
			// F37: deterministic vertex-stream binding order, filled by BuildPipelineStates
			// (seenStreamKeys order) and consumed by RecordRenderPass so bindVertexBuffers
			// indices match the pipeline's binding indices.
			castl::vector<cacore::NameHash> vertexBindingStreamOrder;
		};

		castl::vector<DrawCallBatchGPUData> drawcallBatchs;
	};

	// Compute pass GPU data
	struct VulkanComputePassGPUData
	{
		struct DispatchGPUData
		{
			vk::Pipeline pipeline;
			vk::PipelineLayout pipelineLayout;
			VulkanResourceBindingInstance const* pResourceBindingInstance = nullptr;
		};
		castl::vector<DispatchGPUData> dispatchs;
	};

	// Image barrier info
	struct VulkanImageBarrier
	{
		ImageHandle handle;
		vk::ImageMemoryBarrier barrier;
	};

	// Buffer barrier info
	struct VulkanBufferBarrier
	{
		BufferHandle handle;
		vk::BufferMemoryBarrier barrier;
	};

	// Resource barriers for a batch
	struct VulkanRenderStateBarriers
	{
		castl::vector<VulkanImageBarrier> imageBarriers;
		castl::vector<VulkanBufferBarrier> bufferBarriers;
		// Protect non-overlapping lifetimes that share a physical allocation.
		castl::vector<vk::MemoryBarrier> memoryBarriers;

		void AddImageBarrier(ImageHandle const& handle, vk::ImageMemoryBarrier const& barrier);
		void AddBufferBarrier(BufferHandle const& handle, vk::BufferMemoryBarrier const& barrier);
		void AddMemoryBarrier(vk::MemoryBarrier const& barrier);
		bool IsEmpty() const { return imageBarriers.empty() && bufferBarriers.empty() && memoryBarriers.empty(); }
		bool AnyBarrier() const { return !IsEmpty(); }
		void ExecuteBarriers(vk::CommandBuffer cmdBuf, bool computeOnly = false);
	};

	// CBuffer initialization barriers
	struct VulkanCBufferInitializeBarriers
	{
		castl::vector<castl::pair<uint64_t, VulkanConstantSource const*>> cbufferData;

		void AddCBuffer(uint64_t resourceId, VulkanConstantSource const* shaderStruct);
		bool AnyBarrier() const { return !cbufferData.empty(); }
	};

	struct VulkanBatchQueuePlan
	{
		struct ResourceUse
		{
			size_t resource;
			bool writeOrTransition;
			bool needsOwnershipRelease;
		};
		castl::vector<ResourceUse> externalUses;
		castl::vector<vk::ImageMemoryBarrier> ownershipImages;
		castl::vector<vk::BufferMemoryBarrier> ownershipBuffers;
		uint32_t otherQueuePredecessor = UINT32_MAX;
		bool waitsForDirectUpload = false;
		GPUCompletionSet point;

		void DependOnOtherQueue(uint32_t batchIndex)
		{
			if (otherQueuePredecessor == UINT32_MAX || otherQueuePredecessor < batchIndex)
				otherQueuePredecessor = batchIndex;
		}
	};

	// Execution batch
	struct VulkanGPUExecutionBatch
	{
		castl::vector<uint32_t> rasterPassRefs;
		castl::vector<uint32_t> computePassRefs;
		castl::vector<uint32_t> transferPassRefs;
		bool hasFinalizePass = false;

		VulkanRenderStateBarriers aquireBarriers;
		VulkanRenderStateBarriers releaseBarriers;
		VulkanRenderStateBarriers computeAquireBarriers;
		VulkanRenderStateBarriers computeReleaseBarriers;

		VulkanCBufferInitializeBarriers cbufferBarriers;
		VulkanCBufferInitializeBarriers computeCBufferBarriers;

		VulkanExecutorRWState batchRWStates;
		bool anyComputeQueueOperations = false;
		VulkanBatchQueuePlan directPlan;
		VulkanBatchQueuePlan computePlan;

		VulkanBatchQueuePlan& Plan(EGPUQueueType type)
		{
			return type == EGPUQueueType::eCompute ? computePlan : directPlan;
		}

		bool NeedsComputeCommands() const
		{
			return computeAquireBarriers.AnyBarrier() || computeReleaseBarriers.AnyBarrier()
				|| anyComputeQueueOperations || computeCBufferBarriers.AnyBarrier();
		}

		VulkanRenderStateBarriers& GetAquireBarriers(EGPUQueueTypeFlags queueFlags);
		VulkanRenderStateBarriers& GetReleaseBarriers(EGPUQueueTypeFlags queueFlags);
		VulkanCBufferInitializeBarriers& GetCBufferBarriers(EGPUQueueTypeFlags queueFlags);

		vk::CommandBuffer directCommandBuffer;
		vk::CommandBuffer computeCommandBuffer;
	};

	// Shader resource set for binding lookup
	class VulkanShaderResourceSet
	{
	public:
		ShaderInfo shaderInfo;
		ShaderLibraryVersion generation;
		castl::vector<ShaderStructDic const*> shaderStructs;
		castl::unordered_map<cacore::NameHash, VulkanShaderStruct const*> resourceDic;
		size_t hash = 0;

		void Init(RenderBackend_Vulkan* pApp, ShaderInfo const& info, ShaderLibraryVersion const& version,
			castl::vector<ShaderStructDic const*> const& structs);

		// Content-based equality: two resource sets are the same when they share the shader path
		// AND the same [binding-name → per-pass shader-struct] mapping. Previously this was
		// hash-only, which collapsed every viewport/dispatch that shared shader path + binding names
		// (e.g. all ImGui viewport passes) onto the FIRST instance, binding the wrong per-pass
		// constants. Folding the struct pointer is what lets secondary viewports get their own
		// instance (see createOrGetBindingInstance). Mirrors ShaderResourceSet in
		// GPUResourceBindingInstance.h:27-33 (content key, includes per-viewport struct pointer).
		bool operator==(VulkanShaderResourceSet const& other) const {
			if (generation != other.generation || shaderInfo.path != other.shaderInfo.path)
				return false;
			if (resourceDic.size() != other.resourceDic.size())
				return false;
			for (auto const& [name, structPtr] : resourceDic)
			{
				auto found = other.resourceDic.find(name);
				if (found == other.resourceDic.end() || found->second != structPtr)
					return false;
			}
			return true;
		}
	};

	} // namespace graphics_backend

	// 这个宿主的哈希直接走它缓存好的 `hash` 成员，而不是去逐个成员遍历那个 unordered_map
	// （遍历顺序不定：内容相同的两个集合会因桶布局不同算出不同哈希）。
	// 规则挂在 `cacore::codegen` 这一侧：`cacore::hash<T>` 由 `codegen::hasher` 驱动，它只问
	// `cacore::codegen::custom_hash_trait` —— 少这一份，这个键就会撞上"没有生成代码、也没有自定义
	// 特化"的硬拒绝。**必须写在下面那个 `dispatch_branch_unchanged` 断言之前**：那条断言会实例化
	// 这份主模板，晚于它的显式特化编不过。
	namespace cacore::codegen
	{
		template<>
		struct custom_hash_trait<graphics_backend::VulkanShaderResourceSet>
		{
			static void hash(graphics_backend::VulkanShaderResourceSet const& obj, auto& hasher)
			{
				hasher.hash(obj.hash);
			}
		};
	}

	namespace cacore
	{
		// 这里原先还有一份旧命名空间的 `custom_hash_trait<graphics_backend::VulkanShaderResourceSet>`：
		// 老哈希驱动 2026-10-05 退场之后没人再读它（`cacore::hash` 现在由 `codegen::hasher` 驱动，
		// 只认上面 `cacore::codegen` 那一份），所以删掉，只留这条判据。
		//
		// 调换哈希分派顺序的安全性判据（宿主不是平凡可拷贝，且两个顺序选中同一条分支）。
		// 这个宿主内含 unordered_map，本来就不是平凡可拷贝；这一行把它钉住。
		static_assert(!std::is_trivially_copyable_v<graphics_backend::VulkanShaderResourceSet> &&
		              cacore::dispatch_branch_unchanged<graphics_backend::VulkanShaderResourceSet>(),
		              "VulkanShaderResourceSet 的哈希值会因调换分派顺序而改变");
	}

	namespace graphics_backend
	{
	// Map-key support: equality is content-based (operator==) and the hash folds the `hash` member,
	// which Init computes as a pure function of path + resourceDic content. Equal content ⇒ equal
	// hash by construction, satisfying the unordered_map key contract. Mirrors the ShaderResourceSet
	// static_asserts in GPUResourceBindingInstance.h:34-35.
	static_assert(cacore::equal_test<VulkanShaderResourceSet>, "VulkanShaderResourceSet Cannot Equal");
	static_assert(cacore::hashable<VulkanShaderResourceSet>, "VulkanShaderResourceSet Not Hashable");

	// Main graph executor
	class VulkanGraphExecutor : public VulkanSubobjectBase
	{
	public:
		VulkanGraphExecutor() = default;
		~VulkanGraphExecutor() = default;

		virtual void Release() override;

		// Main entry point (new signature with PFrameContext&&)
#ifndef NDEBUG
		void InjectGraphWaitFailure(bool enabled) { m_FailGraphWait = enabled; }
#endif
		void ReleaseExternalTextures();
		uint64_t MemorySlot() const noexcept;
		void SetMemoryContextState(char const* state) noexcept;
		GPUWaitStatus WaitBorrowedGraphicsFence();
		void CompileAndExecute(castl::shared_ptr<GPUGraph> const& graph,
			VulkanGPUFrameManager::PFrameContext&& frameContext);

		// Resource manager access (public for VulkanResourceBindingInstance)
		VulkanGraphLocalResourceManager& GetLocalResourceManager() { return m_LocalResourceManager; }

		// vulkan-gpu-queries（任务 3.1）：计时执行时由后端传入结果对象；普通 ExecuteGraph 不设置，
		// 执行器因此完全不碰查询池（design D6）。
		void SetTimingRecorder(VulkanGPUTiming* pTiming) { m_pTiming = pTiming; }

		void FinishRecording() noexcept;
		GraphSubmissionResult& Submission() { return m_Submission; }
		bool NeedsQuarantine() const { return m_Quarantine; }

	private:
		GraphSubmissionResult m_Submission;
		ShaderSubmission m_SubmittedShaders;
		bool m_SubmitFailed = false;
		bool m_Quarantine = false;

		// Phase 1: Prepare
		void Prepare(GPUGraph const& graph);
		void InitArraySizes(GPUGraph const& graph);
		void CollectResources(GPUGraph const& graph);
		void CollectShaderBindings(GPUGraph const& graph);
		// Build handle→usage maps from shader bindings, so CollectResources can merge the
		// shader-required usage (storage/sampled) into a graph resource that also plays a
		// per-pass role (vertex/index/attachment). Runs AFTER CollectShaderBindings.
		void BuildShaderUsageMaps();
		// D-A: feed each RAST pass's shader SRV/UAV bindings into its RWState, so a resource that
		// is only sampled/read by a raster shader (never an attachment/vertex/index) enters
		// m_ImageLifetimes/m_BufferLifetimes. Mirrors RegisterComputeResources for the RAST path
		// (and D3D12 addPassShaderInstancesResourcesRWStates L478). Runs AFTER CollectShaderBindings.
		void RegisterRasterShaderResources(GPUGraph const& graph);
		void RegisterComputeResources(GPUGraph const& graph);
		void RegisterCBufferUsageStates(GPUGraph const& graph);
		void RegisterCBufferForAliasing(GPUGraph const& graph);
		// D-B: after BuildResourceUsageRanges fills m_*Lifetimes, extend every graph resource's
		// firstUseBatch/lastUseBatch from its real lifetime (head/end of states) so aliasing no
		// longer relies on the hardcoded batch 0 from the top-level Foreach. Requires the
		// Get*HandleToResource accessors to map handle→resourceId.
		void ExtendGraphResourceLifetimes();
		// Place the memory dependency at the later alias's first use.
		void AddAliasedResourceMemoryDependencies();

		// Phase 2: Build dependency-free batches
		void BuildDependencyFreeBatches(GPUGraph const& graph);

		// Phase 3: Build resource usage ranges
		void BuildResourceUsageRanges();

		// Phase 4: Allocate aliased resources
		bool AllocateAliasedResources();
		bool PrepareBufferUploads(GPUGraph const& graph);
		bool PrepareImageUploads(GPUGraph const& graph);

		// Phase 5: Prepare batch resource barriers
		void PrepareBatchResourceBarriers(GPUGraph const& graph);

		// Phase 6: Build pipeline states
		void BuildPipelineStates(GPUGraph const& graph);

		// Phase 7: Execute
		void Execute(GPUGraph const& graph);

		// QFOT helper: map EGPUQueueType to Vulkan queue family index
		int GetQueueFamilyIndex(EGPUQueueType queueType) const;

		// Helpers
		void RecordBatchCommands(VulkanGPUExecutionBatch& batch, GPUGraph const& graph, bool afterDirectBatch);
		void RecordRenderPass(VulkanGPUExecutionBatch& batch, uint32_t rasterPassID, GPUGraph const& graph);
		void RecordComputePass(VulkanGPUExecutionBatch& batch, uint32_t computePassID, GPUGraph const& graph, bool asyncCompute);
#ifndef NDEBUG
		bool m_FailGraphWait = false;
#endif
		struct ImportedTexture
		{
			vk::Image target;
			vk::Extent3D extent;
			gpu_memory::Receipt importStatistics;
			gpu_memory::Receipt readbackStatistics;
			vk::UniqueDeviceMemory memory;
			vk::UniqueImage image;
			vk::UniqueDeviceMemory readbackMemory;
			vk::UniqueBuffer readbackBuffer;
			castl::shared_ptr<TextureRegionReadback> readback;
		};
		castl::vector<ImportedTexture> m_ImportedTextures;
		castl::vector<size_t> m_ImportedTextureOffsets;
		void PrepareExternalTextureTransfers(GPUGraph const& graph);
		void RecordExternalTextureTransfers(vk::CommandBuffer commands, uint32_t passIndex);
		void FinishExternalTextureReadbacks();
		void RecordTransferPass(VulkanGPUExecutionBatch& batch, uint32_t transferPassID, GPUGraph const& graph);
		void SubmitBatches(GPUGraph const& graph, castl::vector<vk::CommandBuffer> const& combined);
		void ApplyExternalResourceStates();
		bool RetainRecordingOwners();
		castl::vector<castl::shared_ptr<void>> m_RecordingOwners;
		castl::vector<vk::Framebuffer> m_RecordedFramebuffers;
		void TrackExternalAccess(GPUResourceAccess& access, VulkanResourceState state,
			VulkanResourceUsageRangeData const& range);
		struct ExternalAccess
		{
			GPUResourceAccess* resource;
			GPUResourceAccess pending;
			GPUCompletionSet uses;
		};
		castl::vector<ExternalAccess> m_ExternalAccesses;
		castl::unordered_map<GPUResourceAccess*, size_t> m_ExternalAccessIndices;
		void PresentWindows(GPUGraph const& graph);
		void Reset();

		// Resource managers
		VulkanGraphLocalResourceManager m_LocalResourceManager;
		VulkanConstantBufferManager m_ConstantBufferManager;

		// Per-pass states
		castl::vector<VulkanExecutorRWState> m_RasterPassRWStates;
		castl::vector<VulkanExecutorRWState> m_ComputePassRWStates;
		castl::vector<VulkanExecutorRWState> m_TransferPassRWStates;
		VulkanExecutorRWState m_FinalizePassRWState;

		// GPU data per pass
		castl::vector<VulkanRenderPassGPUData> m_RasterPassGPUData;
		castl::vector<VulkanComputePassGPUData> m_ComputePassGPUData;

		struct BufferUpload
		{
			vk::Buffer source;
			vk::Buffer target;
			vk::BufferCopy region;
		};
		castl::vector<castl::vector<BufferUpload>> m_BufferUploads;
		struct ImageUpload
		{
			vk::Buffer source;
			vk::DeviceSize offset;
		};
		castl::vector<castl::vector<ImageUpload>> m_ImageUploads;

		// Execution batches
		castl::vector<VulkanGPUExecutionBatch> m_ExecutionBatches;

		// Resource lifetimes
		castl::unordered_map<ImageHandle, VulkanResourceUsageRangeData> m_ImageLifetimes;
		castl::unordered_map<BufferHandle, VulkanResourceUsageRangeData> m_BufferLifetimes;
		castl::unordered_map<VulkanConstantSource const*, VulkanCBufferUsageData> m_CBufferLifetimes;

		// Shader resource instances, keyed by the per-pass shader resource set (content key that
		// includes the per-pass shader-struct pointers). Keyed by VulkanShaderResourceSet rather than
		// its raw size_t hash so two passes that share shader path + binding names but carry
		// different per-pass structs get distinct instances (fixes the IMGUI multi-window offset).
		castl::unordered_map<VulkanShaderResourceSet, castl::shared_ptr<VulkanResourceBindingInstance>> m_ShaderResourceInstances;

		// Handle→shader-binding-usage maps (built by BuildShaderUsageMaps from binding instances).
		// CollectResources ORs these into every registration site so a graph resource that is
		// bound by a shader (storage buffer / sampled image) carries the correct usage even if
		// it ALSO plays a per-pass role (vertex/index/attachment) that alone would miss it.
		castl::unordered_map<BufferHandle, EBufferUsageFlags> m_BufferShaderUsage;
		castl::unordered_map<ImageHandle, ETextureAccessTypeFlags> m_ImageShaderUsage;

		// Current graph
		castl::shared_ptr<GPUGraph> m_CurrentGraph;

		// Timing
		uint64_t m_PrepareTime = 0;
		uint64_t m_ExecuteTime = 0;

		// Cached queue family indices for QFOT
		int m_GraphicsQueueFamily = static_cast<int>(vk::QueueFamilyIgnored);
		int m_ComputeQueueFamily = static_cast<int>(vk::QueueFamilyIgnored);

		// Current frame context (per-frame resource context)
		VulkanGPUFrameManager::PFrameContext m_CurrentFrameContext;

		// vulkan-gpu-queries（任务 3.1）：计时结果对象；空 = 普通 ExecuteGraph 路径。
		VulkanGPUTiming* m_pTiming = nullptr;
	};
}
