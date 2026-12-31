#pragma once
#include <Utils/TypeTraits.h>
#include <CRenderBackend.h>
#include <ShaderLibraryArtifact.h>
#include <ThreadManager.h>
#include <ShaderBindingBuilder.h>
#include <CAWindow/WindowSystem.h>
#include <ResourceManagment/MemoryManager.h>
#include <CAResource/ResourceManagingSystem.h>
#include "D3D12Includes.h"
#include "WindowContext.h"
//#include <GPUObjects/ShaderObject.h>
#include <ShaderLibrary/ShaderImporter_D12.h>
#include <ShaderLibrary/ShaderLibrary.h>
#include <DescriptorManagment/GPUDescriptorHeap.h>
#include <ResourceManagment/RootSignatureManager.h>
#include <GPUGraph/GPUPipelineInstance.h>
#include <GPUGraph/GPUComputePipelineInstance.h>
#include <CACore/CASharedList.h>
#include <ResourceManagment/FrameBoundResourceManager.h>
#include <CACore/CAModuleManager.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>

namespace graphics_backend
{
	class PersistentBufferPool;
	class D3DImageObject;
	// editor-window-panel（⑩ 展示证明，D3D12）：窗口 backbuffer 呈现前捕获的共享状态。
	// `Readback(Backbuffer)` 登记它并返回 token；拷贝在 `PresentWindows` 调 `CaptureRequestedBackbuffer`
	//（`IDXGISwapChain::Present` 之前）时完成。
	struct D3D12BackbufferReadbackState
	{
		std::span<uint8_t> Dst;
		std::atomic<bool> Ready{ false };
		std::atomic<bool> Failed{ false };
		std::string Error;
	};

	struct D3D12AsyncReadbackState;

	class RenderBackend_D3D12 : public CRenderBackend, public ShaderLibraryMounts<ShaderLibrary>, public gpu_memory::Provider
	{
	public:
		std::string ProjectImportError() const override { return m_ShaderResourceImporter.LastError(); }
		RenderBackend_D3D12();
#ifdef CA_SHADER_LIFETIME_PROBES
		bool CreatePhysicalProbeBuffers(castl::shared_ptr<GPUBuffer>& a, castl::shared_ptr<GPUBuffer>& b);
#endif

		void Init(cacore::IModuleManager* pModuleManager);

		void Release() override;
		gpu_memory::Snapshot CaptureMemory(gpu_memory::Mode mode, std::string_view phase) noexcept override;
#ifdef CA_SHADER_LIFETIME_PROBES
		bool BufferPoolingEnabled() const;
#endif
		gpu_memory::Ledger& GetMemoryDiagnostics() noexcept { return m_MemoryStats; }
		void WaitIdle() override;
		~RenderBackend_D3D12();
		castl::shared_ptr<WindowHandle> GetWindowHandle(castl::shared_ptr<cawindow::IWindow> window) override;
		bool AnyWindowRunning() override;
		void CleanupWindowHandles();
		//virtual void ScheduleGPUFrame(TaskScheduler* scheduler, GPUFrame const& gpuFrame) override;
		virtual void ExecuteGraph(TaskScheduler* scheduler, castl::shared_ptr<GPUGraph> const& graph) override;
		// vulkan-gpu-queries（能力 `gpu-graph-timing`）：1.2 阶段先补 override，能力报假、计时入口返回空；
		// 真正的查询堆与结果对象在 2.1 落地。
		GPUTimingCapabilities GetTimingCapabilities(EGPUQueueType queue) const override;
		std::unique_ptr<IGPUGraphTiming> ExecuteGraphTimed(
			TaskScheduler* scheduler,
			castl::shared_ptr<GPUGraph> const& graph) override;
		GPUBackendIdentity GetBackendIdentity() const override;
		GPUClockCalibrationSample SampleClockCalibration(EGPUQueueType queue) override;
		virtual castl::shared_ptr<GPUBuffer> CreateGPUBuffer(GPUBufferDescriptor const& descriptor, EBufferUsageFlags usageFlags) override;
		virtual castl::shared_ptr<GPUTexture> CreateGPUTexture(GPUTextureDescriptor const& inDescriptor, ETextureAccessTypeFlags accessType) override;
		castl::shared_ptr<ShaderStruct> CreateShaderStructAt(ShaderLayoutRef const& layout) override;
		virtual castl::shared_ptr<ShaderStruct> CreateShaderStruct(cacore::NameHash const& structType) override;
		// csharp-render-shader-constants 任务 1.1：直读 `ShaderLibrary` 公开段的两张结构表（与本文件
		// `CreateShaderStruct` 既有的直读一致，不新增 getter 包装）；未命中也返回空指针，不打断。
		ShaderCompilerSlang::ShaderStructData const* FindShaderStructData(
			cacore::NameHash const& structType) override;
		ShaderCompilerSlang::ShaderStructData const* FindShaderRootStructData(
			cacore::PathHash const& shaderPath) override;


