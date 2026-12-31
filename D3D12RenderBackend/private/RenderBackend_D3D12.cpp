#include <Utils/BackendProbes.h>
#include "ResourceManagment/BufferAudit.h"
#include <GraphSubmissionProbe.h>
#include <ShaderGraphValidation.h>
#include "D3D12Includes.h"
#include "D3D12Debug.h"
#include "RenderBackend_D3D12.h"
#include "WebRenderSpike/D3D12WebRenderSpike.h"
#include <ResourceManagment/D3DImageObject.h>
#include <ResourceManagment/D3DBufferObject.h>
#include <ResourceManagment/PersistentBufferPool.h>
#include <ResourceManagment/GPUResourceStates.h>
#include <ResourceManagment/MemoryDiagnostics.inl>
#include <Utils/InterfaceTranslation.h>
#include <ShaderLibrary/D3D12ShaderStruct.h>
#include <GPUGraph/GPUGraphExecutor.h>
#include <GPUGraph/D3D12GPUTiming.h>
#include <chrono>
#include <cstddef>
#include <memory>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <unordered_set>
#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>

#if defined(_WIN32)
extern "C" __declspec(dllexport) void InstallGraphSubmissionProbe(graph_probe::Sink sink)
{
	graph_probe::sink = sink;
}
extern "C" __declspec(dllexport) void InstallGraphAnnotations(graph_probe::Annotate annotate)
{
	graph_probe::annotate = annotate;
}
#endif

GRAPH_DEPENDENCY_PROBE_EXPORT()

#if defined(CA_SHADER_LIFETIME_PROBES)
// Observe the actual allocation outside of the tester's measured creation loop.
extern "C" __declspec(dllexport) uint64_t TestPersistentBufferInfo(graphics_backend::CRenderBackend* backend,
	graphics_backend::GPUBuffer const* buffer, unsigned query) noexcept
{
	using namespace graphics_backend;
	if (!backend) return 0;
	switch (query)
	{
	case 0: return static_cast<RenderBackend_D3D12*>(backend)->BufferPoolingEnabled();
	case 1: return !(MemoryManager::PrimaryFlags & D3D12MA::ALLOCATOR_FLAG_DONT_USE_TIGHT_ALIGNMENT);
	case 2: return static_cast<D3DBufferObject const*>(buffer)->Storage().identity;
	case 3: return static_cast<D3DBufferObject const*>(buffer)->IsPooled();
	case 4: return gs_trace::bufferBarriers.load();
	case 5: return gs_trace::queueWaits.load();
	default: return 0;
	}
}

extern "C" __declspec(dllexport) bool TestBufferViews(graphics_backend::CRenderBackend* backend, unsigned op) noexcept
{
	try
	{
		return backend && static_cast<graphics_backend::RenderBackend_D3D12*>(backend)->RunBufferViewProbe(op);
	}
	catch (...) { return false; }
}

extern "C" __declspec(dllexport) graphics_backend::CRenderBackend* TestFreshViewBackend(
	cacore::IModuleManager* modules, graphics_backend::CRenderBackend* dispose) noexcept
{
	try
	{
		return graphics_backend::RenderBackend_D3D12::FreshViewProbeBackend(modules, dispose);
	}
	catch (...) { return nullptr; }
}

#include <ResourceManagment/BufferRangeProbe.inc>

extern "C" __declspec(dllexport) bool TestPhysicalBuffersCreate(graphics_backend::CRenderBackend* backend,
	castl::shared_ptr<graphics_backend::GPUBuffer>* a, castl::shared_ptr<graphics_backend::GPUBuffer>* b) noexcept
{
	try
	{
		return backend && a && b && static_cast<graphics_backend::RenderBackend_D3D12*>(backend)->CreatePhysicalProbeBuffers(*a, *b);
	}
	catch (...) { return false; }
}

extern "C" __declspec(dllexport) bool TestGraphResourceReuse(graphics_backend::CRenderBackend* backend) noexcept
{
	using namespace graphics_backend;
	if (!backend) return false;
	try
	{
		if (!CheckBufferRanges()) return false;
		auto* app = static_cast<RenderBackend_D3D12*>(backend);
		auto const desc = GPUBufferDescriptor::Create(1,80);
		auto const flags = EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst | EBufferUsage::eDataSrc;
		auto first = app->CreateGPUBuffer(desc, flags);
		auto second = app->CreateGPUBuffer(desc, flags);
		auto* a = static_cast<D3DBufferObject*>(first.get());
		auto* b = static_cast<D3DBufferObject*>(second.get());
		auto const separate = a && b && a->GetGPUResource().GetResource() != b->GetGPUResource().GetResource()
			&& a->Storage().identity != b->Storage().identity && a->SliceGeneration() != b->SliceGeneration()
			&& a->Storage().deviceGeneration == b->Storage().deviceGeneration && !a->Range().base && !b->Range().base;
		if (!separate) return false;
		alignas(D3DBufferObject) std::byte storage[sizeof(D3DBufferObject)];
		auto construct = [&](uint64_t generation) {
			auto resource = app->GetMemoryManager().AllocGPUResource(
				GetResourceDescFromGPUBufferDescriptor(desc, flags), D3D12_HEAP_TYPE_DEFAULT, std::nullopt);
			auto physical = std::make_shared<BufferStorage>(generation, std::move(resource));
			auto destroy = [](D3DBufferObject* buffer) { std::destroy_at(buffer); };
			return std::unique_ptr<D3DBufferObject, decltype(destroy)>(
				std::construct_at(reinterpret_cast<D3DBufferObject*>(storage), app, desc,
					std::move(physical), BufferRange::Whole(80)), destroy);
		};
		auto const generation = NextGraphGeneration();
		auto old = construct(generation);
		auto const identity = reinterpret_cast<uintptr_t>(old.get());
		auto const previousStorage = old->Storage().identity;
		auto const previousSlice = old->SliceGeneration();
		auto point = [identity](uint64_t gen, EGPUQueueType queue, uint64_t value) {
			GPUCompletionSet set;
			set.owner = identity;
			set.generation = gen;
			set.Add({queue, value});
			return set;
		};
		constexpr auto direct = EGPUQueueType::eDirect;
		constexpr auto compute = EGPUQueueType::eCompute;
		auto const oldDirect = point(generation, direct, 9);
		old->GraphAccess().Publish(false, oldDirect);
		old->GraphAccess().Publish(false, point(generation, compute, 7));
		old->GraphAccess().Publish(false, point(generation, direct, 4));
		auto const dependencies = old->GraphAccess().Dependencies(true);
		auto const bothReaders = dependencies.Value(direct) == 9 && dependencies.Value(compute) == 7
			&& !dependencies.Value(EGPUQueueType::eCopy) && old->GraphAccess().Dependencies(false).Empty();
		auto state = ResourceState::InitializedState();
		state.resourceUsage = EResourceUsage::eShaderResource;
		state.queueTypes = EGPUQueueType::eCompute;
		old->ApplyResourceState(state);
		auto const dirty = old->GetResourceState() == state;
		a->ApplyResourceState(state);
		a->GraphAccess().Publish(true, oldDirect);
		auto const isolated = a->GetResourceState() == state && !a->GraphAccess().Dependencies(true).Empty()
			&& b->GetResourceState() == ResourceState::InitializedState() && b->GraphAccess().Dependencies(true).Empty();
		old.reset();
		auto const nextGeneration = NextGraphGeneration();
		auto recreated = construct(nextGeneration);
		auto const nextIdentity = reinterpret_cast<uintptr_t>(recreated.get());
		auto const fresh = previousStorage != recreated->Storage().identity && previousSlice != recreated->SliceGeneration()
			&& recreated->Storage().deviceGeneration == nextGeneration;
		GS_EVENT("buffer_storage separate=%u isolated=%u fresh=%u", unsigned(separate), unsigned(isolated), unsigned(fresh));
		if (!isolated || !fresh) return false;
		auto const resetAccess = recreated->GraphAccess().Dependencies(true).Empty();
		auto const resetState = recreated->GetResourceState() == ResourceState::InitializedState();
		recreated->GraphAccess().Publish(false, point(nextGeneration, direct, 9));
		bool rejected = false;
		try
		{
			recreated->GraphAccess().Publish(false, oldDirect);
		}
		catch (std::invalid_argument const&)
		{
			rejected = true;
		}
		auto const current = recreated->GraphAccess().Dependencies(true);
		auto const cleanGeneration = current.owner == nextIdentity && current.generation == nextGeneration
			&& current.Value(direct) == 9 && !current.Value(compute);
		GS_EVENT("lifetime_reuse old=%llu next=%llu old_gen=%llu next_gen=%llu direct=%llu compute=%llu readers=%u dirty=%u reset_access=%u reset_state=%u stale_rejected=%u clean_generation=%u",
			gs_trace::id(identity), gs_trace::id(nextIdentity), gs_trace::id(generation), gs_trace::id(nextGeneration),
			gs_trace::id(dependencies.Value(direct)), gs_trace::id(dependencies.Value(compute)), unsigned(bothReaders),
			unsigned(dirty), unsigned(resetAccess), unsigned(resetState), unsigned(rejected), unsigned(cleanGeneration));
		return identity == nextIdentity && bothReaders && dirty && resetAccess && resetState && rejected && cleanGeneration;
	}
	catch (...)
	{
		return false;
	}
}
#endif

#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
namespace
{
	thread_local graphics_backend::GraphSubmissionResult g_OrdinaryGraphResult;
}

extern "C" __declspec(dllexport) void TestOrdinaryGraphResult(graphics_backend::GraphSubmissionResult* out) noexcept
{
	if (out) *out = g_OrdinaryGraphResult;
}
#endif

#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
namespace
{
	std::mutex g_TestGraphGateMutex;
	graphics_backend::CRenderBackend* g_TestGraphGateOwner = nullptr;
	Microsoft::WRL::ComPtr<ID3D12Fence> g_TestGraphGateFence;
}

