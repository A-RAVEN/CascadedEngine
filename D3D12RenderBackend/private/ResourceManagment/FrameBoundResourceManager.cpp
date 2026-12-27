#include <Utils/BackendProbes.h>
#include <GraphSubmissionProbe.h>

#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
// One-shot fault at the boundary between publication and resource retirement.
// Only the isolated native regression executable arms this on its issuing thread.
static thread_local bool failGraphHandoff = false;
#ifdef CA_SHADER_LIFETIME_PROBES
static thread_local unsigned syncFaultStage = 0;
static thread_local unsigned syncFaultHit = 0;
extern "C" __declspec(dllexport) unsigned TestGraphSyncFault(unsigned stage) noexcept
{
	if (stage)
	{
		syncFaultStage = stage;
		syncFaultHit = 0;
	}
	return syncFaultHit;
}

bool ConsumeGraphSyncFault(unsigned stage) noexcept
{
	if (syncFaultStage != stage) return false;
	syncFaultStage = 0;
	syncFaultHit = stage;
	return true;
}
#endif
extern "C" __declspec(dllexport) void FailNextGraphHandoffForTest()
{
	failGraphHandoff = true;
}
#endif
#include "FrameBoundResourceManager.h"
#include "MemoryDiagnostics.inl"
#ifdef CA_SHADER_LIFETIME_PROBES
#include <GraphCacheBudgetProbe.inl>
#endif
#include "D3DBufferObject.h"
#include <RenderBackend_D3D12.h>
#include <chrono>