		// add-render-readback: cross-backend GPU→host readback (implementation in RenderBackend_D3D12.cpp).
		std::unique_ptr<IReadbackToken> Readback(ImageHandle const& image, std::span<uint8_t> dst) override;
		std::unique_ptr<IReadbackToken> Readback(BufferHandle const& buffer, std::span<uint8_t> dst) override;

		// editor-window-panel（⑩）：在窗口 Present 之前把当前 backbuffer 拷到 READBACK heap（由
		// GPUGraphExecutor 的 PresentWindows 调用）。`Readback(Backbuffer)` 负责登记请求。
		void CaptureRequestedBackbuffer(WindowContext* window);
		void CancelBackbufferReadback(D3D12BackbufferReadbackState* state);

		uint64_t GetCurrentFrameVersion() const
		{
			return m_ResourceVersion.load();
		}

		resource_management::ResourceManagingSystem* GetResourceManager() const
		{
			return p_ResourceManager;
		}
		ca_io::IOManager* GetIOManager() const
		{
			return p_IOManager;
		}
		ComPtr<IDXGIFactory4> GetFactory() const
		{
			return m_Factory;
		}
		ComPtr<ID3D12Device> GetDevice() const
		{
			return m_Device;
		}
		ComPtr<IDXGIAdapter1> GetAdapter() const
		{
			return m_Adapter;
		}
		ComPtr<ID3D12CommandQueue> GetPresentQueue() const
		{
			return m_CommandQueue;
		}
		ComPtr<ID3D12CommandQueue> GetDirectQueue() const
		{
			return m_CommandQueue;
		}
		ComPtr<ID3D12CommandQueue> GetComputeQueue() const
		{
			return m_ComputeQueue;
		}

		MemoryManager& GetMemoryManager()
		{
			return m_MemoryManager;
		}

		SamplerManager& GetSamplerManager()
		{
			return m_SamplerManager;
		}

		ComPtr<ID3D12RootSignature> GetRootSignature(ShaderLibraryVersion const& version, ComPtr<ID3DBlob> const& blob);
		GPUPipelineInstance const* GetRasterPipeline(ShaderLibraryVersion const& version, GPUPipelineStateKey const& key);
		GPUComputePipelineInstance const* GetComputePipeline(ShaderLibraryVersion const& version,
			ShaderInfo const& shader, castl::string const& kernel);
#ifdef CA_SHADER_LIFETIME_PROBES
		uint32_t ShaderPipelineMask(uint64_t versionId);
		bool RunBufferViewProbe(unsigned op);
		static CRenderBackend* FreshViewProbeBackend(cacore::IModuleManager* modules, CRenderBackend* dispose);
#endif

		bool DeviceInited() const
		{
			return !(m_Device == nullptr);
		}

		template<typename T, typename...TArgs>
		static void InitObj(T* inoutObj, TArgs&...Args)
		{
			static_assert(CanInit<T, TArgs...>, "Type T Not Initializable");
			inoutObj->Init(castl::forward<TArgs>(Args)...);
		}

