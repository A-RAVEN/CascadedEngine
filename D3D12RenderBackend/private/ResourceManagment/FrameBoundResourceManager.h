#pragma once
#include <GraphSubmissionProbe.h>
#include <GraphSubmission.h>
#include <GraphCacheBudget.h>
#include <ShaderSubmission.h>
#include <Utils/D3D12SubobjectBase.h>
#include <ResourceManagment/MemoryManager.h>
#include <ResourceManagment/CommandListManager.h>
#include <DescriptorManagment/GPUDescriptorHeap.h>
#include <vector>
#include <semaphore>
#include <CASTL/CASharedPtr.h>
#include <DebugUtils.h>
#include <D3D12Debug.h>
#include <thread>
#include <stdexcept>
namespace graphics_backend
{
#ifndef NDEBUG
	extern thread_local bool g_FailNextBorrowedGraphWait;
#endif
	void WaitForGraphFence(ID3D12Device* device, ID3D12Fence* fence, uint64_t value);
	struct D3D12FenceWait
	{
		ComPtr<ID3D12Device> device;
		ComPtr<ID3D12Fence> direct;
		ComPtr<ID3D12Fence> compute;
		GPUCompletionSet points;
	};

	struct FrameLocalFences
	{
		ComPtr<ID3D12Fence> m_DirectQueueFence;
		ComPtr<ID3D12Fence> m_ComputeQueueFence;

		// Values belong to the lifetime of the fences, not to one graph.
		uint64_t directValue = 0;
		uint64_t computeValue = 0;

		void Release()
		{
			m_DirectQueueFence.Reset();
			m_ComputeQueueFence.Reset();
		}
	};


	class FrameBoundResourceManager : public D3D12SubobjectBase
	{
	public:
		FrameBoundResourceManager(RenderBackend_D3D12* app);
		CPUDescriptorAllocatorSet& GetDescriptorAllocatorSet() { return m_DescriptorAllocatorSet; }
		GPUDescriptorHeap& GetResourceGPUHeap() { return m_ResourceGPUHeap; }
		GPUDescriptorHeap& GetSamplerGPUHeap() { return m_SamplerGPUHeap; }
		CommandListManager& GetCommandListManager() { return m_CommandListManager; }
		LinearMemoryManager& GetStagingMemoryManager() { return m_StagingMemoryManager; }
		AliasedMemoryAllocator& GetAliasedMemoryAllocator() { return m_AliasedMemoryAllocator; }
		FrameLocalFences& GetFrameLocalFences() { return m_FrameFences; }
		void BeginMemoryCycle();
		void RetireStorage();
		bool HasUnretiredCycle() const noexcept { return m_Cycle && !m_StorageRetired; }
		bool HasIdleUploadPage() const noexcept { return m_StorageRetired && m_StagingMemoryManager.HasCachedPage(); }
		uint64_t Cycle() const noexcept { return m_Cycle; }
		uint64_t LedgerSlot() const noexcept { return m_MemorySlot; }
		uint64_t Sequence() const noexcept { return m_StorageRetired ? m_RetiredMemoryCycle.sequence : m_StagingMemoryManager.GetMemoryCycle().sequence; }
		void ReadMemoryUsage(gpu_memory::Context& context) const noexcept;
		D3D12MA::Allocator* StagingAllocator() const noexcept { return m_StagingMemoryManager.GetAllocator(); }
		void Release() override
		{
			m_DescriptorAllocatorSet.Release();
			m_ResourceGPUHeap.Release();
			m_SamplerGPUHeap.Release();
			m_CommandListManager.Release();
			m_StagingMemoryManager.Release();
			m_AliasedMemoryAllocator.Release();
			m_FrameFences.Release();
		}
	private:
		CPUDescriptorAllocatorSet m_DescriptorAllocatorSet;
		GPUDescriptorHeap m_ResourceGPUHeap;
		GPUDescriptorHeap m_SamplerGPUHeap;
		CommandListManager m_CommandListManager;
		LinearMemoryManager m_StagingMemoryManager;
		AliasedMemoryAllocator m_AliasedMemoryAllocator;
		FrameLocalFences m_FrameFences;
		uint64_t m_MemorySlot = 0;
		uint64_t m_Cycle = 0;
		bool m_StorageRetired = false;
		gpu_memory::Cycle m_RetiredMemoryCycle;
		gpu_memory::Cycle m_PreviousMemoryCycle;
	};