extern "C" __declspec(dllexport) bool TestGraphQueueGate(graphics_backend::CRenderBackend* backend, int action) noexcept
{
	try
	{
#ifndef NDEBUG
		if (action == 4)
		{
			if (!backend) return false;
			graphics_backend::g_FailNextBorrowedGraphWait = true;
			return true;
		}
#endif
		std::lock_guard lock(g_TestGraphGateMutex);
		if (action == 0 || action == 3)
		{
			if (!backend || g_TestGraphGateFence) return false;
			auto* native = static_cast<graphics_backend::RenderBackend_D3D12*>(backend);
			auto const device = native->GetDevice();
			auto const queue = action == 3 ? native->GetComputeQueue() : native->GetDirectQueue();
			Microsoft::WRL::ComPtr<ID3D12Fence> fence;
			if (!device || !queue || FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
			auto const hr = queue->Wait(fence.Get(), 1);
			GS_EVENT("gate action=0 q=%u fence=%llu value=1 ok=%u",
				static_cast<unsigned>(action == 3 ? EGPUQueueType::eCompute
					: EGPUQueueType::eDirect), gs_trace::id(fence.Get()), unsigned(SUCCEEDED(hr)));
			if (FAILED(hr)) return false;
			g_TestGraphGateOwner = backend;
			g_TestGraphGateFence = std::move(fence);
			return true;
		}
		if (backend != g_TestGraphGateOwner || !g_TestGraphGateFence) return false;
		if (action == 1)
		{
			auto const hr = g_TestGraphGateFence->Signal(1);
			GS_EVENT("gate action=1 fence=%llu value=1 ok=%u", gs_trace::id(g_TestGraphGateFence.Get()), unsigned(SUCCEEDED(hr)));
			return SUCCEEDED(hr);
		}
		if (action == 2)
		{
			// The test drains the backend before releasing the queue's gate fence.
			if (g_TestGraphGateFence->GetCompletedValue() == 0) return false;
			GS_EVENT("gate action=2 fence=%llu value=1 ok=1", gs_trace::id(g_TestGraphGateFence.Get()));
			g_TestGraphGateFence.Reset();
			g_TestGraphGateOwner = nullptr;
			return true;
		}
	}
	catch (...) {}
	return false;
}
#endif

#ifdef CA_SHADER_LIFETIME_PROBES
extern "C" __declspec(dllexport) uint32_t TestShaderPipelineMask(
	graphics_backend::CRenderBackend* backend, uint64_t versionId) noexcept
{
	try
	{
		if (backend) return static_cast<graphics_backend::RenderBackend_D3D12*>(backend)->ShaderPipelineMask(versionId);
	}
	catch (...) {}
	return UINT32_MAX;
}
#endif

namespace graphics_backend
{
	namespace
	{
		// editor-web-render-spike 2.1（修订）：渲染原型的非绑定面实例。D3D12 模块每个进程只有一个
		// CRenderBackend 实例（`CA_MODULE_INSTANCE` 只登记一次），所以登记状态放文件作用域静态量，
		// **不去改被 CodeGen 解析的 `RenderBackend_D3D12.h`**（往那里加 include/继承会改 CodeGen 的
		// 解析形态，实测直接让保真守卫拒绝整轮生成）。
		std::unique_ptr<D3D12WebRenderSpikeProvider> g_WebRenderSpikeProvider;
		cacore::IModuleManager* g_WebRenderSpikeModuleManager = nullptr;


	}

	void GetHardwareAdapter(
		IDXGIFactory1* pFactory,
		IDXGIAdapter1** ppAdapter,
		bool requestHighPerformanceAdapter = true)
	{
		*ppAdapter = nullptr;

		ComPtr<IDXGIAdapter1> adapter;

		ComPtr<IDXGIFactory6> factory6;
		if (SUCCEEDED(pFactory->QueryInterface(IID_PPV_ARGS(&factory6))))
		{
			for (
				UINT adapterIndex = 0;
				SUCCEEDED(factory6->EnumAdapterByGpuPreference(
					adapterIndex,
					requestHighPerformanceAdapter == true ? DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE : DXGI_GPU_PREFERENCE_UNSPECIFIED,
					IID_PPV_ARGS(&adapter)));
					++adapterIndex)
			{
				DXGI_ADAPTER_DESC1 desc;
				adapter->GetDesc1(&desc);

				if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
				{
					// Don't select the Basic Render Driver adapter.
					// If you want a software adapter, pass in "/warp" on the command line.
					continue;
				}

				// Check to see whether the adapter supports Direct3D 12, but don't create the
				// actual device yet.
				if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, _uuidof(ID3D12Device), nullptr)))
				{
					break;
				}
			}
		}

		if (adapter.Get() == nullptr)
		{
			for (UINT adapterIndex = 0; SUCCEEDED(pFactory->EnumAdapters1(adapterIndex, &adapter)); ++adapterIndex)
			{
				DXGI_ADAPTER_DESC1 desc;
				adapter->GetDesc1(&desc);

				if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
				{
					// Don't select the Basic Render Driver adapter.
					// If you want a software adapter, pass in "/warp" on the command line.
					continue;
				}

				// Check to see whether the adapter supports Direct3D 12, but don't create the
				// actual device yet.
				if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, _uuidof(ID3D12Device), nullptr)))
				{
					break;
				}
			}
		}

		if (adapter.Get() == nullptr)
		{
			//Fall back to software adapter
			for (UINT adapterIndex = 0; SUCCEEDED(pFactory->EnumAdapters1(adapterIndex, &adapter)); ++adapterIndex)
			{
				DXGI_ADAPTER_DESC1 desc;
				adapter->GetDesc1(&desc);
				if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
				{
					if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, _uuidof(ID3D12Device), nullptr)))
					{
						break;
					}
				}
			}
		}

		*ppAdapter = adapter.Detach();
	}

	RenderBackend_D3D12::RenderBackend_D3D12() :
		ShaderLibraryMounts("d3d12"), m_PendingInitializeObjects()
		, m_MemoryManager(this)
		, m_SamplerManager(this)
		, m_DescriptorAllocatorSet(std::make_shared<CPUDescriptorAllocatorSet>(this))
		, p_IOManager(nullptr)
		, p_ResourceImporter(nullptr)
		, p_ResourceManager(nullptr)
		, m_GPUFrameManager(this)
	{
	}

	void RenderBackend_D3D12::Init(cacore::IModuleManager* pModuleManager)
	{
		InitBackend(pModuleManager, true);
	}

	void RenderBackend_D3D12::InitBackend(cacore::IModuleManager* pModuleManager, bool registerSharedServices)
	{
		std::lock_guard gate(m_GraphSubmissionMutex);
		m_RegistersSharedServices = registerSharedServices;
		m_MemoryStats.Open("d3d12");
		auto memoryMutation = m_MemoryStats.Mutate();
		if (!m_DescriptorAllocatorSet) m_DescriptorAllocatorSet = std::make_shared<CPUDescriptorAllocatorSet>(this);
		if (registerSharedServices) caprof::Bind(pModuleManager->GetInstance<caprof::IRuntime>());
		m_ShaderResourceImporter.SetCompiler(pModuleManager->GetInstance<ShaderCompilerSlang::IShaderCompilerManager>());
		p_IOManager = pModuleManager->GetInstance<ca_io::IOManager>();
		p_ResourceManager = pModuleManager->GetInstance<resource_management::ResourceManagingSystem>();
		p_ResourceImporter = pModuleManager->GetInstance<resource_management::ResourceImportingSystem>();
		if (registerSharedServices) p_ResourceImporter->AddImporter(&m_ShaderResourceImporter);

		UINT dxgiFactoryFlags = 0;

#if D3D12_RENDER_BACKEND_DEBUG
		// Enable the debug layer (requires the Graphics Tools "optional feature").
		// NOTE: Enabling the debug layer after device creation will invalidate the active device.
		{
			ComPtr<ID3D12Debug> debugController;
			if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
			{
				debugController->EnableDebugLayer();

				// Enable additional debug layers.
				dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
			}
		}
#endif

		//ComPtr<IDXGIFactory4> factory;
		ThrowIfFailed(CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&m_Factory)));

		GetHardwareAdapter(m_Factory.Get(), &m_Adapter);

		ThrowIfFailed(D3D12CreateDevice(
			m_Adapter.Get(),
			D3D_FEATURE_LEVEL_11_0,
			IID_PPV_ARGS(&m_Device)
		));

		D3D12_COMMAND_QUEUE_DESC queueDesc = {};
		queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
		queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		ThrowIfFailed(m_Device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_CommandQueue)));

		queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
		ThrowIfFailed(m_Device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_ComputeQueue)));

		m_GraphGeneration = NextGraphGeneration();
		m_BufferPool = std::make_shared<PersistentBufferPool>(m_GraphGeneration);
		m_GraphExecutionFailure = GraphError::None;
		m_GraphClosing = false;
		AfterDeviceInit();

		// editor-web-render-spike 2.1：把非绑定面的共享纹理适配器按实例名 "WebRenderSpike" 登记一次。
		// 适配器持有本后端指针（转发到同一设备/队列），测试用
		// `GetInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"))` 取到它。
		// **登记只发生在本 .cpp**：被 CodeGen 解析的 `RenderBackend_D3D12.h` 不含新接口的 include/继承。
		// 两个模块共用这个历史入口，保留先注册的提供者。
		if (registerSharedServices && pModuleManager->GetInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike")) == nullptr)
		{
			g_WebRenderSpikeProvider = std::make_unique<D3D12WebRenderSpikeProvider>(this);
			g_WebRenderSpikeModuleManager = pModuleManager;
			pModuleManager->AddInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"),
				g_WebRenderSpikeProvider.get());
		}


	}

	void RenderBackend_D3D12::Release()
	{
		m_MemoryStats.Close();
		{
			std::lock_guard gate(m_GraphSubmissionMutex);
			m_GraphClosing = true;
		}
		// editor-web-render-spike 2.1：先注销/销毁非绑定面适配器 —— 它持有的纹理助手持设备/队列的 COM
		// 引用，必须早于下面把 m_Device / m_CommandQueue 置空；同时避免模块管理器的注册表里留悬空指针。
		if (m_RegistersSharedServices && g_WebRenderSpikeModuleManager != nullptr)
		{
			auto* current = g_WebRenderSpikeModuleManager->GetInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"));
			if (current == g_WebRenderSpikeProvider.get())
				g_WebRenderSpikeModuleManager->RemoveInstance<IWebRenderSpikeProvider>(CANAME("WebRenderSpike"));
			g_WebRenderSpikeModuleManager = nullptr;
			g_WebRenderSpikeProvider.reset();
		}

		// D7: flush both queues (signal + wait) BEFORE releasing frame contexts and
		// swapchains. The last Present is queued AFTER the frame's Signal
		// (GPUGraphExecutor.cpp:2241→2245), so FrameContext::GPUWaitIdle (which waits the
		// frame fence) does NOT cover the present — destroying a swapchain while its present
		// is still in flight makes the D3D12 debug layer report that a resource was destroyed
		// while GPU work still references it. WaitIdle
		// signals a fresh value after the present and waits for it.
		if (!m_Device)
		{
			return;
		}
		try
		{
			WaitIdle();
		}
		catch (...)
		{
			if (SUCCEEDED(m_Device->GetDeviceRemovedReason())) throw;
		}
		std::lock_guard gate(m_GraphSubmissionMutex);
		m_GraphClosing = true;
		DrainInFlightReadbacksLocked();
		m_FailedGraphTiming.reset();
		for (auto const& held : m_FailedBufferReadbacks)
		{
			if (held.source)
				GS_EVENT("readback_release obj=%llu", gs_trace::id(held.source.get()));
		}
		m_FailedBufferReadbacks.clear();
		m_GPUFrameManager.Release();
		m_BufferPool.reset();
		for (auto const& texture : m_LiveTextures)
			if (auto live = texture.lock()) live->Release();
		m_LiveTextures.clear();

		// D7: release window contexts (swapchain + backbuffers) while the device and the
		// descriptor-allocator heaps are still alive — safe now that the queues (incl. the
		// last present) are flushed. Clearing the map destroys each WindowContext cleanly.
		m_WindowContexts.clear();

		m_SamplerManager.Release();
		m_ShaderPipelines.clear();
		m_DescriptorAllocatorSet.reset();
		m_MemoryManager.Release();

		m_CommandQueue = nullptr;
		m_ComputeQueue = nullptr;
		m_Device = nullptr;
		m_Adapter = nullptr;
		m_Factory = nullptr;
	}

	static void AppendMemoryDomain(gpu_memory::Snapshot& snapshot, std::string const& allocator,
		char const* segment, D3D12MA::Statistics const& statistics, D3D12MA::DetailedStatistics const* details)
	{
		gpu_memory::Domain domain;
		domain.allocator = allocator;
		domain.domain = segment;
		domain.source = details ? "d3d12ma-calculate-statistics" : "d3d12ma-get-budget";
		domain.blocks = statistics.BlockCount;
		domain.capacity = statistics.BlockBytes;
		domain.allocations = statistics.AllocationCount;
		domain.allocated = statistics.AllocationBytes;
		if (details)
		{
			domain.ranges = details->UnusedRangeCount;
			domain.largest = details->UnusedRangeSizeMax;
		}
		else domain.rangeReason = "not-requested";
		snapshot.domains.push_back(std::move(domain));
	}

	gpu_memory::Snapshot RenderBackend_D3D12::CaptureMemory(gpu_memory::Mode mode, std::string_view phase) noexcept
	{
		return m_MemoryStats.Capture(mode, phase, [this](gpu_memory::Snapshot& snapshot) {
			std::vector<std::pair<uint64_t, D3D12MA::Allocator*>> allocators;
			IDXGIAdapter1* adapter = nullptr;
			{
				std::unique_lock gate(m_GraphSubmissionMutex, std::try_to_lock);
				if (!gate)
				{
					snapshot.status = gpu_memory::Status::Changed;
					snapshot.reason = "submission-busy";
					return;
				}
				auto* primary = m_MemoryManager.GetAllocator().Get();
				if (!m_Device || !m_Adapter || !primary || FAILED(m_Device->GetDeviceRemovedReason()))
				{
					snapshot.status = gpu_memory::Status::Failed;
					snapshot.reason = "device-or-allocator-unavailable";
					return;
				}
				adapter = m_Adapter.Get();
				allocators.emplace_back(0, primary);
				m_GPUFrameManager.ReadMemoryContexts(snapshot, allocators);
				if (m_BufferPool) m_BufferPool->Capture(snapshot);
			}
			// Close waits for this capture before any of the pointers above can be
			// invalidated. Allocators synchronize their own queries. The ledger
			// rejects a read overlapped by a resource mutation after gate release.
			std::unordered_set<D3D12MA::Allocator*> visited;
			char const* const segmentNames[] = { "local", "non-local" };
			for (auto const& [slot, allocator] : allocators)
			{
				if (!allocator)
				{
					snapshot.status = gpu_memory::Status::Incomplete;
					snapshot.reason = "slot-allocator-unavailable";
					return;
				}
				if (!visited.insert(allocator).second) continue;
				const std::string name = slot == 0 ? "main" : "slot-" + std::to_string(slot);
				if (snapshot.mode == gpu_memory::Mode::Detailed)
				{
					D3D12MA::TotalStatistics statistics{};
					allocator->CalculateStatistics(&statistics);
					for (size_t i = 0; i < 2; ++i)
					{
						auto const& segment = statistics.MemorySegmentGroup[i];
						AppendMemoryDomain(snapshot, name, segmentNames[i], segment.Stats, &segment);
					}
				}
				else
				{
					D3D12MA::Budget budgets[2]{};
					allocator->GetBudget(&budgets[0], &budgets[1]);
					for (size_t i = 0; i < 2; ++i)
						AppendMemoryDomain(snapshot, name, segmentNames[i], budgets[i].Stats, nullptr);
				}
			}

			ComPtr<IDXGIAdapter3> budgetAdapter;
			const auto queryInterface = adapter->QueryInterface(IID_PPV_ARGS(&budgetAdapter));
			const bool unifiedMemory = allocators.front().second->IsUMA();
			for (size_t i = 0; i < 2; ++i)
			{
				gpu_memory::Budget budget;
				budget.domain = segmentNames[i];
				budget.source = "dxgi-query-video-memory-info-node-0";
				DXGI_QUERY_VIDEO_MEMORY_INFO information{};
				if (i == 1 && unifiedMemory) budget.reason = "non-local-segment-not-applicable-on-uma";
				else if (FAILED(queryInterface)) budget.reason = "dxgi-adapter3-unavailable";
				else if (FAILED(budgetAdapter->QueryVideoMemoryInfo(0,
					static_cast<DXGI_MEMORY_SEGMENT_GROUP>(i), &information)))
					budget.reason = "dxgi-query-video-memory-info-failed";
				else
				{
					budget.usage = information.CurrentUsage;
					budget.budget = information.Budget;
				}
				snapshot.budgets.push_back(std::move(budget));
			}
			snapshot.gaps = { "swapchain-owned-images", "driver-and-implicit-objects",
				"web-render-spike-resources", "borrowed-external-physical-bytes",
				"d3d12ma-explicit-heap-dedication-unavailable" };
		});
	}

	void RenderBackend_D3D12::WaitIdle()
	{
		std::unique_lock gate(m_GraphSubmissionMutex);
		if (!m_Device) return;
		graph_probe::Span idle(CA_GRAPH_STAGE("idle"));
		auto const generation = m_GraphGeneration;
		// Snapshot windows already marked closed before SubmitDrain so WaitDrain covers
		// every Present submitted to them.
		std::vector<castl::shared_ptr<cawindow::IWindow>> closedCandidates;
		for (auto const& [win, ctx] : m_WindowContexts)
		{
			if (win && win->WindowShouldClose())
				closedCandidates.push_back(win);
		}
		auto const wait = m_GPUFrameManager.SubmitDrain();
		gate.unlock();
		GPUFrameManager::WaitDrain(wait);
		gate.lock();
		if (m_Device && m_GraphGeneration == generation)
		{
			auto memoryMutation = m_MemoryStats.Mutate();
			m_GPUFrameManager.Collect();
			CollectShaderPipelines();
			for (auto const& win : closedCandidates)
			{
				auto itr = m_WindowContexts.find(win);
				if (itr != m_WindowContexts.end() && itr->first && itr->first->WindowShouldClose())
				{
					// GPU drain has completed; erasing releases SwapChain/backbuffers via ~WindowContext.
					m_WindowContexts.erase(itr);
				}
			}
		}
	}

	RenderBackend_D3D12::~RenderBackend_D3D12()
	{
		Release();
		if (m_RegistersSharedServices) caprof::Bind(nullptr);
	}

	castl::shared_ptr<WindowHandle> RenderBackend_D3D12::GetWindowHandle(castl::shared_ptr<cawindow::IWindow> window)
	{
		std::lock_guard gate(m_GraphSubmissionMutex);
		auto found = m_WindowContexts.find(window);
		if (found != m_WindowContexts.end())
		{
			return found->second;
		}
		castl::shared_ptr<WindowContext> newHandle = castl::make_shared<WindowContext>(this, window);
		RegisterResource(*newHandle, ETextureAccessTypeFlags(ETextureAccessType::eRT));
		m_WindowContexts.insert(castl::make_pair(window, newHandle));
		return newHandle;
	}

	bool RenderBackend_D3D12::AnyWindowRunning()
	{
		std::lock_guard gate(m_GraphSubmissionMutex);
		return !m_WindowContexts.empty();
	}

	void RenderBackend_D3D12::CleanupWindowHandles()
	{
		bool needWait = false;
		for(auto& pair : m_WindowContexts)
		{
			if(pair.first->WindowShouldClose() || pair.second->NeedResize())
			{
				needWait = true;
				break;
			}
		}
		if (!needWait)
		{
			return;
		}

		{
			graph_probe::Span wait(CA_GRAPH_STAGE("resizeWait"));
			m_GPUFrameManager.WaitIdle();
		}
		auto itr = m_WindowContexts.begin();
		while(itr != m_WindowContexts.end())
		{
			if (itr->first->WindowShouldClose())
			{
				itr = m_WindowContexts.erase(itr);
			}
			else
			{
				itr->second->CheckResize();
				++itr;
			}
		}
	}

	//void RenderBackend_D3D12::ScheduleGPUFrame(TaskScheduler* scheduler, GPUFrame const& gpuFrame)
	//{
	//	GPUFrameManager::PFrameContext frameContext = m_GPUFrameManager.AquireFrameContext();
	//	auto pGraph = gpuFrame.pGraph;
	//	D3D12GPUGraphExecutor executor(this);
	//	executor.CompileAndExecute(*pGraph.get(), std::move(frameContext));
	//	CleanupWindowHandles();
	//}

	void RenderBackend_D3D12::ExecuteGraph(TaskScheduler* scheduler
		, castl::shared_ptr<GPUGraph> const& graph)
	{
		// The compiled graph and its upload/descriptor storage belong to the
		// acquired frame context until all submitted queues retire.
		auto const result = ExecuteGraphDeferred(scheduler, graph);
		if (result.Failed() && result.status != GraphStatus::Rejected)
			CA_LOG_ERR("D3D12 graph failed with error {}", static_cast<unsigned>(result.error));
	}

	GraphSubmissionResult RenderBackend_D3D12::ExecuteGraphTracked(TaskScheduler* scheduler
		, castl::shared_ptr<GPUGraph> const& graph)
	{
		return ExecuteGraphInternal(scheduler, graph, false);
	}

	GraphSubmissionResult RenderBackend_D3D12::ExecuteGraphDeferred(TaskScheduler* scheduler
		, castl::shared_ptr<GPUGraph> const& graph)
	{
		auto const result = ExecuteGraphInternal(scheduler, graph, true);
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		g_OrdinaryGraphResult = result;
#endif
		return result;
	}

	GPUWaitStatus RenderBackend_D3D12::WaitGraphPoints(GPUCompletionSet const& points, uint64_t timeoutNs)
	{
		std::unique_lock gate(m_GraphSubmissionMutex);
		if (points.Empty() && points.owner == 0 && points.generation == 0)
			return GPUWaitStatus::Complete;
		if (!m_Device || points.owner != reinterpret_cast<uintptr_t>(this)
			|| points.generation != m_GraphGeneration || !m_GPUFrameManager.Contains(points))
			return GPUWaitStatus::Invalid;
		if (FAILED(m_Device->GetDeviceRemovedReason())) return GPUWaitStatus::DeviceLost;
		auto const wait = m_GPUFrameManager.Snapshot(points);
		gate.unlock();
		auto const status = GPUFrameManager::WaitPoints(wait, timeoutNs);
		GS_EVENT("poll direct=%llu compute=%llu gen=%llu status=%u timeout=%llu",
			gs_trace::id(points.Value(EGPUQueueType::eDirect)), gs_trace::id(points.Value(EGPUQueueType::eCompute)),
			gs_trace::id(points.generation), static_cast<unsigned>(status), gs_trace::id(timeoutNs));
		return status;
	}

	HRESULT RenderBackend_D3D12::WaitGraphQueue(EGPUQueueType consumer, EGPUQueueType producer, uint64_t value)
	{
		return m_GPUFrameManager.QueueWait(consumer, producer, value);
	}

	void RenderBackend_D3D12::SignalGraphQueues(FrameContext& frame, GraphSubmissionResult& result)
	{
		m_GPUFrameManager.Signal(frame, result);
	}

	bool RenderBackend_D3D12::ClaimExternalTextures(GPUGraph const& graph) const
	{
		if (!ClaimBorrowedTextures(graph)) return false;
		for (auto const& pass : graph.GetDataTransfers())
			for (auto const& transfer : pass.m_ExternalTextureTransfers)
			{
				if (!transfer.source.adapterLuid) return false;
				if (!transfer.target.IsValid()) continue;
				auto texture = transfer.target.GetExternalManagedTexture();
				if (!std::any_of(m_LiveTextures.begin(), m_LiveTextures.end(), [&](auto const& weak) {
					auto native = weak.lock();
					return native && native.get() == texture.get() && native->CanReceiveTransfer() && native->GetGPUResource().GetResource();
				})) return false;
			}
		return true;
	}

	// WaitPoints runs without the submission lock. Never interpret an old
	// fence result against the device that happens to own the lock now.
	static constexpr GraphError ClassifySlotWait(GPUWaitStatus status, bool live, bool closing,
		uint64_t expected, uint64_t current)
	{
		if (!live || closing || expected != current) return GraphError::Acquire;
		switch (status)
		{
		case GPUWaitStatus::Complete: return GraphError::None;
		case GPUWaitStatus::Timeout: return GraphError::Timeout;
		case GPUWaitStatus::DeviceLost: return GraphError::DeviceLost;
		default: return GraphError::Wait;
		}
	}

	GPUFrameManager::PFrameContext RenderBackend_D3D12::AcquireGraphSlot(bool deferred,
		std::unique_lock<std::recursive_mutex>& gate)
	{
		// A submission also maintains completed work in the other pool.
		// Run once even when acquiring the next slot needs a timed retry.
		m_GPUFrameManager.MaintainCompleted();
		if (!m_ShaderPipelines.empty()) CollectShaderPipelines();
		using namespace std::chrono;
		auto const deadline = steady_clock::now() + seconds(10);
		auto const generation = m_GraphGeneration;
		for (;;)
		{
			D3D12FenceWait target;
			auto context = deferred ? m_GPUFrameManager.TryAcquireDeferred(target)
				: m_GPUFrameManager.TryAcquireSync(target);
			if (context) return context;
			auto const remaining = duration_cast<nanoseconds>(deadline - steady_clock::now()).count();
			if (remaining <= 0) ThrowIfFailed(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
			gate.unlock();
			GPUWaitStatus status;
			{
				graph_probe::Span contextWait(CA_GRAPH_STAGE("contextWait"));
				graph_probe::Span wait(CA_GRAPH_STAGE("slotWait"));
				GS_EVENT("slotwait phase=0");
				status = GPUFrameManager::WaitPoints(target, static_cast<uint64_t>(remaining));
				GS_EVENT("slotwait phase=1 status=%u", static_cast<unsigned>(status));
			}
			gate.lock();
			auto const error = ClassifySlotWait(status, m_Device.Get() != nullptr, m_GraphClosing,
				generation, m_GraphGeneration);
			if (error == GraphError::Acquire) return context; // empty, stale admission
			if (error == GraphError::Timeout) ThrowIfFailed(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
			if (error == GraphError::DeviceLost) ThrowIfFailed(DXGI_ERROR_DEVICE_REMOVED);
			if (error != GraphError::None || m_GraphExecutionFailure != GraphError::None) ThrowIfFailed(E_FAIL);
			ThrowIfFailed(m_Device->GetDeviceRemovedReason());
		}
	}

	GraphSubmissionResult RenderBackend_D3D12::ExecuteGraphInternal(TaskScheduler* scheduler
		, castl::shared_ptr<GPUGraph> const& graph, bool deferred)
	{
		(void)scheduler;
		GraphSubmissionResult result;
		if (!graph)
		{
			result.Fail(GraphError::Validation);
			return result;
		}

		std::unique_lock gate(m_GraphSubmissionMutex);
#ifdef CA_SHADER_LIFETIME_PROBES
		gs_trace::generation.store(m_GraphGeneration);
		if (buffer_audit::Get().run && !gs_trace::enabled()) ++gs_trace::execution;
#endif
		GS_BEGIN("device=%llu gen=%llu slot=0 graph=%llu deferred=%u",
			gs_trace::id(m_Device.Get()), gs_trace::id(m_GraphGeneration), gs_trace::id(graph.get()), unsigned(deferred));
		IV_EVENT("interval_scope version=1");
#ifdef CA_SHADER_LIFETIME_PROBES
		if (gs_trace::enabled() && m_Device && gs_trace::execution.load() == 1)
		{
			auto const id = m_Device->GetAdapterLuid();
			GS_EVENT("adapter low=%u high=%u", unsigned(id.LowPart), unsigned(id.HighPart));
		}
		struct TraceEnd
		{
			GraphSubmissionResult const& result;
			~TraceEnd()
			{
				GS_EVENT("end status=%u error=%u direct=%llu compute=%llu",
					static_cast<unsigned>(result.status), static_cast<unsigned>(result.error),
					gs_trace::id(result.points.Value(EGPUQueueType::eDirect)),
					gs_trace::id(result.points.Value(EGPUQueueType::eCompute)));
			}
		} const traceEnd{result};
#endif
		auto memoryMutation = m_MemoryStats.Mutate();
		graph_probe::Span call(graph_probe::Role(graph), graph.get());
		graph_probe::Span phase(CA_GRAPH_STAGE("validate"));
		GraphError operation = GraphError::Unknown;
		bool executorStarted = false;
		try
		{
			if (!m_Device || m_GraphClosing)
			{
				result.Fail(GraphError::Acquire);
				return result;
			}
			ThrowIfFailed(m_Device->GetDeviceRemovedReason());
			if (m_GraphExecutionFailure != GraphError::None)
			{
				result.Fail(m_GraphExecutionFailure);
				if (result.status != GraphStatus::DeviceLost) result.status = GraphStatus::Rejected;
				return result;
			}
			if (!ValidateShaderGraph(this, *graph))
			{
				result.Fail(GraphError::Validation);
				return result;
			}
			if (graph->GetGraphStages().empty() && graph->GetFinalizePass().isEmpty())
			{
				result.status = GraphStatus::Empty;
				return result;
			}
			bool const borrowed = HasBorrowedTextures(*graph);
			if (borrowed && !ClaimExternalTextures(*graph))
			{
				result.Fail(GraphError::Validation);
				return result;
			}

			operation = GraphError::Acquire;
			// A transfer-only borrow has no swapchain interaction. Avoid a
			// device-wide resize drain on behalf of an unrelated window.
			if (!borrowed || graph->HasPresentation() || std::any_of(graph->GetRenderPasses().begin(),
				graph->GetRenderPasses().end(), [](RenderPass const& pass) {
					auto const& attachments = pass.GetAttachments();
					return std::any_of(attachments.begin(), attachments.end(), [](ImageHandle const& image) {
						return image.GetType() == ImageHandle::ImageType::Backbuffer;
					});
				}))
				CleanupWindowHandles();
			phase.Next(CA_GRAPH_STAGE("slot"));
			operation = GraphError::Wait;
			auto frameContext = AcquireGraphSlot(deferred || borrowed, gate);
			if (!frameContext)
			{
				result.Fail(GraphError::Acquire);
				return result;
			}
			GS_EVENT("slot slot=%llu", gs_trace::id(frameContext.get()));
			result.points.owner = reinterpret_cast<uintptr_t>(this);
			result.points.generation = m_GraphGeneration;
			result.deferred = deferred && !borrowed;
			operation = GraphError::Acquire;
			frameContext->RetainGraph(graph);
			phase.Next(CA_GRAPH_STAGE("setup"));
			D3D12GPUGraphExecutor executor(this);
			operation = GraphError::Unknown;
			executorStarted = true;
			phase.Next(CA_GRAPH_STAGE("executor"));
			executor.CompileAndExecute(*graph, std::move(frameContext), result);
			phase.Next(CA_GRAPH_STAGE("release"));
			executor.Release();
			ThrowIfFailed(m_Device->GetDeviceRemovedReason());
		}
		catch (HrException const& error)
		{
			HRESULT const hr = error.Error();
			CA_LOG_ERR("D3D12 graph HRESULT {:#x}", static_cast<uint32_t>(hr));
			if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET
				|| (m_Device && FAILED(m_Device->GetDeviceRemovedReason())))
				result.Fail(GraphError::DeviceLost);
			else if (hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT))
				result.Fail(GraphError::Timeout);
			else
				result.Fail(operation);
		}
		catch (std::exception const& error)
		{
			CA_LOG_ERR("D3D12 graph execution: {}", error.what());
			result.Fail(GraphError::Unknown);
		}
		catch (...)
		{
			result.Fail(GraphError::Unknown);
		}

		if (m_Device && FAILED(m_Device->GetDeviceRemovedReason()))
			result.Fail(GraphError::DeviceLost);
		if (!result.Failed())
		{
			result.status = result.submissions ? GraphStatus::Success : GraphStatus::Empty;
			if (result.deferred && !result.points.Empty() && result.submittedMask == result.signaledMask)
				graph_probe::Span submitted(CA_GRAPH_STAGE("deferredSubmit"));
		}
		else if (result.error == GraphError::DeviceLost || (executorStarted && result.error != GraphError::Present
			&& (result.submissions != 0 || result.error == GraphError::Signal || result.error == GraphError::Wait)))
		{
			m_GraphExecutionFailure = result.error;
			m_BufferPool->Seal();
		}
		return result;
	}

	// vulkan-gpu-queries（能力 `gpu-graph-timing`）任务 2.1：D3D12 的逐 pass GPU 计时。
	// 能力按队列查询：队列存在且能报出非零时间戳频率即视为支持（design D4/D7）。
	GPUTimingCapabilities RenderBackend_D3D12::GetTimingCapabilities(EGPUQueueType queue) const
	{
		if (!m_Device)
		{
			return GPUTimingCapabilities{};
		}
		ComPtr<ID3D12CommandQueue> pQueue;
		if (queue == EGPUQueueType::eDirect)
		{
			pQueue = m_CommandQueue;
		}
		else if (queue == EGPUQueueType::eCompute)
		{
			pQueue = m_ComputeQueue;
		}
		if (!pQueue)
		{
			return GPUTimingCapabilities{};
		}
		UINT64 frequency = 0;
		if (FAILED(pQueue->GetTimestampFrequency(&frequency)) || frequency == 0)
		{
			return GPUTimingCapabilities{};
		}
		GPUTimingCapabilities result{};
		result.passTimestamps = true;
		return result;
	}

	namespace
	{
		std::atomic<uint32_t> s_D3D12BackendGeneration{ 0 };

		uint64_t D3D12TicksToNanoseconds(uint64_t ticks, uint64_t frequency) noexcept
		{
			if (frequency == 0) return 0;
			uint64_t const sec = ticks / frequency;
			uint64_t const rem = ticks % frequency;
			return sec * 1000000000ull + (rem * 1000000000ull) / frequency;
		}
	}

	GPUBackendIdentity RenderBackend_D3D12::GetBackendIdentity() const
	{
		GPUBackendIdentity id{};
		id.instanceId = reinterpret_cast<uint64_t>(this);
		if (m_BackendGeneration == 0)
		{
			const_cast<RenderBackend_D3D12*>(this)->m_BackendGeneration =
				s_D3D12BackendGeneration.fetch_add(1u, std::memory_order_relaxed) + 1u;
		}
		id.generation = m_BackendGeneration;
		id.backendName = "d3d12";
		return id;
	}

	GPUClockCalibrationSample RenderBackend_D3D12::SampleClockCalibration(EGPUQueueType queue)
	{
		GPUClockCalibrationSample sample{};
		sample.queue = queue;
		sample.valid = false;
		if (!m_Device)
		{
			sample.unavailableReason = "device_uninitialized";
			return sample;
		}
		ComPtr<ID3D12CommandQueue> pQueue;
		if (queue == EGPUQueueType::eDirect)
		{
			pQueue = m_CommandQueue;
		}
		else if (queue == EGPUQueueType::eCompute)
		{
			pQueue = m_ComputeQueue;
		}
		if (!pQueue)
		{
			sample.unavailableReason = "queue_unavailable";
			return sample;
		}
		UINT64 gpuFreq = 0;
		if (FAILED(pQueue->GetTimestampFrequency(&gpuFreq)) || gpuFreq == 0)
		{
			sample.unavailableReason = "timestamp_frequency_unavailable";
			return sample;
		}
		LARGE_INTEGER qpcFreq{};
		if (!::QueryPerformanceFrequency(&qpcFreq) || qpcFreq.QuadPart <= 0)
		{
			sample.unavailableReason = "qpc_frequency_unavailable";
			return sample;
		}
		uint64_t const cpuFreq = static_cast<uint64_t>(qpcFreq.QuadPart);

		LARGE_INTEGER qpcBefore{};
		LARGE_INTEGER qpcAfter{};
		UINT64 gpuTick = 0;
		UINT64 cpuTick = 0;
		::QueryPerformanceCounter(&qpcBefore);
		HRESULT const hr = pQueue->GetClockCalibration(&gpuTick, &cpuTick);
		::QueryPerformanceCounter(&qpcAfter);
		if (FAILED(hr) || cpuTick == 0)
		{
			sample.unavailableReason = "d3d12_get_clock_calibration_failed";
			return sample;
		}

		uint64_t const beforeNs = D3D12TicksToNanoseconds(
			qpcBefore.QuadPart > 0 ? static_cast<uint64_t>(qpcBefore.QuadPart) : 0ull, cpuFreq);
		uint64_t const afterNs = D3D12TicksToNanoseconds(
			qpcAfter.QuadPart > 0 ? static_cast<uint64_t>(qpcAfter.QuadPart) : 0ull, cpuFreq);
		uint64_t const cpuNs = D3D12TicksToNanoseconds(cpuTick, cpuFreq);
		uint64_t const gpuNs = D3D12TicksToNanoseconds(gpuTick, gpuFreq);
		constexpr uint64_t kHalfValidityWindowNs = 10000000000ull; // +/- 10s drift validity window

		sample.valid = true;
		sample.cpuTimestampNs = cpuNs;
		sample.gpuTimestampNs = gpuNs;
		sample.maxDeviationNs = (afterNs >= beforeNs) ? (afterNs - beforeNs) : 0ull;
		sample.validRangeBeginCpuNs = (cpuNs > kHalfValidityWindowNs) ? (cpuNs - kHalfValidityWindowNs) : 0ull;
		sample.validRangeEndCpuNs = cpuNs + kHalfValidityWindowNs;
		sample.unavailableReason.clear();
		return sample;
	}

	std::unique_ptr<IGPUGraphTiming> RenderBackend_D3D12::ExecuteGraphTimed(
		TaskScheduler* scheduler
		, castl::shared_ptr<GPUGraph> const& graph)
	{
		(void)scheduler;
		std::unique_lock gate(m_GraphSubmissionMutex);
		auto memoryMutation = m_MemoryStats.Mutate();
		if (!graph)
		{
			CA_LOG_ERR("RenderBackend_D3D12::ExecuteGraphTimed: 图为空，无法计时");
			return nullptr;
		}

		if (!m_Device || m_GraphClosing || m_GraphExecutionFailure != GraphError::None
			|| FAILED(m_Device->GetDeviceRemovedReason())) return nullptr;
		if (!ValidateShaderGraph(this, *graph)) return nullptr;

		// 结果对象自己持有查询堆 / 回读缓冲 / fence（design D5），执行器返回即析构也不影响它。
		auto pTiming = D3D12GPUTiming::Create(this, *graph.get(), ++m_TimingSubmissionCounter);
		if (!pTiming)
		{
			// 具体原因（哪个队列不支持 / 哪次分配失败）已由 D3D12GPUTiming::Create 记录。
			return nullptr;
		}

		bool const borrowed = HasBorrowedTextures(*graph);
		if (borrowed && !ClaimExternalTextures(*graph)) return nullptr;

		CleanupWindowHandles();

		GPUFrameManager::PFrameContext frameContext;
		try
		{
			frameContext = AcquireGraphSlot(borrowed, gate);
			if (!frameContext) return nullptr;
		}
		catch (HrException const& error)
		{
			if (error.Error() == DXGI_ERROR_DEVICE_REMOVED || error.Error() == DXGI_ERROR_DEVICE_RESET
				|| FAILED(m_Device->GetDeviceRemovedReason()))
			{
				m_GraphExecutionFailure = GraphError::DeviceLost;
				m_BufferPool->Seal();
			}
			return nullptr;
		}
		D3D12GPUGraphExecutor executor(this);
		executor.SetTimingRecorder(pTiming.get());
		GraphSubmissionResult result;
		result.points.owner = reinterpret_cast<uintptr_t>(this);
		result.points.generation = m_GraphGeneration;
		frameContext->RetainGraph(graph);
		try
		{
			executor.CompileAndExecute(*graph, std::move(frameContext), result);
			executor.Release();
		}
		catch (std::invalid_argument const& error)
		{
			CA_LOG_ERR("D3D12 timed graph validation: {}", error.what());
			result.Fail(result.submissions ? GraphError::Submit : GraphError::Validation);
		}
		catch (...)
		{
			result.Fail(GraphError::Unknown);
		}
		if (FAILED(m_Device->GetDeviceRemovedReason()))
			result.Fail(GraphError::DeviceLost);
		if (result.Failed())
		{
			if (result.submissions || result.error == GraphError::DeviceLost
				|| result.error == GraphError::Signal || result.error == GraphError::Wait)
			{
				m_GraphExecutionFailure = result.error;
				m_BufferPool->Seal();
				m_FailedGraphTiming = std::move(pTiming);
			}
			return nullptr;
		}

		// 提交之后在两条队列上给本对象自己的 fence 发信号，再等待并读取（design D7）。
		try
		{
			pTiming->SignalAfterExecution(this);
			if (pTiming->Finish(this)) return pTiming;
			return nullptr;
		}
		catch (HrException const& error)
		{
			CA_LOG_ERR("D3D12 timing fence failed with HRESULT {}", static_cast<unsigned>(error.Error()));
		}
		m_GraphExecutionFailure = FAILED(m_Device->GetDeviceRemovedReason()) ? GraphError::DeviceLost : GraphError::Signal;
		m_BufferPool->Seal();
		m_FailedGraphTiming = std::move(pTiming);
		return nullptr;
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	bool RenderBackend_D3D12::BufferPoolingEnabled() const
	{
		return m_BufferPool && m_BufferPool->Enabled();
	}

	bool CheckPhysicalBufferCases();
	bool RenderBackend_D3D12::CreatePhysicalProbeBuffers(castl::shared_ptr<GPUBuffer>& a, castl::shared_ptr<GPUBuffer>& b)
	{
		std::lock_guard gate(m_GraphSubmissionMutex);
		if (!m_Device || m_GraphClosing || !CheckPhysicalBufferCases()) return false;
		for (auto status : { GPUWaitStatus::Complete, GPUWaitStatus::DeviceLost, GPUWaitStatus::Timeout, GPUWaitStatus::Failed })
		{
			if (ClassifySlotWait(status, false, false, 1, 1) != GraphError::Acquire
				|| ClassifySlotWait(status, true, true, 1, 1) != GraphError::Acquire
				|| ClassifySlotWait(status, true, false, 1, 2) != GraphError::Acquire) return false;
		}
		if (ClassifySlotWait(GPUWaitStatus::Complete, true, false, 1, 1) != GraphError::None
			|| ClassifySlotWait(GPUWaitStatus::Timeout, true, false, 1, 1) != GraphError::Timeout
			|| ClassifySlotWait(GPUWaitStatus::DeviceLost, true, false, 1, 1) != GraphError::DeviceLost
			|| ClassifySlotWait(GPUWaitStatus::Failed, true, false, 1, 1) != GraphError::Wait) return false;
		GS_EVENT("slot_generation stale=12 live=4");
		auto const usage = EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess
			| EBufferUsage::eDataSrc | EBufferUsage::eDataDst;
		auto resource = m_MemoryManager.AllocGPUResource(GetResourceDescFromGPUBufferDescriptor({8,4}, usage),
			D3D12_HEAP_TYPE_DEFAULT, std::nullopt);
		auto storage = std::make_shared<BufferStorage>(m_GraphGeneration, std::move(resource));
		auto make = [&](uint64_t base) {
			auto result = castl::make_shared<D3DBufferObject>(this, GPUBufferDescriptor{4,4}, storage, BufferRange{base,16,16});
			RegisterResource(*result, usage);
			return result;
		};
		a = make(0);
		b = make(16);
		return true;
	}
#endif

	castl::shared_ptr<GPUBuffer> RenderBackend_D3D12::CreateGPUBuffer(GPUBufferDescriptor const& descriptor, EBufferUsageFlags usageFlags)
	{
		std::lock_guard gate(m_GraphSubmissionMutex);
		if (!m_Device || m_GraphClosing) return nullptr;
		auto memoryMutation = m_MemoryStats.Mutate();
#ifdef CA_SHADER_LIFETIME_PROBES
		auto const request = m_BufferPool->Begin(descriptor, usageFlags);
		auto const started = std::chrono::steady_clock::now();
		auto elapsed = [&]() { return std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now() - started).count(); };
#endif
		PersistentBufferPool::Attempt attempt;
		try
		{
			auto result = m_BufferPool->TryCreate(*this, descriptor, usageFlags, attempt);
			if (!result)
			{
				auto const resourceDesc = GetResourceDescFromGPUBufferDescriptor(descriptor, usageFlags);
				attempt.stage = "dedicated_allocation";
#ifdef CA_SHADER_LIFETIME_PROBES
				m_BufferPool->BeforeNativeAllocation(request, false);
#endif
				auto resource = m_MemoryManager.AllocGPUResource(resourceDesc, D3D12_HEAP_TYPE_DEFAULT, resourceDesc.Width);
				attempt.stage = "dedicated_object";
				auto storage = std::make_shared<BufferStorage>(m_GraphGeneration, std::move(resource));
				result = castl::make_shared<D3DBufferObject>(this, descriptor, std::move(storage),
					BufferRange::Whole(resourceDesc.Width));
			}
			attempt.stage = "registration";
			RegisterResource(*result, usageFlags);
#ifdef CA_SHADER_LIFETIME_PROBES
			m_BufferPool->Observe(request, *result, usageFlags, attempt.reason, elapsed());
#endif
			return result;
		}
		catch (...)
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			m_BufferPool->Failed(request, attempt, elapsed());
#endif
			throw;
		}
	}



	ExternalTextureCapabilities RenderBackend_D3D12::QueryExternalTextures() const
	{
		DXGI_ADAPTER_DESC1 adapter{};
		if (!m_Device || !m_Adapter || FAILED(m_Adapter->GetDesc1(&adapter))) return {};
		auto const luid = m_Device->GetAdapterLuid();
		return { true, adapter.VendorId, adapter.DeviceId,
			(uint64_t(uint32_t(luid.HighPart)) << 32) | luid.LowPart };
	}

	castl::shared_ptr<GPUTexture> RenderBackend_D3D12::CreateGPUTexture(GPUTextureDescriptor const& inDescriptor, ETextureAccessTypeFlags accessType)
	{
		std::lock_guard gate(m_GraphSubmissionMutex);
		if (!m_Device || m_GraphClosing) return nullptr;
		if (!inDescriptor.width || !inDescriptor.height || !inDescriptor.layers || !inDescriptor.mipLevels ||
			inDescriptor.layers > UINT16_MAX || inDescriptor.mipLevels > UINT16_MAX ||
			(inDescriptor.textureType == ETextureType::e1D && (inDescriptor.height != 1u || inDescriptor.layers != 1u)) ||
			(inDescriptor.textureType == ETextureType::e2D && inDescriptor.layers != 1u) ||
			(inDescriptor.textureType == ETextureType::eCubeMap && (inDescriptor.layers != 6u || inDescriptor.width != inDescriptor.height)))
		{
			CA_LOG_ERR("D3D12 CreateGPUTexture: rejected invalid texture descriptor type={} {}x{}x{} mips={}",
				int(inDescriptor.textureType), inDescriptor.width, inDescriptor.height, inDescriptor.layers, inDescriptor.mipLevels);
			return nullptr;
		}
		auto memoryMutation = m_MemoryStats.Mutate();
		castl::shared_ptr<D3DImageObject> result = castl::make_shared<D3DImageObject>(this);
		D3D12_RESOURCE_DESC resourceDesc = GetResourceDescFromTextureDescriptor(inDescriptor, accessType);
		GPUResource resource = m_MemoryManager.AllocGPUResource(resourceDesc, D3D12_HEAP_TYPE_DEFAULT, std::nullopt);
		result->SetDescriptor(inDescriptor);
		result->SetGPUResource(castl::move(resource));
		result->SetSubmissionOwner(result, m_DescriptorAllocatorSet, accessType);
		RegisterResource(*result, accessType);
		std::erase_if(m_LiveTextures, [](auto const& weak) { return weak.expired(); });
		m_LiveTextures.emplace_back(result);
		return result;
	}

	castl::shared_ptr<ShaderStruct> RenderBackend_D3D12::CreateShaderStruct(cacore::NameHash const& structType)
	{
		auto ref = ShaderReference::Parse(structType.Get());
		auto version = AcquireShaderLibrary(ref.library);
		if (!version) return nullptr;
		auto layout = ResolveShaderLayoutAt(version, ref.entry);
		if (layout) return CreateShaderStructAt(layout);
		auto const& structs = FindLibrary(version)->m_ShaderStructs;
		auto found = structs.find(ref.entry);
		if (found == structs.end()) return nullptr;
		auto shaderStruct = NewSubObject_Shared<D3D2ShaderStruct>(&found->second);
		AttachLayout(*shaderStruct, this, ref.library, {}, version);
		return shaderStruct;
	}

	castl::shared_ptr<ShaderStruct> RenderBackend_D3D12::CreateShaderStructAt(ShaderLayoutRef const& layout)
	{
		if (!layout || !OwnsShaderLibrary(layout.generation) || layout.generation->name != layout.library ||
			layout.layout.get() != FindTargetLayoutAt(layout.generation, layout.module))
			throw std::invalid_argument(layout.library + "::" + layout.module + " stale or foreign shader layout");
		auto const& node = layout.Root();
		if (node.kind != "struct" || node.path.starts_with("entries."))
			throw std::invalid_argument(node.path + " not a parameter type");
		auto const* library = FindLibrary(layout.generation);
		auto module = std::filesystem::path(layout.module).replace_extension();
		auto const& structs = library->m_ShaderFiles.at(module).reflectionData.m_ShaderStructs;
		auto found = structs.find(node.typeName.c_str());
		if (found == structs.end()) throw std::invalid_argument(node.path + " is not a published shader block");
		auto const* pData = &found->second;
		auto shaderStruct = NewSubObject_Shared<D3D2ShaderStruct>(pData);
		AttachLayout(*shaderStruct, this, layout.library, layout);
		return shaderStruct;
	}

	// csharp-render-shader-constants 任务 1.1：未命中返回空指针且不打断。直接读公开段的两张表，
	// 与上面的 `CreateShaderStruct` 用同一条路径（同一个资源名、同一张表）。
	ShaderCompilerSlang::ShaderStructData const* RenderBackend_D3D12::FindShaderStructData(
		cacore::NameHash const& structType)
	{
		auto ref = ShaderReference::Parse(structType.Get());
		auto version = AcquireShaderLibrary(ref.library);
		auto* library = FindLibrary(version);
		if (!library) return nullptr;
		auto found = library->m_ShaderStructs.find(ref.entry);
		return found == library->m_ShaderStructs.end() ? nullptr : StableStruct(version, &found->second);
	}

	ShaderCompilerSlang::ShaderStructData const* RenderBackend_D3D12::FindShaderRootStructData(
		cacore::PathHash const& shaderPath)
	{
		auto ref = ShaderReference::Parse(shaderPath.Get());
		auto version = AcquireShaderLibrary(ref.library);
		auto* library = FindLibrary(version);
		if (!library) return nullptr;
		auto found = library->m_ShaderRootStructs.find(ref.entry);
		return found == library->m_ShaderRootStructs.end() ? nullptr : StableStruct(version, &found->second);
	}

	RenderBackend_D3D12::ShaderPipelines& RenderBackend_D3D12::GetShaderPipelines(ShaderLibraryVersion const& version)
	{
		if (!OwnsShaderLibrary(version)) throw std::invalid_argument("Missing or foreign D3D12 shader version");
		return m_ShaderPipelines.try_emplace(version->id, this, version).first->second;
	}

	ComPtr<ID3D12RootSignature> RenderBackend_D3D12::GetRootSignature(ShaderLibraryVersion const& version,
		ComPtr<ID3DBlob> const& blob)
	{
		return GetShaderPipelines(version).roots.GetRootSignature(blob);
	}

	GPUPipelineInstance const* RenderBackend_D3D12::GetRasterPipeline(ShaderLibraryVersion const& version,
		GPUPipelineStateKey const& key)
	{
		return GetShaderPipelines(version).raster.GetPipelineState(key, version);
	}

	GPUComputePipelineInstance const* RenderBackend_D3D12::GetComputePipeline(ShaderLibraryVersion const& version,
		ShaderInfo const& shader, castl::string const& kernel)
	{
		return GetShaderPipelines(version).compute.GetPipelineState(shader, kernel, version);
	}

	void RenderBackend_D3D12::CollectShaderPipelines()
	{
		// A frame retains the graph and its selected versions until both
		// queues retire. The cache itself must never prolong a generation.
		std::erase_if(m_ShaderPipelines, [](auto const& entry) { return entry.second.generation.expired(); });
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	bool RenderBackend_D3D12::RunBufferViewProbe(unsigned op)
	{
		auto const* mode = std::getenv("CASCADED_VIEW_CASE");
		if (!mode || !*mode) return false;
		std::lock_guard gate(m_GraphSubmissionMutex);
		if (!m_Device || m_GraphClosing || !m_DescriptorAllocatorSet) return false;
		if (op == 1) return D3DBufferObject::ProbeViewInventory(*m_DescriptorAllocatorSet);
		if (op != 2) return false;
		auto buffer = CreateGPUBuffer(GPUBufferDescriptor::Create(64, 4),
			EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eConstantBuffer);
		buffer->SetName("Probe");
		return static_cast<D3DBufferObject*>(buffer.get())->ProbeViewCleanup();
	}

	CRenderBackend* RenderBackend_D3D12::FreshViewProbeBackend(cacore::IModuleManager* modules, CRenderBackend* dispose)
	{
		if (dispose)
		{
			delete static_cast<RenderBackend_D3D12*>(dispose);
			return nullptr;
		}
		auto const* mode = std::getenv("CASCADED_VIEW_CASE");
		if (!modules || !mode || !*mode) return nullptr;
		auto fresh = std::make_unique<RenderBackend_D3D12>();
		fresh->InitBackend(modules, false);
		return fresh.release();
	}

	uint32_t RenderBackend_D3D12::ShaderPipelineMask(uint64_t versionId)
	{
		std::lock_guard gate(m_GraphSubmissionMutex);
		auto it = m_ShaderPipelines.find(versionId);
		if (it == m_ShaderPipelines.end()) return 0;
		return (it->second.raster.HasPipeline() ? 1u : 0u) | (it->second.compute.HasPipeline() ? 2u : 0u);
	}
#endif

	ShaderFileInfo const* RenderBackend_D3D12::GetShaderFileInfo(ShaderInfo const& shaderInfo,
		ShaderLibraryVersion const& version) const
	{
		auto ref = ShaderReference::Parse(shaderInfo.path.Get());
		auto* library = FindLibrary(version);
		if (!library || ref.library != version->name) return nullptr;
		auto found = library->m_ShaderFiles.find(ref.entry);
		return found == library->m_ShaderFiles.end() ? nullptr : &found->second;
	}

	ShaderSetData RenderBackend_D3D12::GetShaderCodes(ShaderInfo const& shaderInfo,
		ShaderLibraryVersion const& version, castl::string_view kernel) const
	{
		ShaderSetData result;
		auto shaderLibrary = FindLibrary(version);
		auto fileInfo = GetShaderFileInfo(shaderInfo, version);
		if (!fileInfo) throw std::runtime_error("Shader not found: " + shaderInfo.path.string());
		result.reflectionData = &fileInfo->reflectionData;
		for (auto& fileInfo : fileInfo->entryPointToShaderProgram)
		{
			auto code = shaderLibrary->GetShaderCode(fileInfo.programHash);

			switch (code->shaderType)
			{
			case ECompileShaderType::eVert:
				result.vertexShader = code->data;
				break;
			case ECompileShaderType::eFrag:
				result.fragmentShader = code->data;
				break;
			case ECompileShaderType::eComp:
				if (kernel.empty() || fileInfo.entryPointName.Get() == kernel)
					result.computeShader = code->data;
				break;
			default:
				break;
			}
			result;
		}
		return result;
	}

	void RenderBackend_D3D12::OnDeviceInit(castl::function<void()>const& callback)
	{
		if (DeviceInited())
		{
			callback();
			return;
		}
		if (!m_PendingDeviceInitCallbacks.push_back_if(callback, [&]()->bool
		{
			return !DeviceInited();
		}))
		{
			CA_ASSERT_BREAK(DeviceInited(), "Device Should Init Here Now!");
			callback();
			return;
		}
	}

	void RenderBackend_D3D12::AfterDeviceInit()
	{
		m_PendingDeviceInitCallbacks.clear([&](auto& callback)
		{
			callback();
		});
	}

	// --- add-render-readback: D3D12 GPU→host readback ---

	// Block host until the GPU has passed `value` on `fence` (used by the synchronous readback).
	static void WaitD3D12Fence(ID3D12Fence* fence, uint64_t value)
	{
		if (fence == nullptr) return;
		HANDLE eventHandle = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		fence->SetEventOnCompletion(value, eventHandle);
		WaitForSingleObject(eventHandle, INFINITE);
		CloseHandle(eventHandle);
	}

	struct D3D12AsyncReadbackState
	{
		std::mutex mutex;
		RenderBackend_D3D12* backend = nullptr;
		ComPtr<ID3D12Device> device;
		ComPtr<ID3D12Fence> fence;
		uint64_t fenceValue = 0;
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList7> cmdList;
		GPUResource staging;
		castl::shared_ptr<GPUTexture> sourceImage;
		castl::shared_ptr<GPUBuffer> sourceBuffer;
		void const* sourceObjId = nullptr;
		std::span<uint8_t> dst;
		uint64_t byteSize = 0;
		bool isImage = false;
		uint32_t width = 0, height = 0, bpp = 0;
		uint64_t srcRowPitch = 0;
		bool filled = false;
		bool failed = false;
		bool released = false;
		bool quarantined = false;
		bool injectWaitFault = false;

		explicit D3D12AsyncReadbackState(RenderBackend_D3D12* owner, std::span<uint8_t> target)
			: backend(owner), staging(owner), dst(target) {}

		~D3D12AsyncReadbackState()
		{
			Reset();
		}

		// Strictly release command list before its allocator, then staging allocation,
		// source strong ref, fence, and device — using ComPtr::Reset() (never raw ->Release()).
		void ReleaseGpuObjectsLocked() noexcept
		{
			cmdList.Reset();
			allocator.Reset();
			staging.Release();
			sourceImage.reset();
			sourceBuffer.reset();
			fence.Reset();
			device.Reset();
		}

		bool IsReady()
		{
			std::lock_guard lock(mutex);
			if (filled) return true;
			if (failed || released || quarantined || !fence) return false;
			uint64_t const completed = fence->GetCompletedValue();
			return completed != UINT64_MAX && completed >= fenceValue;
		}

		void Wait()
		{
			ComPtr<ID3D12Device> localDevice;
			ComPtr<ID3D12Fence> localFence;
			uint64_t localFenceValue = 0;
			bool localInjectFault = false;
			{
				std::lock_guard lock(mutex);
				if (filled || failed || released || quarantined) return;
				localDevice = device;
				localFence = fence;
				localFenceValue = fenceValue;
				localInjectFault = injectWaitFault;
			}

			if (localFence)
			{
				try
				{
					if (localInjectFault) ThrowIfFailed(E_FAIL);
					WaitForGraphFence(localDevice.Get(), localFence.Get(), localFenceValue);
				}
				catch (...)
				{
					RenderBackend_D3D12* owner = nullptr;
					std::optional<RenderBackend_D3D12::BufferReadbackHold> flight;
					void const* objId = nullptr;
					bool isBuf = false;
					{
						std::lock_guard lock(mutex);
						if (released || quarantined) return;
						failed = true;
						quarantined = true;
						owner = backend;
						objId = sourceObjId;
						isBuf = !isImage;
						flight.emplace(RenderBackend_D3D12::BufferReadbackHold{
							std::move(sourceBuffer),
							std::move(sourceImage),
							std::move(staging),
							std::move(allocator),
							std::move(cmdList),
							std::move(fence),
						});
						device.Reset();
					}
					if (owner && flight)
						owner->QuarantineReadbackWaitFailure(std::move(*flight), objId, isBuf);
					return;
				}
			}

			std::lock_guard lock(mutex);
			if (filled || failed || released || quarantined) return;
			ID3D12Resource* readbackRes = staging.GetResource();
			if (!readbackRes)
			{
				CA_LOG_ERR("D3D12ReadbackToken::Wait() missing staging resource");
				failed = true;
				ReleaseGpuObjectsLocked();
				return;
			}
			uint64_t const requiredBytes = isImage ? (uint64_t(width) * bpp * height) : byteSize;
			if (requiredBytes > dst.size())
			{
				CA_LOG_ERR("D3D12ReadbackToken::Wait() dst shrank: {} < {} bytes; skipping write",
					dst.size(), requiredBytes);
				failed = true;
				ReleaseGpuObjectsLocked();
				return;
			}
			UINT8* pData = nullptr;
			HRESULT const mapHr = readbackRes->Map(0, nullptr, reinterpret_cast<void**>(&pData));
			if (FAILED(mapHr) || !pData)
			{
				CA_LOG_ERR("D3D12ReadbackToken::Wait() failed to map staging resource (hr=0x{:08X})",
					static_cast<uint32_t>(mapHr));
				failed = true;
				ReleaseGpuObjectsLocked();
				return;
			}
			if (isImage)
			{
				uint64_t const dstStride = uint64_t(width) * bpp;
				for (uint32_t r = 0; r < height; ++r)
					memcpy(dst.data() + r * dstStride, pData + r * srcRowPitch, static_cast<size_t>(dstStride));
			}
			else
			{
				memcpy(dst.data(), pData, static_cast<size_t>(byteSize));
			}
			readbackRes->Unmap(0, nullptr);
			filled = true;
			ReleaseGpuObjectsLocked();
		}

		void Reset() noexcept
		{
			ComPtr<ID3D12Device> localDevice;
			ComPtr<ID3D12Fence> localFence;
			uint64_t localFenceValue = 0;
			{
				std::lock_guard lock(mutex);
				if (filled || failed || released || quarantined)
				{
					if (!quarantined) ReleaseGpuObjectsLocked();
					return;
				}
				localDevice = device;
				localFence = fence;
				localFenceValue = fenceValue;
			}
			if (localFence && localDevice)
			{
				try
				{
					WaitForGraphFence(localDevice.Get(), localFence.Get(), localFenceValue);
				}
				catch (...)
				{
					// GPU completion could not be confirmed: quarantine in-flight objects until Release()
					// instead of freeing command lists/allocators/staging while GPU may still read/write them.
					RenderBackend_D3D12* owner = nullptr;
					std::optional<RenderBackend_D3D12::BufferReadbackHold> flight;
					void const* objId = nullptr;
					bool isBuf = false;
					{
						std::lock_guard lock(mutex);
						if (released || quarantined) return;
						failed = true;
						quarantined = true;
						owner = backend;
						objId = sourceObjId;
						isBuf = !isImage;
						flight.emplace(RenderBackend_D3D12::BufferReadbackHold{
							std::move(sourceBuffer),
							std::move(sourceImage),
							std::move(staging),
							std::move(allocator),
							std::move(cmdList),
							std::move(fence),
						});
						device.Reset();
					}
					if (owner && flight)
					{
						try { owner->QuarantineReadbackWaitFailure(std::move(*flight), objId, isBuf); }
						catch (...) {}
					}
					return;
				}
			}
			std::lock_guard lock(mutex);
			if (!released && !quarantined)
			{
				released = true;
				ReleaseGpuObjectsLocked();
			}
		}

		// Called by RenderBackend_D3D12::Release() AFTER WaitIdle() under m_GraphSubmissionMutex.
		void DrainOnShutdown() noexcept
		{
			std::lock_guard lock(mutex);
			backend = nullptr;
			if (!released && !quarantined)
			{
				released = true;
				ReleaseGpuObjectsLocked();
			}
		}
	};

	void RenderBackend_D3D12::DrainInFlightReadbacksLocked() noexcept
	{
		for (auto const& weak : m_InFlightReadbacks)
			if (auto state = weak.lock()) state->DrainOnShutdown();
		m_InFlightReadbacks.clear();
	}

	void RenderBackend_D3D12::RegisterAsyncReadback(std::shared_ptr<D3D12AsyncReadbackState> const& state)
	{
		std::erase_if(m_InFlightReadbacks, [](auto const& weak) { return weak.expired(); });
		m_InFlightReadbacks.push_back(state);
	}

	void RenderBackend_D3D12::QuarantineReadbackWaitFailure(BufferReadbackHold&& flight, void const* objId, bool isBuffer)
	{
		std::lock_guard gate(m_GraphSubmissionMutex);
		if (m_GraphClosing || !m_Device)
		{
			flight.commands.Reset();
			flight.allocator.Reset();
			flight.staging.Release();
			flight.source.reset();
			flight.sourceImage.reset();
			flight.fence.Reset();
			return;
		}
		auto& held = m_FailedBufferReadbacks.emplace_back(std::move(flight));
		m_GraphExecutionFailure = FAILED(m_Device->GetDeviceRemovedReason()) ? GraphError::DeviceLost : GraphError::Wait;
		if (isBuffer)
		{
			GS_EVENT("readback_hold obj=%llu wait=1 staging=%llu allocator=%llu commands=%llu fence=%llu",
				gs_trace::id(objId),
				gs_trace::id(held.staging.GetResource()),
				gs_trace::id(held.allocator.Get()),
				gs_trace::id(held.commands.Get()),
				gs_trace::id(held.fence.Get()));
			if (m_BufferPool) m_BufferPool->Seal();
		}
	}

	// D3D12 asynchronous readback token backed by shared state so backend shutdown and
	// token destruction are always safe in any order.
	class D3D12ReadbackToken : public IReadbackToken
	{
	public:
		explicit D3D12ReadbackToken(std::shared_ptr<D3D12AsyncReadbackState> state)
			: m_State(std::move(state)) {}
		~D3D12ReadbackToken() override { Reset(); }

		void Wait() override
		{
			if (m_State) m_State->Wait();
		}

		bool IsReady() const override
		{
			return m_State && m_State->IsReady();
		}

		void Reset() override
		{
			if (m_State) m_State->Reset();
		}

	private:
		std::shared_ptr<D3D12AsyncReadbackState> m_State;
	};

	// --- editor-window-panel（⑩ 展示证明）：D3D12 窗口 backbuffer 呈现前捕获 ---
	//
	// 语义与 Vulkan 对齐：`Readback(Backbuffer)` 只登记请求并返回 token；真正的拷贝在
	// `PresentWindows` 调 `CaptureRequestedBackbuffer`（`IDXGISwapChain::Present` 之前）时完成，
	// dst 是格式原生字节序（D3D12 常见 R8G8B8A8 → RGBA）。
	class D3D12BackbufferReadbackToken : public IReadbackToken
	{
	public:
		D3D12BackbufferReadbackToken(RenderBackend_D3D12* backend, castl::shared_ptr<WindowHandle> window,
			std::shared_ptr<D3D12BackbufferReadbackState> state)
			: m_Backend(backend), m_Window(std::move(window)), m_State(std::move(state))
		{
		}

		~D3D12BackbufferReadbackToken() override { Reset(); }

		void Wait() override
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			while (!m_State->Ready.load())
			{
				if (m_State->Failed.load())
				{
					CA_LOG_ERR("D3D12BackbufferReadbackToken: {}", m_State->Error);
					return;
				}
				if (std::chrono::steady_clock::now() >= deadline)
				{
					CA_LOG_ERR("D3D12BackbufferReadbackToken: 等待 Present 前捕获超时（需要跑一帧含 Present 的图）");
					return;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		}

		bool IsReady() const override { return m_State->Ready.load(); }

		void Reset() override
		{
			if (m_State && !m_State->Ready.load() && m_Backend != nullptr)
			{
				m_Backend->CancelBackbufferReadback(m_State.get());
			}
		}

	private:
		RenderBackend_D3D12* m_Backend = nullptr;
		castl::shared_ptr<WindowHandle> m_Window; // 保活：捕获发生在后续帧的 Present 上
		std::shared_ptr<D3D12BackbufferReadbackState> m_State;
	};

	std::unique_ptr<IReadbackToken> RenderBackend_D3D12::BeginBackbufferReadback(ImageHandle const& image,
		std::span<uint8_t> dst)
	{
		WindowContext* window = image.GetWindowPtr<WindowContext>();
		if (window == nullptr)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(backbuffer) 窗口无效或已释放");
			return nullptr;
		}
		auto const& desc = window->GetBackbufferDescriptor();
		auto format = desc.format;
#if defined(_DEBUG) && !defined(NDEBUG)
		// DXGI has no equivalent surface usage bit. Exercise the existing compact layout gate.
		if (auto flag = std::getenv("CASCADED_READBACK_FORCE_NO_BB_TRANSFER");
		    flag && std::strcmp(flag, "1") == 0 && GetImageByteSize(desc.width, desc.height, format) != 0)
			format = ETextureFormat::E_INVALID;
#endif
		uint64_t byteSize = GetImageByteSize(desc.width, desc.height, format);
		auto const* source = format != desc.format ? "simulation" : "swapchain";
		CA_LOG_INFO("RenderBackend_D3D12: Readback(backbuffer) format={} effective={} bytes={} source={}",
		            int(desc.format), int(format), byteSize, source);
		if (byteSize == 0)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(backbuffer) 被拒绝：格式 {} 不支持紧凑回读 source={}",
			           int(format), source);
			return nullptr;
		}
		if (dst.size() < byteSize)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(backbuffer) dst too small: {} < {} bytes", dst.size(), byteSize);
			return nullptr;
		}
		auto state = std::make_shared<D3D12BackbufferReadbackState>();
		state->Dst = dst;
		{
			std::lock_guard<std::mutex> lock(m_BackbufferReadbackMutex);
			if (m_BackbufferReadbacks.find(window) != m_BackbufferReadbacks.end())
			{
				CA_LOG_ERR("RenderBackend_D3D12: Readback(backbuffer) 该窗口已有未完成的捕获请求");
				return nullptr;
			}
			m_BackbufferReadbacks[window] = state;
		}
		CA_LOG_INFO("RenderBackend_D3D12: 已登记 backbuffer 呈现前捕获（{}x{}，{} 字节）", desc.width, desc.height,
		            byteSize);
		return std::make_unique<D3D12BackbufferReadbackToken>(this, image.GetWindowHandle(), state);
	}

	void RenderBackend_D3D12::CancelBackbufferReadback(D3D12BackbufferReadbackState* state)
	{
		if (state == nullptr)
		{
			return;
		}
		std::lock_guard<std::mutex> lock(m_BackbufferReadbackMutex);
		for (auto it = m_BackbufferReadbacks.begin(); it != m_BackbufferReadbacks.end(); ++it)
		{
			if (it->second.get() == state)
			{
				m_BackbufferReadbacks.erase(it);
				return;
			}
		}
	}

	void RenderBackend_D3D12::CaptureRequestedBackbuffer(WindowContext* window)
	{
		std::shared_ptr<D3D12BackbufferReadbackState> state;
		{
			std::lock_guard<std::mutex> lock(m_BackbufferReadbackMutex);
			auto it = m_BackbufferReadbacks.find(window);
			if (it == m_BackbufferReadbacks.end())
			{
				return;
			}
			state = it->second;
			m_BackbufferReadbacks.erase(it);
		}
		auto fail = [&state](std::string const& reason)
		{
			state->Error = reason;
			state->Failed = true;
			CA_LOG_ERR("RenderBackend_D3D12: backbuffer 呈现前捕获失败：{}", reason);
		};
		if (window == nullptr)
		{
			fail("窗口无效");
			return;
		}
		ID3D12Resource* srcResource = window->GetCurrentBackBufferResource().Get();
		if (srcResource == nullptr)
		{
			fail("当前 backbuffer 资源为空");
			return;
		}
		auto const& desc = window->GetBackbufferDescriptor();
		uint64_t byteSize = GetImageByteSize(desc.width, desc.height, desc.format);
		if (byteSize == 0 || state->Dst.size() < byteSize)
		{
			fail("格式或目标字节数不支持");
			return;
		}
		uint32_t bpp = GetFormatBlockSize(desc.format);
		uint64_t compactRowPitch = (uint64_t)desc.width * bpp;
		D3D12_RESOURCE_DESC srcDesc = srcResource->GetDesc();
		UINT64 totalBytes = 0, rowSize = 0;
		UINT numRows = 0;
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
		m_Device->GetCopyableFootprints(&srcDesc, 0, 1, 0, &footprint, &numRows, &rowSize, &totalBytes);
		GPUResource readback = m_MemoryManager.AllocReadbackStagingBuffer(totalBytes > 0 ? totalBytes : byteSize);
		D3D12MA::Allocation* readbackAlloc = readback.GetAllocation();
		ID3D12Resource* readbackResource = readback.GetResource();
		if (readbackAlloc == nullptr || readbackResource == nullptr)
		{
			fail("READBACK 缓冲区分配失败");
			return;
		}
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList7> cmdList;
		ComPtr<ID3D12Fence> fence;
		if (FAILED(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))
			|| FAILED(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
				IID_PPV_ARGS(&cmdList)))
			|| FAILED(m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
		{
			readback.Release();
			fail("命令分配器/命令列表/围栏创建失败");
			return;
		}
		uint64_t fenceValue = 1;
		ResourceState const& srcState = window->GetCurrentBackBufferResourceState();
		ResourceBarrierUsageStates srcUsages = DetermineResourceBarrierUsageStates(srcState);
		D3D12_TEXTURE_BARRIER toCopy{};
		toCopy.AccessBefore = srcUsages.accessState;
		toCopy.AccessAfter = D3D12_BARRIER_ACCESS_COPY_SOURCE;
		toCopy.SyncBefore = srcUsages.barrierSync;
		toCopy.SyncAfter = D3D12_BARRIER_SYNC_COPY;
		toCopy.LayoutBefore = srcUsages.layoutState;
		toCopy.LayoutAfter = D3D12_BARRIER_LAYOUT_COPY_SOURCE;
		toCopy.pResource = srcResource;
		toCopy.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);
		D3D12_TEXTURE_BARRIER rest{};
		rest.AccessBefore = D3D12_BARRIER_ACCESS_COPY_SOURCE;
		rest.AccessAfter = srcUsages.accessState;
		rest.SyncBefore = D3D12_BARRIER_SYNC_COPY;
		rest.SyncAfter = srcUsages.barrierSync;
		rest.LayoutBefore = D3D12_BARRIER_LAYOUT_COPY_SOURCE;
		rest.LayoutAfter = srcUsages.layoutState;
		rest.pResource = srcResource;
		rest.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);
		CD3DX12_BARRIER_GROUP g1(1, &toCopy);
		cmdList->Barrier(1, &g1);
		D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
		dstLoc.pResource = readbackResource;
		dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		dstLoc.PlacedFootprint = footprint;
		dstLoc.PlacedFootprint.Offset = 0;
		D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
		srcLoc.pResource = srcResource;
		srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		srcLoc.SubresourceIndex = 0;
		cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
		CA_LOG_INFO("RenderBackend_D3D12: backbuffer CopyTextureRegion recorded");
		CD3DX12_BARRIER_GROUP g2(1, &rest);
		cmdList->Barrier(1, &g2);
		cmdList->Close();
		ID3D12CommandList* cmdListRaw = cmdList.Get();
		m_CommandQueue->ExecuteCommandLists(1, &cmdListRaw);
		m_CommandQueue->Signal(fence.Get(), fenceValue);
		WaitD3D12Fence(fence.Get(), fenceValue);
		UINT8* pData = nullptr;
		if (SUCCEEDED(readbackResource->Map(0, nullptr, reinterpret_cast<void**>(&pData))) && pData)
		{
			uint64_t srcStride = footprint.Footprint.RowPitch;
			for (uint32_t r = 0; r < desc.height; ++r)
			{
				memcpy(state->Dst.data() + r * compactRowPitch, pData + r * srcStride,
				       static_cast<size_t>(compactRowPitch));
			}
			readbackResource->Unmap(0, nullptr);
		}
		cmdList.Reset();
		allocator.Reset();
		fence.Reset();
		readback.Release();
		window->ApplyCurrentBackBufferResourceState(srcState);
		state->Ready = true;
		CA_LOG_INFO("RenderBackend_D3D12: backbuffer 呈现前捕获完成（{}x{}，{} 字节）", desc.width, desc.height,
		            byteSize);
	}

	std::unique_ptr<IReadbackToken> RenderBackend_D3D12::Readback(ImageHandle const& image, std::span<uint8_t> dst)
	{
		if (!MatchesResourceOwner(image, this)) return nullptr;
		std::lock_guard gate(m_GraphSubmissionMutex);
		if (m_GraphExecutionFailure != GraphError::None || m_GraphClosing) return nullptr;
		GS_NON_GRAPH_SCOPE();

		// editor-window-panel（⑩ 展示证明）：窗口 backbuffer → 登记"Present 前捕获"，由 PresentWindows 执行。
		if (image.GetType() == ImageHandle::ImageType::Backbuffer)
		{
			return BeginBackbufferReadback(image, dst);
		}
		if (image.GetType() != ImageHandle::ImageType::External)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(image) only supports External resources (got type {}); "
				"graph-internal/backbuffer readback deferred", (int)image.GetType());
			return nullptr;
		}
		D3DImageObject* img = image.GetTexturePtr<D3DImageObject>();
		if (img == nullptr)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(image) null D3DImageObject");
			return nullptr;
		}
		auto const& desc = img->GetDescriptor();
		uint32_t width = desc.width, height = desc.height;
		// Carrier byte size = the single public source (Common.h). Non-zero means "size computable",
		// NOT "readback accepts it" — acceptability is the support set below.
		uint64_t byteSize = GetImageByteSize(width, height, desc.format);
		if (byteSize == 0)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(image) format {} unsupported (no compact layout / compressed / unknown)",
				(int)desc.format);
			return nullptr;
		}
		if (IsDepthStencilFormat(desc.format) && !IsDepthOnlyFormat(desc.format))
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(image) depth-stencil multi-aspect format {} "
				"unsupported (needs aspect/plane selection + row alignment; single-depth accepted)", (int)desc.format);
			return nullptr;
		}
		// Compact block size (internal intermediate) — drives the compact row stride below.
		uint32_t bpp = GetFormatBlockSize(desc.format);
		uint32_t rowPitch = width * bpp;
		if (dst.size() < byteSize)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(image) dst too small: {} < {} bytes", dst.size(), byteSize);
			return nullptr;
		}
		// Subresource narrowing: the copy is hardcoded to subresource 0; anything else would be silently
		// truncated. Only single-mip / single-layer / non-MSAA / 2D is supported.
		// desc.samples is EMultiSampleCount (enum class, e1=0) — compare against e1, never ==1 />1.
		if (desc.mipLevels > 1 || desc.layers > 1
			|| desc.samples != EMultiSampleCount::e1 || desc.textureType != ETextureType::e2D)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(image) only supports single-mip/single-layer/non-MSAA/2D "
				"(got mip={} layer={} samples={} type={})",
				desc.mipLevels, desc.layers, (int)desc.samples, (int)desc.textureType);
			return nullptr;
		}

		ID3D12Resource* srcResource = img->GetGPUResource().GetResource();
		D3D12_RESOURCE_DESC srcDesc = srcResource->GetDesc();

		// READBACK buffer of the footprint size (row pitch 256 / placement 512 aligned by the API).
		UINT64 totalBytes = 0, rowSize = 0; UINT numRows = 0;
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
		m_Device->GetCopyableFootprints(&srcDesc, 0, 1, 0, &footprint, &numRows, &rowSize, &totalBytes);
		GPUResource readback = m_MemoryManager.AllocReadbackStagingBuffer(totalBytes > 0 ? totalBytes : byteSize);
		D3D12MA::Allocation* readbackAlloc = readback.GetAllocation();
		ID3D12Resource* readbackResource = readback.GetResource();
		if (readbackAlloc == nullptr || readbackResource == nullptr)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(image) readback buffer alloc failed");
			return nullptr;
		}

		ResourceState const& srcState = img->GetResourceState();
		auto const consumerQueue = srcState.isComputeQueueLocal() ? EGPUQueueType::eCompute : EGPUQueueType::eDirect;
		auto const commandType = srcState.isComputeQueueLocal() ? D3D12_COMMAND_LIST_TYPE_COMPUTE : D3D12_COMMAND_LIST_TYPE_DIRECT;
		auto const& queue = srcState.isComputeQueueLocal() ? m_ComputeQueue : m_CommandQueue;

		// GPU-side queue synchronization for prior uses (conflict=true because of COPY_SOURCE layout transition).
		auto const deps = img->GraphAccess().Dependencies(true);
		for (auto producer : { EGPUQueueType::eDirect, EGPUQueueType::eCompute })
		{
			if (producer == consumerQueue) continue;
			if (auto const waitVal = deps.Value(producer))
			{
				if (FAILED(m_GPUFrameManager.QueueWait(consumerQueue, producer, waitVal)))
				{
					CA_LOG_ERR("RenderBackend_D3D12: Readback(image) cross-queue GPU wait failed");
					readback.Release();
					return nullptr;
				}
			}
		}

		// One-shot command allocator + command list; reuse GPUFrameManager monotonic queue fence.
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList7> cmdList;
		if (FAILED(m_Device->CreateCommandAllocator(commandType, IID_PPV_ARGS(&allocator)))
			|| FAILED(m_Device->CreateCommandList(0, commandType, allocator.Get(), nullptr, IID_PPV_ARGS(&cmdList))))
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(image) cmd allocator/list creation failed");
			if (readback.GetAllocation()) readback.Release();
			return nullptr;
		}

		// Source → COPY_SOURCE (enhanced barrier, matching the engine's barrier model).
		ResourceBarrierUsageStates srcUsages = DetermineResourceBarrierUsageStates(srcState);
		D3D12_TEXTURE_BARRIER toCopy{};
		toCopy.AccessBefore = srcUsages.accessState;
		toCopy.AccessAfter = D3D12_BARRIER_ACCESS_COPY_SOURCE;
		toCopy.SyncBefore = srcUsages.barrierSync;
		toCopy.SyncAfter = D3D12_BARRIER_SYNC_COPY;
		toCopy.LayoutBefore = srcUsages.queueLocalLayoutState;
		toCopy.LayoutAfter = D3D12_BARRIER_LAYOUT_COPY_SOURCE;
		toCopy.pResource = srcResource;
		toCopy.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);

		D3D12_TEXTURE_BARRIER rest{};
		rest.AccessBefore = D3D12_BARRIER_ACCESS_COPY_SOURCE;
		rest.AccessAfter = srcUsages.accessState;
		rest.SyncBefore = D3D12_BARRIER_SYNC_COPY;
		rest.SyncAfter = srcUsages.barrierSync;
		rest.LayoutBefore = D3D12_BARRIER_LAYOUT_COPY_SOURCE;
		rest.LayoutAfter = srcUsages.queueLocalLayoutState;
		rest.pResource = srcResource;
		rest.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);

		CD3DX12_BARRIER_GROUP g1(1, &toCopy);
		cmdList->Barrier(1, &g1);

		D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
		dstLoc.pResource = readbackResource;
		dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		dstLoc.PlacedFootprint = footprint;
		dstLoc.PlacedFootprint.Offset = 0;
		D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
		srcLoc.pResource = srcResource;
		srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		srcLoc.SubresourceIndex = 0;
		cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

		CD3DX12_BARRIER_GROUP g2(1, &rest);
		cmdList->Barrier(1, &g2);
		if (FAILED(cmdList->Close()))
		{
			cmdList.Reset();
			allocator.Reset();
			readback.Release();
			return nullptr;
		}

		ID3D12CommandList* cmdListRaw = cmdList.Get();
		queue->ExecuteCommandLists(1, &cmdListRaw);

		ComPtr<ID3D12Fence> signalFence;
		uint64_t signalValue = 0;
		GPUCompletionSet completionPoints{};
		if (FAILED(m_GPUFrameManager.SignalQueue(consumerQueue, signalFence, signalValue,
			completionPoints, m_GraphGeneration, reinterpret_cast<uintptr_t>(this))))
		{
			BufferReadbackHold flight{ nullptr, image.GetExternalManagedTexture(), std::move(readback),
				std::move(allocator), std::move(cmdList), std::move(signalFence) };
			m_FailedBufferReadbacks.push_back(std::move(flight));
			m_GraphExecutionFailure = FAILED(m_Device->GetDeviceRemovedReason()) ? GraphError::DeviceLost : GraphError::Signal;
			return nullptr;
		}

		// Publish layout-mutating use so later graphs wait before modifying or cross-queue reading.
		img->GraphAccess().Publish(true, completionPoints);

		auto state = std::make_shared<D3D12AsyncReadbackState>(this, dst);
		state->device = m_Device;
		state->fence = std::move(signalFence);
		state->fenceValue = signalValue;
		state->allocator = std::move(allocator);
		state->cmdList = std::move(cmdList);
		state->staging = std::move(readback);
		state->sourceImage = image.GetExternalManagedTexture();
		state->sourceObjId = img;
		state->byteSize = byteSize;
		state->isImage = true;
		state->width = width;
		state->height = height;
		state->bpp = bpp;
		state->srcRowPitch = footprint.Footprint.RowPitch;
		RegisterAsyncReadback(state);
		return std::make_unique<D3D12ReadbackToken>(std::move(state));
	}

	std::unique_ptr<IReadbackToken> RenderBackend_D3D12::Readback(BufferHandle const& buffer, std::span<uint8_t> dst)
	{
		if (!MatchesResourceOwner(buffer, this)) return nullptr;
		std::unique_lock gate(m_GraphSubmissionMutex);
		if (m_GraphExecutionFailure != GraphError::None || m_GraphClosing) return nullptr;
		GS_NON_GRAPH_SCOPE();

		if (buffer.GetType() != BufferHandle::BufferType::External)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(buffer) only supports External resources (got type {}); "
				"graph-internal readback deferred", (int)buffer.GetType());
			return nullptr;
		}
		D3DBufferObject* buf = buffer.GetBufferPtr<D3DBufferObject>();
		if (buf == nullptr)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(buffer) null D3DBufferObject");
			return nullptr;
		}
		auto const byteSize = buf->Range().length;
		auto* srcResource = buf->GetGPUResource().GetResource();
		if (!srcResource || buf->Storage().deviceGeneration != m_GraphGeneration) return nullptr;
		auto const source = buf->Range().Resolve(srcResource->GetDesc().Width, 0, byteSize);
		if (!source) return nullptr;
		if (dst.size() < byteSize)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(buffer) dst too small: {} < {} bytes", dst.size(), byteSize);
			return nullptr;
		}

		// CPU-readable heap (UPLOAD/CPU-visible buffer) → wait on pending GPU writers outside gate, then direct map.
		auto const writerDeps = buf->GraphAccess().Dependencies(false);
		{
			UINT8* pData = nullptr;
			D3D12_HEAP_PROPERTIES heap{};
			if (srcResource && SUCCEEDED(srcResource->GetHeapProperties(&heap, nullptr)) &&
				(heap.Type == D3D12_HEAP_TYPE_UPLOAD || heap.Type == D3D12_HEAP_TYPE_READBACK))
			{
				if (!writerDeps.Empty())
				{
					auto bufHold = buffer.GetExternalManagedBuffer();
					auto const wait = m_GPUFrameManager.Snapshot(writerDeps);
					gate.unlock();
					auto const waitStatus = GPUFrameManager::WaitPoints(wait, 10'000'000'000ull);
					gate.lock();
					if (m_GraphClosing || m_GraphExecutionFailure != GraphError::None || waitStatus != GPUWaitStatus::Complete)
						return nullptr;
					srcResource = buf->GetGPUResource().GetResource();
					if (!srcResource) return nullptr;
				}
				if (SUCCEEDED(srcResource->Map(0, nullptr, reinterpret_cast<void**>(&pData))) && pData)
				{
					memcpy(dst.data(), pData + *source, static_cast<size_t>(byteSize));
					srcResource->Unmap(0, nullptr);
					auto state = std::make_shared<D3D12AsyncReadbackState>(this, dst);
					state->byteSize = byteSize;
					state->filled = true;
					return std::make_unique<D3D12ReadbackToken>(std::move(state));
				}
			}
		}
		// srcResource->Map may return null (or fail) for a non-host-visible DEFAULT buffer → async GPU copy.
		if (srcResource == nullptr)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(buffer) null source resource");
			return nullptr;
		}

		// GPU-side queue synchronization for prior cross-queue writers (no CPU WaitIdle).
		for (auto producer : { EGPUQueueType::eDirect, EGPUQueueType::eCompute })
		{
			if (producer == EGPUQueueType::eDirect) continue;
			if (auto const waitVal = writerDeps.Value(producer))
			{
				if (FAILED(m_GPUFrameManager.QueueWait(EGPUQueueType::eDirect, producer, waitVal)))
				{
					CA_LOG_ERR("RenderBackend_D3D12: Readback(buffer) cross-queue GPU wait failed");
					return nullptr;
				}
			}
		}

		GPUResource readback = m_MemoryManager.AllocReadbackStagingBuffer(byteSize);
		D3D12MA::Allocation* readbackAlloc = readback.GetAllocation();
		ID3D12Resource* readbackResource = readback.GetResource();
		if (readbackAlloc == nullptr || readbackResource == nullptr)
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(buffer) readback buffer alloc failed");
			return nullptr;
		}

		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList7> cmdList;
		if (FAILED(m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))
			|| FAILED(m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&cmdList))))
		{
			CA_LOG_ERR("RenderBackend_D3D12: Readback(buffer) cmd allocator/list creation failed");
			if (readback.GetAllocation()) readback.Release();
			return nullptr;
		}

		ResourceState const& srcState = buf->GetResourceState();
		ResourceBarrierUsageStates srcUsages = DetermineResourceBarrierUsageStates(srcState);
		D3D12_BUFFER_BARRIER toCopy{};
		toCopy.AccessBefore = srcUsages.accessState;
		toCopy.AccessAfter = D3D12_BARRIER_ACCESS_COPY_SOURCE;
		toCopy.SyncBefore = srcUsages.barrierSync;
		toCopy.SyncAfter = D3D12_BARRIER_SYNC_COPY;
		toCopy.pResource = srcResource;
		toCopy.Offset = 0;
		toCopy.Size = ULLONG_MAX;
		D3D12_BUFFER_BARRIER rest{};
		rest.AccessBefore = D3D12_BARRIER_ACCESS_COPY_SOURCE;
		rest.AccessAfter = srcUsages.accessState;
		rest.SyncBefore = D3D12_BARRIER_SYNC_COPY;
		rest.SyncAfter = srcUsages.barrierSync;
		rest.pResource = srcResource;
		rest.Offset = 0;
		rest.Size = ULLONG_MAX;

		CD3DX12_BARRIER_GROUP g1(1, &toCopy);
		cmdList->Barrier(1, &g1);
		cmdList->CopyBufferRegion(readbackResource, 0, srcResource, *source, byteSize);
		CD3DX12_BARRIER_GROUP g2(1, &rest);
		cmdList->Barrier(1, &g2);
		if (FAILED(cmdList->Close()))
		{
			cmdList.Reset();
			allocator.Reset();
			readback.Release();
			return nullptr;
		}

		ID3D12CommandList* cmdListRaw = cmdList.Get();
		m_CommandQueue->ExecuteCommandLists(1, &cmdListRaw);
		ComPtr<ID3D12Fence> signalFence;
		uint64_t signalValue = 0;
		GPUCompletionSet completionPoints{};
		bool injectWaitFault = false;
		try
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			GS_EVENT("readback_execute obj=%llu offset=%llu size=%llu closed=1", gs_trace::id(buf),
				gs_trace::id(*source), gs_trace::id(byteSize));
			auto const* setting = std::getenv("CASCADED_POOL_CASE");
			std::string_view const fault = setting ? setting : "";
			if (fault == "readback-signal") ThrowIfFailed(E_FAIL);
			injectWaitFault = (fault == "readback-wait");
