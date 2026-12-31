#pragma once
#include <GPUMemoryLedger.h>
#include <d3d11_1.h>
#include <wrl/client.h>
#include <Utils/TypeTraits.h>
#include <CRenderBackend.h>
#include <ShaderLibraryArtifact.h>
#include <CACore/CAModuleManager.h>
#include <Utils/VulkanIncludes.h>
#include <Utils/VulkanSubobjectBase.h>
#include <VulkanQueue/QueueContext.h>
#include <VulkanObjectManaging/DescriptorSetLayoutManager.h>
#include <VulkanObjectManaging/PipelineLayoutManager.h>
#include <ResourceManagement/VulkanMemoryManager.h>
#include <ResourceManagement/VulkanCommandListManager.h>
#include <ResourceManagement/VulkanFrameManager.h>
#include <CAResource/ResourceManagingSystem.h>
#include <ShaderLibrary/ShaderLibrary.h>
#include <ShaderLibrary/ShaderImporter_Vulkan.h>
#include <GPUGraph/VulkanGraphExecutor.h>
#include <GPUGraph/VulkanGPUTiming.h>
#include <GPUGraph/VulkanSamplerManager.h>
#include <PipelineLibrary/VulkanPipelineLibrary.h>
#include <PipelineLibrary/PipelineLibraryCache.h>
#include <CASTL/CAUnorderedMap.h>
#include <CASTL/CAVector.h>
#include <HashKeys.h>
#include <array>
#include <atomic>
#include <memory>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string>
#include <unordered_map>


namespace graphics_backend
{
	class VulkanWindowHandle;
	struct VulkanAsyncReadbackState;

	// editor-window-panel（⑩ 展示证明）：窗口 backbuffer 呈现前捕获的共享状态。
	// `Readback(Backbuffer)` 登记它并返回 token；真正的拷贝在 `PresentWindows` 调用
	// `CaptureRequestedBackbuffer` 时完成（Present 之前，见 design D12 修订）。
	struct BackbufferReadbackState
	{
		std::span<uint8_t> Dst;
		std::atomic<bool> Ready{ false };
		std::atomic<bool> Failed{ false };
		std::string Error;
	};

	class RenderBackend_Vulkan : public CRenderBackend, public ShaderLibraryMounts<ShaderLibrary>, public gpu_memory::Provider
	{
	public:
		std::string ProjectImportError() const override { return m_ShaderImporter.LastError(); }
		RenderBackend_Vulkan() : ShaderLibraryMounts("vulkan") {}
		~RenderBackend_Vulkan();
		void Init(cacore::IModuleManager* pModuleManager);
		gpu_memory::Snapshot CaptureMemory(gpu_memory::Mode mode, std::string_view phase) noexcept override;
		gpu_memory::Ledger& MemoryStatistics() noexcept { return m_MemoryStats; }
#if defined(CA_SHADER_LIFETIME_PROBES)
		uint32_t ShaderPipelineMask(uint64_t versionId) noexcept;
#endif
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		bool TestQueueGate(int action) noexcept;
#endif
		virtual void ExecuteGraph(TaskScheduler* scheduler, castl::shared_ptr<GPUGraph> const& graph) override;
		GraphSubmissionResult ExecuteGraphTracked(TaskScheduler* scheduler, castl::shared_ptr<GPUGraph> const& graph) override;
		// vulkan-gpu-queries（能力 `gpu-graph-timing`）：1.2 阶段先补 override，能力报假、计时入口返回空；
		// 真正的查询池与结果对象在 3.1 落地。
		GPUTimingCapabilities GetTimingCapabilities(EGPUQueueType queue) const override;
		std::unique_ptr<IGPUGraphTiming> ExecuteGraphTimed(
			TaskScheduler* scheduler,
			castl::shared_ptr<GPUGraph> const& graph) override;
		GPUBackendIdentity GetBackendIdentity() const override;
		GPUClockCalibrationSample SampleClockCalibration(EGPUQueueType queue) override;
		virtual void Release() override;
		virtual castl::shared_ptr<GPUBuffer> CreateGPUBuffer(GPUBufferDescriptor const& descriptor, EBufferUsageFlags usageFlags) override;
		virtual castl::shared_ptr<GPUTexture> CreateGPUTexture(GPUTextureDescriptor const& inDescriptor, ETextureAccessTypeFlags accessType) override;
		castl::shared_ptr<ShaderStruct> CreateShaderStructAt(ShaderLayoutRef const& layout) override;
		virtual castl::shared_ptr<ShaderStruct> CreateShaderStruct(cacore::NameHash const& structType) override;
		// csharp-render-shader-constants 任务 1.1：直读 `ShaderLibrary` 公开段的两张结构表。
		// **不复用** `ShaderLibrary::GetShaderStruct` / `GetShaderRootStruct` —— 它们未命中先执行
		// `CA_LOG_ERR_BREAK`（`__debugbreak`），不能当"未命中返回空"的校验查询。
		ShaderCompilerSlang::ShaderStructData const* FindShaderStructData(
			cacore::NameHash const& structType) override;
		ShaderCompilerSlang::ShaderStructData const* FindShaderRootStructData(
			cacore::PathHash const& shaderPath) override;
		virtual castl::shared_ptr<WindowHandle> GetWindowHandle(castl::shared_ptr<cawindow::IWindow> window) override;
		virtual bool AnyWindowRunning() override;
		virtual void WaitIdle() override;
		std::unique_ptr<IReadbackToken> Readback(ImageHandle const& image, std::span<uint8_t> dst) override;
		std::unique_ptr<IReadbackToken> Readback(BufferHandle const& buffer, std::span<uint8_t> dst) override;