		template<typename T>
		struct SubObjectDefaultDeleter {
			void operator()(T* deleteObject)
			{
				if constexpr (CanRelease<T>)
				{
					deleteObject->Release();
				}
				delete deleteObject;
			}
		};

		template<typename T, typename...TArgs>
		castl::shared_ptr<T> NewSubObject_Shared(TArgs&&...Args) {
			static_assert(castl::is_constructible_v<T, RenderBackend_D3D12*> || castl::is_constructible_v<T, RenderBackend_D3D12*, TArgs...>
				, "Type T Not Compatible To D3D12SubObject");
			if constexpr (castl::is_constructible_v<T, RenderBackend_D3D12*, TArgs...>)
			{
				castl::shared_ptr<T> newSubObject = castl::shared_ptr<T>{ new T(this, castl::forward<TArgs>(Args)...), SubObjectDefaultDeleter<T>{} };
				if constexpr (CanInit<T>)
				{
					newSubObject->Init();
				}
				return newSubObject;
			}
			else
			{
				castl::shared_ptr<T> newSubObject = castl::shared_ptr<T>{ new T(this), SubObjectDefaultDeleter<T>{} };
				static_assert(CanInit<T, TArgs...>);
				if constexpr (CanInit<T, TArgs...>)
				{
					newSubObject->Init(castl::forward<TArgs>(Args)...);
				}
				return newSubObject;
			}
		};

		ShaderFileInfo const* GetShaderFileInfo(ShaderInfo const& shaderInfo, ShaderLibraryVersion const& version) const;

		ShaderSetData GetShaderCodes(ShaderInfo const& shaderInfo, ShaderLibraryVersion const& version,
			castl::string_view kernel = {}) const;

		HRESULT WaitGraphQueue(EGPUQueueType consumer, EGPUQueueType producer, uint64_t value);
		void OnDeviceInit(castl::function<void()>const& callback);

		CPUDescriptorAllocatorSet& GetCommonDescriptorAllocatorSet() {
			return *m_DescriptorAllocatorSet;
		}
		// Graph recording is serialized with allocator-set replacement by the submission gate.
		std::shared_ptr<CPUDescriptorAllocatorSet> RetainCommonDescriptorAllocatorSet() const {
			return m_DescriptorAllocatorSet;
		}
	private:
		void InitBackend(cacore::IModuleManager* pModuleManager, bool registerSharedServices);
		bool m_RegistersSharedServices = false;
		friend class D3D12GPUGraphExecutor;
		ExternalTextureCapabilities QueryExternalTextures() const override;
		bool ClaimExternalTextures(GPUGraph const& graph) const;
		GraphSubmissionResult ExecuteGraphDeferred(TaskScheduler* scheduler,
			castl::shared_ptr<GPUGraph> const& graph) override;
		GPUWaitStatus WaitGraphPoints(GPUCompletionSet const& points, uint64_t timeoutNs) override;
		GraphSubmissionResult ExecuteGraphInternal(TaskScheduler* scheduler,
			castl::shared_ptr<GPUGraph> const& graph, bool deferred);
		GPUFrameManager::PFrameContext AcquireGraphSlot(bool deferred,
			std::unique_lock<std::recursive_mutex>& gate);
		void SignalGraphQueues(FrameContext& frame, GraphSubmissionResult& result);
		GraphSubmissionResult ExecuteGraphTracked(TaskScheduler* scheduler,
			castl::shared_ptr<GPUGraph> const& graph) override;
		void AfterDeviceInit();

		// editor-window-panel（⑩）：Readback(Backbuffer) 的登记实现（返回等待 Present 前捕获的 token）。
		std::unique_ptr<IReadbackToken> BeginBackbufferReadback(ImageHandle const& image, std::span<uint8_t> dst);
		std::mutex m_BackbufferReadbackMutex;
		std::unordered_map<WindowContext*, std::shared_ptr<D3D12BackbufferReadbackState>> m_BackbufferReadbacks;