#endif
			ThrowIfFailed(m_GPUFrameManager.SignalQueue(EGPUQueueType::eDirect, signalFence, signalValue,
				completionPoints, m_GraphGeneration, reinterpret_cast<uintptr_t>(this)));
#ifdef CA_SHADER_LIFETIME_PROBES
			GS_EVENT("readback_signal obj=%llu value=%llu", gs_trace::id(buf), gs_trace::id(signalValue));
#endif
		}
		catch (...)
		{
			BufferReadbackHold flight{ buffer.GetExternalManagedBuffer(), nullptr, std::move(readback),
				std::move(allocator), std::move(cmdList), std::move(signalFence) };
			if (!flight.fence)
			{
				// Retain a valid non-null fence reference for diagnostic correlation in readback_hold.
				m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&flight.fence));
			}
			auto& held = m_FailedBufferReadbacks.emplace_back(std::move(flight));
			m_GraphExecutionFailure = FAILED(m_Device->GetDeviceRemovedReason()) ? GraphError::DeviceLost : GraphError::Signal;
			GS_EVENT("readback_hold obj=%llu wait=0 staging=%llu allocator=%llu commands=%llu fence=%llu",
				gs_trace::id(buf),
				gs_trace::id(held.staging.GetResource()),
				gs_trace::id(held.allocator.Get()),
				gs_trace::id(held.commands.Get()),
				gs_trace::id(held.fence.Get()));
			m_BufferPool->Seal();
			return nullptr;
		}

		// Publish read-only completion point so subsequent writes wait for this async readback.
		buf->GraphAccess().Publish(false, completionPoints);

		auto state = std::make_shared<D3D12AsyncReadbackState>(this, dst);
		state->device = m_Device;
		state->fence = std::move(signalFence);
		state->fenceValue = signalValue;
		state->allocator = std::move(allocator);
		state->cmdList = std::move(cmdList);
		state->staging = std::move(readback);
		state->sourceBuffer = buffer.GetExternalManagedBuffer();
		state->sourceObjId = buf;
		state->byteSize = byteSize;
		state->isImage = false;
		state->injectWaitFault = injectWaitFault;
		RegisterAsyncReadback(state);
		return std::make_unique<D3D12ReadbackToken>(std::move(state));
	}

	//CA_LIBRARY_INSTANCE_LOADING_FUNCTIONS(CRenderBackend, RenderBackend_D3D12)
}

CA_MODULE_INSTANCE(graphics_backend::CRenderBackend, graphics_backend::RenderBackend_D3D12, RenderBackend_D3D12);