		// editor-window-panel（⑩）：在窗口 Present 之前捕获当前交换链 image 到登记的主机内存
		//（由 VulkanGraphExecutor::PresentWindows 调用）。`Readback(Backbuffer)` 负责登记请求。
		void CaptureRequestedBackbuffer(VulkanWindowHandle* window);
		// token 析构/Reset 时撤销尚未完成的登记（避免悬挂 span）。
		void CancelBackbufferReadback(BackbufferReadbackState* state);

		vk::Instance const& GetVulkanInstance() const
		{
			return m_VulkanInstance;
		}

		vk::Device const& GetVulkanDevice() const
		{
			return m_Device;
		}

		vk::PhysicalDevice const& GetVulkanPhysicalDevice() const
		{
			return m_PhysicalDevice;
		}
		vk::PhysicalDeviceLimits const& GetDeviceLimits() const { return m_DeviceLimits; }
		vk::DeviceSize MaxMemoryAllocationSize() const { return m_MaxMemoryAllocationSize; }

		bool SupportsSlicedVolumeViews() const noexcept { return m_SlicedVolumeViewsSupported; }

		QueueContext const& GetQueueContext() const
		{
			return m_QueueContext;
		}

		DescriptorSetLayoutContainer& GetDescriptorSetLayoutContainer()
		{
			return m_DescriptorSetLayoutContainer;
		}

		DescriptorSetLayoutContainer const& GetDescriptorSetLayoutContainer() const
		{
			return m_DescriptorSetLayoutContainer;
		}

		PipelineLayoutContainer& GetPipelineLayoutContainer()
		{
			return m_PipelineLayoutContainer;
		}

		PipelineLayoutContainer const& GetPipelineLayoutContainer() const
		{
			return m_PipelineLayoutContainer;
		}

		// Cross-frame cache accessors (moved from VulkanGraphExecutor)
		vk::ShaderModule GetOrCreateShaderModule(ShaderLibraryVersion const& version, cahash::sha256_hash::result_type const& programHash);
		vk::PipelineLayout GetOrCreatePipelineLayout(ShaderLibraryVersion const& version, VulkanShaderResourceBindingInfo const& bindingInfo);
		vk::DescriptorSetLayout GetOrCreateDescriptorSetLayout(ShaderLibraryVersion const& version, VulkanDescriptorSetLayoutInfo const& setLayoutInfo);