	class FrameContext : public D3D12SubobjectBase
	{
	public:
		FrameContext(FrameContext&& other) noexcept: D3D12SubobjectBase(other.GetApp())
			, m_Semaphore(1)
			, pFence(std::move(other.pFence))
			, pComputeFence(std::move(other.pComputeFence))
			, m_DirectRetirementFence(std::move(other.m_DirectRetirementFence))
			, m_ComputeRetirementFence(std::move(other.m_ComputeRetirementFence))
			, m_DirectFenceID(other.m_DirectFenceID)
			, m_ComputeFenceID(other.m_ComputeFenceID)
			, m_TouchedQueues(other.m_TouchedQueues)
			, m_Graph(std::move(other.m_Graph))
			, m_SubmittedShaders(std::move(other.m_SubmittedShaders))
			, m_Images(std::move(other.m_Images))
			, m_Buffers(std::move(other.m_Buffers))
			, m_ResourceManager(std::move(other.m_ResourceManager))
			, m_MemoryState(other.m_MemoryState)
			, m_CPULeased(other.m_CPULeased)
		{
		}
		FrameContext(RenderBackend_D3D12* app, ID3D12Fence* fence, ID3D12Fence* computeFence)
			: D3D12SubobjectBase(app)
			, m_Semaphore(1)
			, pFence(fence)
			, pComputeFence(computeFence)
			, m_ResourceManager(app)
		{
		}
		void GPUWaitIdle();
		bool IsIdle() const;
		bool HasUnconfirmedSubmission() const { return m_TouchedQueues != 0; }
		void RetireStorage();
		bool TryRetireStorage();
		D3D12FenceWait RetirementWait() const;
		void Aquire()
		{
			{ graph_probe::Span wait(CA_GRAPH_STAGE("slotAcquire")); m_Semaphore.acquire(); }
			try
			{
				// A failed queue operation may have left work in flight without
				// both completion signals. Only backend teardown may drain it.
				if (m_TouchedQueues != 0) throw std::runtime_error("D3D12 slot has an incomplete submission");
				GPUWaitIdle();
				RetireStorage();
				m_DirectRetirementFence.Reset();
				m_ComputeRetirementFence.Reset();
				m_DirectFenceID = m_ComputeFenceID = 0;
				m_ResourceManager.BeginMemoryCycle();
				m_MemoryState = MemoryState::Recording;
				m_CPULeased = true;
			}
			catch (...)
			{
				m_Semaphore.release();
				throw;
			}
		}
		void Reset()
		{
			if (m_MemoryState == MemoryState::Recording)
				m_MemoryState = m_TouchedQueues == 0 ? MemoryState::Completed : MemoryState::Unknown;
			m_CPULeased = false;
			m_Semaphore.release();
		}
		void Release() override
		{
			m_Semaphore.acquire();
			Collect();
			m_ResourceManager.Release();
			m_Semaphore.release();
		}