		castl::shared_list<D3D12SubobjectBase*> m_PendingInitializeObjects;
		castl::shared_list<castl::function<void()>> m_PendingDeviceInitCallbacks;
		ComPtr<IDXGIFactory4>		m_Factory = nullptr;
		ComPtr<ID3D12Device>		m_Device = nullptr;
		ComPtr<IDXGIAdapter1>		m_Adapter = nullptr;
		ComPtr<ID3D12CommandQueue>	m_CommandQueue = nullptr;
		ComPtr<ID3D12CommandQueue>	m_ComputeQueue = nullptr;

		gpu_memory::Ledger m_MemoryStats;
		std::shared_ptr<PersistentBufferPool> m_BufferPool;
		MemoryManager m_MemoryManager;
		ca_io::IOManager* p_IOManager;
		resource_management::ResourceManagingSystem* p_ResourceManager;
		resource_management::ResourceImportingSystem* p_ResourceImporter;

		castl::unordered_map<castl::shared_ptr<cawindow::IWindow>, castl::shared_ptr<WindowContext>> m_WindowContexts;


		D3D12ShaderResourceImporter m_ShaderResourceImporter;
		SamplerManager m_SamplerManager;
		// Accessed under the graph submission lock. A mount id is unique to
		// this backend across all library names, including A -> B -> A.
		struct ShaderPipelines
		{
			ShaderPipelines(RenderBackend_D3D12* backend, ShaderLibraryVersion const& version)
				: generation(version), roots(backend), raster(backend), compute(backend) {}
			std::weak_ptr<ShaderLibraryGeneration const> generation;
			RootSignatureManager roots;
			GPUPipelineManager raster;
			GPUComputePipelineManager compute;
		};
		std::unordered_map<uint64_t, ShaderPipelines> m_ShaderPipelines;
		ShaderPipelines& GetShaderPipelines(ShaderLibraryVersion const& version);
		void CollectShaderPipelines();

		std::shared_ptr<CPUDescriptorAllocatorSet> m_DescriptorAllocatorSet;

		GPUFrameManager m_GPUFrameManager;
		GraphError m_GraphExecutionFailure = GraphError::None;
		bool m_GraphClosing = false;
		uint64_t m_GraphGeneration = 0;
		std::recursive_mutex m_GraphSubmissionMutex;
		std::vector<castl::weak_ptr<D3DImageObject>> m_LiveTextures;
		std::unique_ptr<IGPUGraphTiming> m_FailedGraphTiming;
		// Multiple async readbacks may be in flight; quarantine every failed readback
		// independently until the existing shutdown drain so earlier holds are never overwritten.
		struct BufferReadbackHold
		{
			castl::shared_ptr<GPUBuffer> source;
			castl::shared_ptr<GPUTexture> sourceImage;
			GPUResource staging;
			ComPtr<ID3D12CommandAllocator> allocator;
			ComPtr<ID3D12GraphicsCommandList7> commands;
			ComPtr<ID3D12Fence> fence;
		};
		std::vector<BufferReadbackHold> m_FailedBufferReadbacks;
		std::vector<std::weak_ptr<D3D12AsyncReadbackState>> m_InFlightReadbacks;
		void DrainInFlightReadbacksLocked() noexcept;
		void RegisterAsyncReadback(std::shared_ptr<D3D12AsyncReadbackState> const& state);
		void QuarantineReadbackWaitFailure(BufferReadbackHold&& flight, void const* objId, bool isBuffer);
		friend struct D3D12AsyncReadbackState;

		castl::atomic<uint64_t> m_ResourceVersion = 1;
		// vulkan-gpu-queries（任务 2.1）：计时执行的单调编号（不是引擎帧号，见 design D2）。
		uint64_t m_TimingSubmissionCounter = 0;
		uint32_t m_BackendGeneration = 0;
	};
	
}