		struct RenderPassCacheKey
		{
			castl::vector<vk::Format> colorFormats;
			castl::vector<vk::AttachmentLoadOp> loadOps;
			castl::vector<vk::AttachmentStoreOp> storeOps;
			vk::Format depthFormat = vk::Format::eUndefined;
			bool hasDepth = false;
		};
		vk::RenderPass GetOrCreateRenderPass(RenderPassCacheKey const& key);
		vk::UniqueFramebuffer CreateFramebuffer(vk::FramebufferCreateInfo const& info, bool graphOwned);
		vk::Framebuffer GetOrCreateFramebuffer(vk::RenderPass renderPass, castl::vector<vk::ImageView> const& attachments,
			uint32_t width, uint32_t height, castl::vector<VulkanFramebufferRegistration>& inserted);
		void RollbackFramebuffers(castl::vector<VulkanFramebufferRegistration> const& inserted) noexcept;
		void ClearFramebufferCache();
		bool HasPresentFences() const { return m_PresentFencesSupported; }

		VulkanGPUFrameManager& GetGPUFrameManager() { return m_GPUFrameManager; }
	VulkanSamplerManager& GetSamplerManager() { return m_SamplerManager; }
	VulkanSamplerManager const& GetSamplerManager() const { return m_SamplerManager; }

		template<typename T, typename...TArgs>
		void InitSubObj(T* inoutObj, TArgs&...Args)
		{
			static_assert(CanInit<T, TArgs...> && DerivedFrom<T, VulkanSubobjectBase>, "Type T Not Initializable");
			static_cast<VulkanSubobjectBase*>(inoutObj)->SetApp(this);
			inoutObj->Init(castl::forward<TArgs>(Args)...);
		}

		template<typename T>
		void InitSubObj(T* inoutObj)
		{
			static_assert(DerivedFrom<T, VulkanSubobjectBase>, "Type T Not Initializable");
			if constexpr (DerivedFrom<T, VulkanSubobjectBase>)
			{
				static_cast<VulkanSubobjectBase*>(inoutObj)->SetApp(this);
			}
		}

		VulkanMemoryManager& GetMemoryManager() { return m_MemoryManager; }
		VulkanMemoryManager const& GetMemoryManager() const { return m_MemoryManager; }
		VulkanCommandListManager& GetCommandListManager() { return m_CommandListManager; }
		VulkanCommandListManager const& GetCommandListManager() const { return m_CommandListManager; }

		resource_management::ResourceManagingSystem* GetResourceManager() const { return p_ResourceManager; }

		// Get shader file info from ShaderLibrary (references D3D12 pattern)
		VulkanShaderFileInfo const* GetShaderFileInfo(ShaderInfo const& shaderInfo, ShaderLibraryVersion const& version) const;

		VulkanPipelineLibrary& GetPipelineLibrary(ShaderLibraryVersion const& version) { return GetShaderCache(version).graphics; }
		PipelineLibraryCache& GetPipelineLibraryCache(ShaderLibraryVersion const& version) { return GetShaderCache(version).graphicsCache; }
		vk::Pipeline GetOrCreateComputePipeline(ShaderLibraryVersion const& version,
			cacore::PathHash const& path, vk::ComputePipelineCreateInfo const& createInfo);

		vk::PipelineCache const& GetPipelineCache() const { return m_PipelineCache; }

		bool IsPipelineLibrarySupported() const { return m_PipelineLibrarySupported; }

	private:

		// editor-window-panel（⑩）：Readback(Backbuffer) 的登记实现（返回等待 Present 前捕获的 token）。
		std::unique_ptr<IReadbackToken> BeginBackbufferReadback(ImageHandle const& image, std::span<uint8_t> dst);

		vk::Instance m_VulkanInstance;
		vk::DebugUtilsMessengerEXT m_DebugMessenger;
		vk::PhysicalDevice m_PhysicalDevice;
		vk::PhysicalDeviceLimits m_DeviceLimits{};
		vk::DeviceSize m_MaxMemoryAllocationSize{};
		vk::Device m_Device;

		QueueContext m_QueueContext;
		DescriptorSetLayoutContainer m_DescriptorSetLayoutContainer;
		PipelineLayoutContainer m_PipelineLayoutContainer;
		gpu_memory::Ledger m_MemoryStats;
		VulkanMemoryManager m_MemoryManager;
		VulkanCommandListManager m_CommandListManager;
		vk::PipelineCache m_PipelineCache;