		void Collect();
		void RetainImage(ImageHandle const& image) { m_Images.push_back(image); }
		void RetainBuffer(BufferHandle const& buffer) { m_Buffers.push_back(buffer); }
		void RetainGraph(castl::shared_ptr<GPUGraph> const& graph)
		{
			// Keep the selection made for this submission even if the caller
			// subsequently assigns a new graph to the same object.
			m_SubmittedShaders.Prepare(*graph);
			m_Graph = graph;
		}
		void DropRecording() noexcept { m_SubmittedShaders.DropUnsubmitted(); m_Graph.reset(); }
		template<class Batch>
		bool RetainBatch(Batch const& batch, bool compute) noexcept
		{
			return m_SubmittedShaders.Accept(*m_Graph, batch, compute, true);
		}
		void BeginSubmission(EGPUQueueType queue) { m_TouchedQueues |= static_cast<uint32_t>(queue); }
		void Signal(ComPtr<ID3D12CommandQueue> const& directQueue,
			ComPtr<ID3D12CommandQueue> const& computeQueue, GraphSubmissionResult& result,
			uint64_t& directValue, uint64_t& computeValue);
		FrameBoundResourceManager& GetResourceManager() { return m_ResourceManager; }
		gpu_memory::Context ReadMemoryContext() const;
		D3D12MA::Allocator* StagingAllocator() const noexcept { return m_ResourceManager.StagingAllocator(); }
	private:
		enum class MemoryState : uint8_t { Idle, Recording, Submitted, Completed, Unknown };
		std::binary_semaphore m_Semaphore;
		ID3D12Fence* pFence;
		ID3D12Fence* pComputeFence;
		ComPtr<ID3D12Fence> m_DirectRetirementFence;
		ComPtr<ID3D12Fence> m_ComputeRetirementFence;
		uint64_t m_DirectFenceID = 0;
		uint64_t m_ComputeFenceID = 0;
		uint32_t m_TouchedQueues = 0;
		castl::shared_ptr<GPUGraph> m_Graph;
		ShaderSubmission m_SubmittedShaders;
		castl::vector<ImageHandle> m_Images;
		castl::vector<BufferHandle> m_Buffers;
		FrameBoundResourceManager m_ResourceManager;
		MemoryState m_MemoryState = MemoryState::Idle;
		bool m_CPULeased = false;
	};

	class GPUFrameManager : public D3D12SubobjectBase
	{
	public:
		using PFrameContext = castl::unique_ptr<FrameContext, castl::function<void(FrameContext*)>>;
		GPUFrameManager(RenderBackend_D3D12* app, uint64_t maxFrameCount = 1);
		PFrameContext TryAcquireSync(D3D12FenceWait& oldest);
		PFrameContext TryAcquireDeferred(D3D12FenceWait& oldest);
		HRESULT QueueWait(EGPUQueueType consumer, EGPUQueueType producer, uint64_t value);

		D3D12FenceWait Snapshot(GPUCompletionSet const& points) const;
		static GPUWaitStatus WaitPoints(D3D12FenceWait const& wait, uint64_t timeoutNs);
		D3D12FenceWait SubmitDrain();
		static void WaitDrain(D3D12FenceWait const& wait);
		void Signal(FrameContext& frame, GraphSubmissionResult& result);
		HRESULT SignalQueue(EGPUQueueType queue, ComPtr<ID3D12Fence>& outFence, uint64_t& outValue,
			GPUCompletionSet& outPoints, uint64_t generation, uintptr_t owner);
		bool Contains(GPUCompletionSet const& points) const;
		void ReadMemoryContexts(gpu_memory::Snapshot& snapshot,
			std::vector<std::pair<uint64_t, D3D12MA::Allocator*>>& allocators) const;
		void Collect();
		void MaintainCompleted();
		void WaitIdle();
		void Release() override;
	private:
		PFrameContext Acquire(FrameContext& context);
		uint64_t m_DirectValue = 0;
		uint64_t m_ComputeValue = 0;
		uint64_t m_NextSyncContext = 0;
		size_t m_NextDeferredContext = 0;
		size_t m_NextCacheCandidate = 0;
		cache_budget::Pressure m_UploadPressure;
		ComPtr<IDXGIAdapter3> m_BudgetAdapter;
		uint64_t m_MaxFrameContexts;
		castl::vector<FrameContext> m_FrameContexts;
		castl::vector<FrameContext> m_DeferredContexts;
		ComPtr<ID3D12Fence> m_FrameCounterFence;
		ComPtr<ID3D12Fence> m_ComputeCounterFence;
		ComPtr<ID3D12Fence> m_DirectDrainFence;
		ComPtr<ID3D12Fence> m_ComputeDrainFence;
		uint64_t m_DrainValue = 0;
	};
}