namespace graphics_backend
{
#ifndef NDEBUG
	thread_local bool g_FailNextBorrowedGraphWait = false;
#endif
	FrameBoundResourceManager::FrameBoundResourceManager(RenderBackend_D3D12* app) : D3D12SubobjectBase(app)
		, m_StagingMemoryManager(app) 
		, m_ResourceGPUHeap(app, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
		, m_SamplerGPUHeap(app, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER)
		, m_CommandListManager(app)
		, m_DescriptorAllocatorSet(app)
		, m_AliasedMemoryAllocator(app)
	{
		ThrowIfFailed(GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_FrameFences.m_DirectQueueFence)));
		m_FrameFences.m_DirectQueueFence->SetName(L"FrameLocalDirectQueueFence");
		ThrowIfFailed(GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_FrameFences.m_ComputeQueueFence)));
		m_FrameFences.m_ComputeQueueFence->SetName(L"FrameLocalComputeQueueFence");
		auto& memory = app->GetMemoryDiagnostics();
		if (memory.Enabled()) m_MemorySlot = memory.NextSlot();
	}

	void FrameBoundResourceManager::BeginMemoryCycle()
	{
		if (m_Cycle == UINT64_MAX) throw std::overflow_error("D3D12 slot cycle exhausted");
		// Command lists are private to this slot and never submitted again
		// after completion. Rewind their allocator only when CPU recording
		// takes out a new lease, independently of the physical frees.
		graph_probe::Span reset(CA_GRAPH_STAGE("allocatorReset"));
		m_CommandListManager.Reset();
		if (m_StorageRetired) m_PreviousMemoryCycle = m_RetiredMemoryCycle;
		m_RetiredMemoryCycle = {};
		m_StorageRetired = false;
		++m_Cycle;
		m_StagingMemoryManager.BeginMemoryCycle();
	}

	void FrameBoundResourceManager::RetireStorage()
	{
		m_DescriptorAllocatorSet.Reset();
		m_ResourceGPUHeap.Reset();
		m_SamplerGPUHeap.Reset();
		m_RetiredMemoryCycle = m_StagingMemoryManager.GetMemoryCycle();
		if (m_RetiredMemoryCycle.sequence)
			m_AliasedMemoryAllocator.ReadMemoryUsage(m_RetiredMemoryCycle);
		m_StagingMemoryManager.Reset();
		m_AliasedMemoryAllocator.Reset();
		m_StorageRetired = true;
	}

	void FrameBoundResourceManager::ReadMemoryUsage(gpu_memory::Context& context) const noexcept
	{
		context.slot = m_MemorySlot;
		context.previous = m_PreviousMemoryCycle;
		m_StagingMemoryManager.ReadMemoryUsage(context);
		context.storageRetired = m_StorageRetired;
		if (m_StorageRetired) context.current = m_RetiredMemoryCycle;
		else m_AliasedMemoryAllocator.ReadMemoryUsage(context.current);
	}

	GPUFrameManager::GPUFrameManager(RenderBackend_D3D12* app, uint64_t maxFrameCount)
		: D3D12SubobjectBase(app), m_MaxFrameContexts(maxFrameCount)
	{
		CA_ASSERT_BREAK(maxFrameCount > 0, "Max Frame Contexts Must Be Greater Than 0");
		app->OnDeviceInit([this]()
		{
			// Budget queries are optional and scoped to this manager's device.
			if (auto adapter = GetAdapter())
				adapter.As(&m_BudgetAdapter);
			ThrowIfFailed(GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_FrameCounterFence)));
			ThrowIfFailed(GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_ComputeCounterFence)));
			m_FrameCounterFence->SetName(L"GlobalDirectFrameCounterFence");
			m_ComputeCounterFence->SetName(L"GlobalComputeFrameCounterFence");
			ThrowIfFailed(GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_DirectDrainFence)));
			ThrowIfFailed(GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_ComputeDrainFence)));
			m_FrameContexts.reserve(m_MaxFrameContexts);
			for (int i = 0; i < m_MaxFrameContexts; ++i)
			{
				m_FrameContexts.emplace_back(GetApp(), m_FrameCounterFence.Get(), m_ComputeCounterFence.Get());
			}
			constexpr size_t deferredSlotCount = 4;
			m_DeferredContexts.reserve(deferredSlotCount);
			for (size_t i = 0; i < deferredSlotCount; ++i)
			{
				m_DeferredContexts.emplace_back(GetApp(), m_FrameCounterFence.Get(), m_ComputeCounterFence.Get());
			}

		});
	}

	GPUFrameManager::PFrameContext GPUFrameManager::Acquire(FrameContext& context)
	{
		if (m_DirectValue >= UINT64_MAX - 1 || m_ComputeValue >= UINT64_MAX - 1)
			throw std::overflow_error("D3D12 queue timeline exhausted");
		context.Aquire();
		GS_EVENT("acquire slot=%llu", gs_trace::id(&context));
		GS_EVENT("dcycle slot=%llu cycle=%llu ledgerSlot=%llu sequence=%llu uploader=%llu aliases=%llu",
			gs_trace::id(&context), context.GetResourceManager().Cycle(), context.GetResourceManager().LedgerSlot(),
			context.GetResourceManager().Sequence(), gs_trace::id(&context.GetResourceManager().GetStagingMemoryManager()),
			gs_trace::id(&context.GetResourceManager().GetAliasedMemoryAllocator()));
		return PFrameContext(&context, [](FrameContext* pContext)
		{
			pContext->Reset();
			GS_EVENT("release slot=%llu", gs_trace::id(pContext));
		});
	}

	GPUFrameManager::PFrameContext GPUFrameManager::TryAcquireSync(D3D12FenceWait& oldest)
	{
		auto& context = m_FrameContexts[m_NextSyncContext % m_FrameContexts.size()];
		if (!context.IsIdle())
		{
			oldest = context.RetirementWait();
			return PFrameContext(nullptr, [](FrameContext*) {});
		}
		++m_NextSyncContext;
		graph_probe::Span selected(CA_GRAPH_STAGE("backendContext"), reinterpret_cast<void*>(1 + (m_NextSyncContext - 1) % m_FrameContexts.size()));
		return Acquire(context);
	}

	GPUFrameManager::PFrameContext GPUFrameManager::TryAcquireDeferred(D3D12FenceWait& oldest)
	{
		// The submission lock protects CPU leases. The GPU independently owns
		// a slot through its last queue signals.
		for (size_t offset = 0; offset < m_DeferredContexts.size(); ++offset)
		{
			size_t const index = (m_NextDeferredContext + offset) % m_DeferredContexts.size();
			auto& context = m_DeferredContexts[index];
			if (context.IsIdle())
			{
				m_NextDeferredContext = (index + 1) % m_DeferredContexts.size();
				graph_probe::Span selected(CA_GRAPH_STAGE("backendContext"), reinterpret_cast<void*>(m_FrameContexts.size() + index + 1));
				return Acquire(context);
			}
		}
		oldest = m_DeferredContexts[m_NextDeferredContext].RetirementWait();
		return PFrameContext(nullptr, [](FrameContext*) {});
	}

	HRESULT GPUFrameManager::QueueWait(EGPUQueueType consumer, EGPUQueueType producer, uint64_t value)
	{
		if (consumer == producer || value == 0) return S_OK;
		auto const& queue = consumer == EGPUQueueType::eDirect ? GetApp()->GetDirectQueue() : GetApp()->GetComputeQueue();
		auto const& fence = producer == EGPUQueueType::eDirect ? m_FrameCounterFence : m_ComputeCounterFence;
		graph_probe::Span wait(CA_GRAPH_STAGE("queueWait"));
		HRESULT const hr = queue->Wait(fence.Get(), value);
#ifdef CA_SHADER_LIFETIME_PROBES
		if (gs_trace::persistentCounters()) ++gs_trace::queueWaits;
#endif
		GS_EVENT("wait q=%u fence=%llu gen=%llu value=%llu ok=%u timeline=1 queue=%llu",
			static_cast<unsigned>(consumer), gs_trace::id(fence.Get()), gs_trace::generation.load(),
			gs_trace::id(value), unsigned(SUCCEEDED(hr)), gs_trace::id(queue.Get()));
		if (SUCCEEDED(hr)) CA_GRAPH_DEPENDENCY_WAIT(consumer, producer, value);
		return hr;
	}

	D3D12FenceWait GPUFrameManager::Snapshot(GPUCompletionSet const& points) const
	{
		return { GetDevice(), m_FrameCounterFence, m_ComputeCounterFence, points };
	}

	GPUWaitStatus GPUFrameManager::WaitPoints(D3D12FenceWait const& wait, uint64_t timeoutNs)
	{
		using namespace std::chrono;
		auto const start = steady_clock::now();
		for (auto queue : { EGPUQueueType::eDirect, EGPUQueueType::eCompute })
		{
			auto const point = wait.points.Value(queue);
			if (point == 0) continue;
			auto* fence = (queue == EGPUQueueType::eDirect ? wait.direct : wait.compute).Get();
			auto const completed = fence->GetCompletedValue();
			if (completed == UINT64_MAX || FAILED(wait.device->GetDeviceRemovedReason()))
				return GPUWaitStatus::DeviceLost;
			if (completed >= point) continue;
			if (timeoutNs == 0) return GPUWaitStatus::Pending;
			auto const elapsed = static_cast<uint64_t>(duration_cast<nanoseconds>(steady_clock::now() - start).count());
			if (elapsed >= timeoutNs) return GPUWaitStatus::Timeout;
			auto const remaining = timeoutNs - elapsed;
			// Win32 waits are millisecond-based. Round up without overflowing.
			DWORD const timeout = static_cast<DWORD>((std::min)(remaining / 1000000 + (remaining % 1000000 != 0),
				static_cast<uint64_t>(INFINITE - 1)));
			HANDLE eventHandle = CreateEvent(nullptr, FALSE, FALSE, nullptr);
			if (!eventHandle) return GPUWaitStatus::Failed;
			auto const hr = fence->SetEventOnCompletion(point, eventHandle);
			auto const waitResult = SUCCEEDED(hr) ? WaitForSingleObject(eventHandle, timeout) : WAIT_FAILED;
			CloseHandle(eventHandle);
			auto const after = fence->GetCompletedValue();
			if (after == UINT64_MAX || FAILED(wait.device->GetDeviceRemovedReason()))
				return GPUWaitStatus::DeviceLost;
			if (after >= point) continue;
			if (waitResult == WAIT_TIMEOUT) return GPUWaitStatus::Timeout;
			return GPUWaitStatus::Failed;
		}
		return GPUWaitStatus::Complete;
	}

	static void WaitForGraphFenceImpl(ID3D12Device* device, ID3D12Fence* fence, uint64_t value, graph_probe::Stage stage)
	{
		if (value == 0) return;
		auto readCompletion = [&]()
		{
			uint64_t const completed = fence->GetCompletedValue();
			ThrowIfFailed(device->GetDeviceRemovedReason());
			if (completed == UINT64_MAX) ThrowIfFailed(DXGI_ERROR_DEVICE_REMOVED);
			return completed;
		};
		if (readCompletion() >= value) return;

		HANDLE eventHandle = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		if (!eventHandle) ThrowIfFailed(HRESULT_FROM_WIN32(GetLastError()));
		HRESULT const registration = fence->SetEventOnCompletion(value, eventHandle);
		DWORD waitResult = WAIT_FAILED;
		DWORD waitError = ERROR_SUCCESS;
		if (SUCCEEDED(registration))
		{
			graph_probe::Span wait(stage);
			waitResult = WaitForSingleObject(eventHandle, 10000);
			if (waitResult == WAIT_FAILED) waitError = GetLastError();
		}
		CloseHandle(eventHandle);
		ThrowIfFailed(registration);
		auto const completed = readCompletion();
		if (waitResult == WAIT_TIMEOUT) ThrowIfFailed(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
		if (waitResult == WAIT_FAILED) ThrowIfFailed(HRESULT_FROM_WIN32(waitError));
		if (waitResult != WAIT_OBJECT_0 || completed < value) ThrowIfFailed(E_FAIL);
	}

	void WaitForGraphFence(ID3D12Device* device, ID3D12Fence* fence, uint64_t value)
	{
		WaitForGraphFenceImpl(device, fence, value, CA_GRAPH_STAGE("gpuQuery"));
	}

	void FrameContext::GPUWaitIdle()
	{
		const auto stage = CA_GRAPH_STAGE("slotWait");
		WaitForGraphFenceImpl(GetDevice().Get(), m_DirectRetirementFence.Get(), m_DirectFenceID, stage);
		WaitForGraphFenceImpl(GetDevice().Get(), m_ComputeRetirementFence.Get(), m_ComputeFenceID, stage);
	}

	bool FrameContext::IsIdle() const
	{
		if (m_CPULeased || m_TouchedQueues || m_MemoryState == MemoryState::Unknown) return false;
		auto const direct = m_DirectRetirementFence ? m_DirectRetirementFence->GetCompletedValue() : 0;
		auto const compute = m_ComputeRetirementFence ? m_ComputeRetirementFence->GetCompletedValue() : 0;
		ThrowIfFailed(GetDevice()->GetDeviceRemovedReason());
		if (direct == UINT64_MAX || compute == UINT64_MAX) ThrowIfFailed(DXGI_ERROR_DEVICE_REMOVED);
		return direct >= m_DirectFenceID && compute >= m_ComputeFenceID;
	}

	D3D12FenceWait FrameContext::RetirementWait() const
	{
		GPUCompletionSet points;
		points.Add({ EGPUQueueType::eDirect, m_DirectFenceID });
		points.Add({ EGPUQueueType::eCompute, m_ComputeFenceID });
		return { GetDevice(), m_DirectRetirementFence, m_ComputeRetirementFence, points };
	}

	void FrameContext::Signal(ComPtr<ID3D12CommandQueue> const& directQueue,
		ComPtr<ID3D12CommandQueue> const& computeQueue, GraphSubmissionResult& result,
		uint64_t& directValue, uint64_t& computeValue)
	{
		const bool touchedQueues = m_TouchedQueues != 0;
		auto& local = m_ResourceManager.GetFrameLocalFences();
		auto signal = [&](EGPUQueueType type, ID3D12CommandQueue* queue,
			ID3D12Fence* timelineFence, uint64_t& timeline, ID3D12Fence* localFence, uint64_t& localValue,
			ComPtr<ID3D12Fence>& retirementFence, uint64_t& retirementValue)
		{
			uint32_t const bit = static_cast<uint32_t>(type);
			if ((m_TouchedQueues & bit) == 0) return;
			bool const submitted = (result.submittedMask & bit) != 0;
			// Synchronization-only work can hold slot references, but must
			// not reserve a hole on the publicly queryable graph timeline.
			auto* fence = submitted ? timelineFence : localFence;
			auto& value = submitted ? timeline : localValue;
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
			if (failGraphHandoff && submitted)
			{
				failGraphHandoff = false;
				result.Fail(GraphError::Signal);
				return;
			}
#endif
			if (value >= UINT64_MAX - 1)
			{
				result.Fail(GraphError::Signal);
				return;
			}
			HRESULT const hr =
#ifdef CA_SHADER_LIFETIME_PROBES
				(submitted && type == EGPUQueueType::eDirect && result.submissions > 1 &&
					ConsumeGraphSyncFault(3)) ? E_FAIL :
#endif
				queue->Signal(fence, value + 1);
			GS_EVENT("signal q=%u fence=%llu gen=%llu value=%llu ok=%u timeline=%u queue=%llu",
				static_cast<unsigned>(type), gs_trace::id(fence), gs_trace::generation.load(),
				gs_trace::id(value + 1), unsigned(SUCCEEDED(hr)), unsigned(submitted), gs_trace::id(queue));
			if (FAILED(hr))
			{
				result.Fail(GraphError::Signal);
				return;
			}

			retirementFence = fence;
			retirementValue = ++value;
			m_TouchedQueues &= ~bit;
			if (submitted)
			{
				result.Signaled(type);
				result.points.Add({ type, retirementValue });
				CA_GRAPH_DEPENDENCY_SIGNAL(type, retirementValue);
			}
			uint64_t const completed = fence->GetCompletedValue();
			if (completed == UINT64_MAX || FAILED(GetDevice()->GetDeviceRemovedReason()))
				result.Fail(GraphError::DeviceLost);
			else if (submitted && completed >= retirementValue)
				result.Completed(type);
		};

		signal(EGPUQueueType::eDirect, directQueue.Get(), pFence, directValue,
			local.m_DirectQueueFence.Get(), local.directValue, m_DirectRetirementFence, m_DirectFenceID);
		signal(EGPUQueueType::eCompute, computeQueue.Get(), pComputeFence, computeValue,
			local.m_ComputeQueueFence.Get(), local.computeValue, m_ComputeRetirementFence, m_ComputeFenceID);
		if (touchedQueues)
			m_MemoryState = m_TouchedQueues == 0 ? MemoryState::Submitted : MemoryState::Unknown;
	}

	// Capture only observes fence progress. Returning physical storage belongs
	// to submission maintenance or the next safe acquisition of this slot.
	gpu_memory::Context FrameContext::ReadMemoryContext() const
	{
		gpu_memory::Context context;
		m_ResourceManager.ReadMemoryUsage(context);
		for (auto const& handle : m_Buffers)
		{
			auto* buffer = handle.GetBufferPtr<D3DBufferObject>();
			if (buffer && buffer->IsPooled()) context.retainedSlices.push_back(buffer->SliceGeneration());
		}
		switch (m_MemoryState)
		{
		case MemoryState::Idle: break;
		case MemoryState::Recording: context.state = "recording"; break;
		case MemoryState::Completed: context.state = "completed"; break;
		case MemoryState::Unknown: context.state = "unknown"; break;
		case MemoryState::Submitted:
		{
			auto const direct = m_DirectRetirementFence ? m_DirectRetirementFence->GetCompletedValue() : 0;
			auto const compute = m_ComputeRetirementFence ? m_ComputeRetirementFence->GetCompletedValue() : 0;
			if (direct == UINT64_MAX || compute == UINT64_MAX)
				context.state = "unknown";
			else if (direct >= m_DirectFenceID && compute >= m_ComputeFenceID)
				context.state = "completed";
			else
				context.state = "submitted";
			break;
		}
		}
		return context;
	}

	void GPUFrameManager::ReadMemoryContexts(gpu_memory::Snapshot& snapshot,
		std::vector<std::pair<uint64_t, D3D12MA::Allocator*>>& allocators) const
	{
		auto append = [&](auto const& contexts)
		{
			for (auto const& frame : contexts)
			{
				auto context = frame.ReadMemoryContext();
				if (context.slot != 0)
				{
					allocators.emplace_back(context.slot, frame.StagingAllocator());
					snapshot.contexts.push_back(std::move(context));
				}
			}
		};
		append(m_FrameContexts);
		append(m_DeferredContexts);
	}

	void GPUFrameManager::Signal(FrameContext& frame, GraphSubmissionResult& result)
	{
		frame.Signal(GetApp()->GetDirectQueue(), GetApp()->GetComputeQueue(), result, m_DirectValue, m_ComputeValue);
	}

	HRESULT GPUFrameManager::SignalQueue(EGPUQueueType queue, ComPtr<ID3D12Fence>& outFence, uint64_t& outValue,
		GPUCompletionSet& outPoints, uint64_t generation, uintptr_t owner)
	{
		bool const compute = (queue == EGPUQueueType::eCompute);
		auto const& cmdQueue = compute ? GetApp()->GetComputeQueue() : GetApp()->GetDirectQueue();
		auto const& fence = compute ? m_ComputeCounterFence : m_FrameCounterFence;
		auto& counter = compute ? m_ComputeValue : m_DirectValue;
		if (!cmdQueue || !fence || counter >= UINT64_MAX - 1)
			return E_FAIL;
		HRESULT const hr = cmdQueue->Signal(fence.Get(), counter + 1);
		GS_EVENT("signal q=%u fence=%llu gen=%llu value=%llu ok=%u timeline=1 queue=%llu",
			static_cast<unsigned>(queue), gs_trace::id(fence.Get()), gs_trace::generation.load(),
			gs_trace::id(counter + 1), unsigned(SUCCEEDED(hr)), gs_trace::id(cmdQueue.Get()));
		if (FAILED(hr))
			return hr;
		++counter;
		CA_GRAPH_DEPENDENCY_SIGNAL(queue, counter);
		outFence = fence;
		outValue = counter;
		outPoints = {};
		outPoints.owner = owner;
		outPoints.generation = generation;
		outPoints.Add({ queue, counter });
		return S_OK;
	}

	bool GPUFrameManager::Contains(GPUCompletionSet const& points) const
	{
		return points.Value(EGPUQueueType::eCopy) == 0
			&& points.Value(EGPUQueueType::eDirect) <= m_DirectValue
			&& points.Value(EGPUQueueType::eCompute) <= m_ComputeValue;
	}

	void FrameContext::Collect()
	{
#ifdef CA_SHADER_LIFETIME_PROBES
		// RecordingScope drops the graph at the end of recording. The retained
		// resource set remains the witness until collection.
		if (!m_Images.empty() || !m_Buffers.empty())
			GS_EVENT("retire slot=%llu images=%llu buffers=%llu directFence=%llu direct=%llu computeFence=%llu compute=%llu",
				gs_trace::id(this), gs_trace::id(m_Images.size()), gs_trace::id(m_Buffers.size()), gs_trace::id(m_DirectRetirementFence.Get()),
				gs_trace::id(m_DirectFenceID), gs_trace::id(m_ComputeRetirementFence.Get()), gs_trace::id(m_ComputeFenceID));
#endif
		m_Images.clear();
		m_Buffers.clear();
		m_Graph = nullptr;
		m_SubmittedShaders.Clear();
	}

	void GPUFrameManager::Collect()
	{
		for (auto& frame : m_FrameContexts)
			if (frame.IsIdle()) frame.Collect();
		for (auto& frame : m_DeferredContexts)
			if (frame.IsIdle()) frame.Collect();
	}

	void FrameContext::RetireStorage()
	{
		if (!m_ResourceManager.HasUnretiredCycle()) return;
		Collect();
		m_ResourceManager.RetireStorage();
		m_MemoryState = MemoryState::Completed;
		GS_EVENT("dretire slot=%llu cycle=%llu ledgerSlot=%llu sequence=%llu directFence=%llu direct=%llu computeFence=%llu compute=%llu",
			gs_trace::id(this), m_ResourceManager.Cycle(), m_ResourceManager.LedgerSlot(), m_ResourceManager.Sequence(),
			gs_trace::id(m_DirectRetirementFence.Get()), m_DirectFenceID, gs_trace::id(m_ComputeRetirementFence.Get()), m_ComputeFenceID);
	}

	bool FrameContext::TryRetireStorage()
	{
		if (m_ResourceManager.HasUnretiredCycle() && IsIdle()) RetireStorage();
		return m_ResourceManager.HasIdleUploadPage();
	}

	void GPUFrameManager::MaintainCompleted()
	{
		auto const count = m_FrameContexts.size() + m_DeferredContexts.size();
		FrameContext* candidate = nullptr;
		size_t next = m_NextCacheCandidate;
		for (size_t i = 0; i < count; ++i)
		{
			auto const index = (m_NextCacheCandidate + i) % count;
			auto& frame = index < m_FrameContexts.size() ? m_FrameContexts[index] : m_DeferredContexts[index - m_FrameContexts.size()];
			if (frame.TryRetireStorage() && !candidate)
			{
				candidate = &frame;
				next = (index + 1) % count;
			}
		}
		if (!candidate) return;
		// All slot pages use UPLOAD heaps on this adapter. UMA maps them to the
		// local segment, discrete adapters to the non-local segment.
		auto const domain = d3d12_memory::SegmentGroup(*candidate->StagingAllocator(), D3D12_HEAP_TYPE_UPLOAD);
		cache_budget::Reading reading{};
		DXGI_QUERY_VIDEO_MEMORY_INFO info{};
		if (m_BudgetAdapter && SUCCEEDED(m_BudgetAdapter->QueryVideoMemoryInfo(0, domain, &info)))
			reading = {info.CurrentUsage, info.Budget};
		reading = CA_CACHE_BUDGET_OBSERVE(static_cast<unsigned>(domain), reading);
		bool const trim = m_UploadPressure.Update(reading);
		GS_EVENT("dbudget domain=%u usage=%llu budget=%llu active=%u",
			unsigned(domain), reading.usage, reading.budget, unsigned(trim));
		if (trim)
		{
			auto& storage = candidate->GetResourceManager();
			GS_EVENT("dtrim slot=%llu cycle=%llu ledgerSlot=%llu sequence=%llu domain=%u uploader=%llu",
				gs_trace::id(candidate), storage.Cycle(), storage.LedgerSlot(), storage.Sequence(), unsigned(domain),
				gs_trace::id(&storage.GetStagingMemoryManager()));
			storage.GetStagingMemoryManager().TrimCachedPage();
			m_NextCacheCandidate = next;
		}
	}

	D3D12FenceWait GPUFrameManager::SubmitDrain()
	{
		// Separate markers also cover presents and failed submissions whose
		// graph timeline signal was never established.
		if (m_DrainValue >= UINT64_MAX - 1)
			throw std::overflow_error("D3D12 drain timeline exhausted");
		++m_DrainValue;
		ThrowIfFailed(GetApp()->GetDirectQueue()->Signal(m_DirectDrainFence.Get(), m_DrainValue));
		ThrowIfFailed(GetApp()->GetComputeQueue()->Signal(m_ComputeDrainFence.Get(), m_DrainValue));
		GPUCompletionSet points;
		points.Add({ EGPUQueueType::eDirect, m_DrainValue });
		points.Add({ EGPUQueueType::eCompute, m_DrainValue });
		return { GetDevice(), m_DirectDrainFence, m_ComputeDrainFence, points };
	}

	void GPUFrameManager::WaitDrain(D3D12FenceWait const& wait)
	{
		WaitForGraphFenceImpl(wait.device.Get(), wait.direct.Get(), wait.points.Value(EGPUQueueType::eDirect), CA_GRAPH_STAGE("idleWait"));
		WaitForGraphFenceImpl(wait.device.Get(), wait.compute.Get(), wait.points.Value(EGPUQueueType::eCompute), CA_GRAPH_STAGE("idleWait"));
		GS_EVENT("drain direct=%llu compute=%llu", gs_trace::id(wait.points.Value(EGPUQueueType::eDirect)),
			gs_trace::id(wait.points.Value(EGPUQueueType::eCompute)));
	}

	void GPUFrameManager::WaitIdle()
	{
		WaitDrain(SubmitDrain());
		Collect();
	}

	void GPUFrameManager::Release()
	{
		for (auto& context : m_FrameContexts)
		{
			context.Release();
		}
		m_FrameContexts.clear();
		for (auto& context : m_DeferredContexts) context.Release();
		m_DeferredContexts.clear();
		m_BudgetAdapter.Reset();
		m_UploadPressure = {};
		m_NextCacheCandidate = 0;
		m_DirectValue = 0;
		m_ComputeValue = 0;
		m_FrameCounterFence.Reset();
		m_ComputeCounterFence.Reset();
		m_DirectDrainFence.Reset();
		m_ComputeDrainFence.Reset();
		m_DrainValue = 0;
	}

}