		resource_management::ResourceManagingSystem* p_ResourceManager = nullptr;

		bool m_PipelineLibrarySupported = false;

		// Backend-level idempotency guard (design D2): Release() must run its full teardown
		// exactly once. Init() failure paths set this so the destructor's Release() skips the
		// (already cleaned-up) members instead of double-destroying or null-derefing an
		// un-initialized GPU frame manager via WaitIdle(). This is a different object from the
		// per-window m_Released in VulkanWindowHandle — they do not conflict.
		bool m_Released = false;

		// Window handle tracking
		castl::unordered_map<cawindow::IWindow*, castl::weak_ptr<WindowHandle>> m_WindowHandles;

		// editor-window-panel（⑩）：窗口 backbuffer 呈现前捕获的登记表（每窗口至多一个未完成请求）。
		std::mutex m_BackbufferReadbackMutex;
		std::unordered_map<VulkanWindowHandle*, std::shared_ptr<BackbufferReadbackState>> m_BackbufferReadbacks;

		// GPU Frame Manager (multi-frame pipelining)
		GraphSubmissionResult ExecuteGraphDeferred(TaskScheduler*, castl::shared_ptr<GPUGraph> const& graph) override;
		GPUWaitStatus WaitGraphPoints(GPUCompletionSet const& points, uint64_t timeoutNs) override;
		GraphSubmissionResult ExecuteGraphImpl(castl::shared_ptr<GPUGraph> const& graph,
			std::unique_lock<std::mutex>& lock, bool deferred,
			std::unique_ptr<VulkanGPUTiming>* timing = nullptr, bool ordinary = false);

		friend class VulkanGraphExecutor;
		friend class VulkanBuffer;
		friend class VulkanTexture;
		ExternalTextureCapabilities QueryExternalTextures() const override;
		bool m_ExternalTextureImportEnabled = false;
		mutable std::mutex m_ExternalDescriptorMutex;
		mutable Microsoft::WRL::ComPtr<ID3D11Device1> m_ExternalDescriptorDevice;
		bool EnsureExternalDescriptorDevice(uint64_t adapterLuid) const;
		bool ValidateExternalTextureDescription(ExternalTextureSource const& source);
		friend class VulkanWindowHandle;
		bool PrepareImmediateAccess(std::unique_lock<std::mutex>& lock);
		struct QueueTimeline
		{
			vk::Semaphore semaphore;
			std::atomic<uint64_t> value{0};
		};
		QueueTimeline& Timeline(EGPUQueueType queue) { return m_GraphTimelines[queue == EGPUQueueType::eCompute ? 1 : 0]; }
		GPUFencePoint SubmitGraphBatch(vk::Queue queue, EGPUQueueType type, vk::SubmitInfo const& info,
			vk::Fence fence, GPUCompletionSet const& waits, bool recordList = true);
		bool HasGraphTimeline() const { return static_cast<bool>(m_GraphTimelines[0].semaphore); }
		GPUWaitStatus RetireDeferred(std::unique_lock<std::mutex>& lock, bool drain, size_t* selected = nullptr);
		bool CanDeferGraph(castl::shared_ptr<GPUGraph> const& graph) const;
		void ReleaseCompletedGraphContexts();
		struct DeferredGraph
		{
			std::unique_ptr<VulkanGraphExecutor> executor;
			GPUCompletionSet points;
		};
		static constexpr size_t GraphSlotCount = 2;
		std::array<DeferredGraph, GraphSlotCount> m_DeferredGraphs;
		std::array<QueueTimeline, 2> m_GraphTimelines;
		uint64_t m_GraphGeneration = 0;
		uint64_t m_MaxTimelineDifference = 0;
		bool m_PresentFencesSupported = false;
		bool m_SlicedVolumeViewsSupported = false;
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		std::mutex m_TestGateMutex;
		vk::Semaphore m_TestGateSemaphore;
		vk::Fence m_TestGateFence;
		bool m_TestGateSignaled = false;
#endif
#ifndef NDEBUG
		bool m_TestFailNextGraphWait = false;
#endif
		std::mutex m_GraphExecutionMutex;
		std::shared_mutex m_GraphDeviceLifetime;
		struct QuarantinedReadback
		{
			vk::Fence fence{};
			vk::CommandBuffer cmdBuffer{};
			vk::Buffer stagingBuffer{};
			VmaAllocation stagingAlloc = VK_NULL_HANDLE;
			castl::shared_ptr<GPUTexture> sourceImage;
			castl::shared_ptr<GPUBuffer> sourceBuffer;
		};
		std::vector<std::weak_ptr<VulkanAsyncReadbackState>> m_InFlightReadbacks;
		std::vector<QuarantinedReadback> m_QuarantinedReadbacks;
		void RegisterAsyncReadbackLocked(std::shared_ptr<VulkanAsyncReadbackState> const& state);
		bool QueryReadbackFence(VulkanAsyncReadbackState& state) noexcept;
		bool WaitReadbackFence(VulkanAsyncReadbackState& state) noexcept;
		void CompleteAsyncReadback(VulkanAsyncReadbackState& state, bool copyToDst, bool waitOk) noexcept;
		void DrainInFlightReadbacksLocked() noexcept;
		friend struct VulkanAsyncReadbackState;
		std::unique_ptr<VulkanGraphExecutor> m_QuarantinedExecutor;
		std::unique_ptr<VulkanGPUTiming> m_QuarantinedTiming;
		GraphError m_GraphExecutionFailure = GraphError::None;
		VulkanGPUFrameManager m_GPUFrameManager;

		// vulkan-gpu-queries（任务 3.1）：计时执行的单调编号（不是引擎帧号，见 design D2）。
		uint64_t m_TimingSubmissionCounter = 0;
		uint32_t m_BackendGeneration = 0;
		bool m_CalibratedTimestampsKHR = false;
		bool m_CalibratedTimestampsEXT = false;
		bool m_CalibratedQpcSupported = false;
		castl::string m_CalibratedTimestampsUnavailableReason = "vk_calibrated_timestamps_uninitialized";

		// Sampler Manager (global sampler cache)
		VulkanSamplerManager m_SamplerManager;

		// Shader importer (compiles .slang → SPIR-V on first import)
		ShaderImporter_Vulkan m_ShaderImporter;

		// Cross-frame caches (moved from VulkanGraphExecutor)
		// Accessed under m_GraphExecutionMutex. A retained graph owns the version
		// until its last queue point completes. The cache must never pin it.
		struct ShaderCache
		{
			ShaderCache(RenderBackend_Vulkan& backend, ShaderLibraryVersion const& version);
			~ShaderCache();
			std::weak_ptr<ShaderLibraryGeneration const> generation;
			castl::unordered_map<cahash::sha256_hash::result_type, vk::UniqueShaderModule> modules;
			std::unordered_map<size_t, vk::UniqueDescriptorSetLayout> setLayouts;
			std::unordered_map<size_t, vk::UniquePipelineLayout> pipelineLayouts;
			VulkanPipelineLibrary graphics;
			PipelineLibraryCache graphicsCache;
			std::map<std::pair<std::string, std::string>, vk::UniquePipeline> compute;
		};
		ShaderCache& GetShaderCache(ShaderLibraryVersion const& version);
		void RetireShaderCaches();
		std::unordered_map<uint64_t, ShaderCache> m_ShaderCaches;
		castl::unordered_map<size_t, vk::RenderPass> m_RenderPassCache;
		struct CachedFramebuffer
		{
			vk::RenderPass pass;
			castl::vector<vk::ImageView> views;
			uint32_t width, height;
			vk::Framebuffer handle;
		};
		std::mutex m_FramebufferMutex;
		std::unordered_multimap<size_t, CachedFramebuffer> m_FramebufferCache;
		std::unordered_multimap<VkImageView, VulkanFramebufferRegistration> m_FramebufferUsers;
		void InvalidateFramebuffers(vk::ImageView view) noexcept;
		void RemoveCachedFramebuffer(VulkanFramebufferRegistration key, unsigned reason, vk::ImageView cause = {}) noexcept;
	};

}

// Task 4.2: Validation log setter — extern "C" for GetProcAddress from Main.cpp
#include <stdio.h>
extern "C" {
	__declspec(dllexport) void SetValidationLogFile(FILE* file);
}
