#include <GraphSubmissionProbe.h>
#include "FrameBoundResourceManager.h"
#include <RenderBackend_D3D12.h>

namespace graphics_backend
{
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
	}

	GPUFrameManager::GPUFrameManager(RenderBackend_D3D12* app, uint64_t maxFrameCount)
		: D3D12SubobjectBase(app), m_MaxFrameContexts(maxFrameCount)
	{
		CA_ASSERT_BREAK(maxFrameCount > 0, "Max Frame Contexts Must Be Greater Than 0");
		app->OnDeviceInit([this]()
		{
			GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_FrameCounterFence));
			GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_ComputeCounterFence));
			m_FrameCounterFence->SetName(L"GlobalDirectFrameCounterFence");
			m_ComputeCounterFence->SetName(L"GlobalComputeFrameCounterFence");
			m_FrameContexts.reserve(m_MaxFrameContexts);
			for (int i = 0; i < m_MaxFrameContexts; ++i)
			{
				m_FrameContexts.emplace_back(GetApp(), m_FrameCounterFence.Get(), m_ComputeCounterFence.Get());
			}
		});
	}

	GPUFrameManager::PFrameContext GPUFrameManager::AquireFrameContext()
	{
		uint64_t currentFrame = m_FrameIndex;
		++m_FrameIndex;
		uint64_t contextID = currentFrame % m_MaxFrameContexts;
		FrameContext& context = m_FrameContexts[contextID];
		context.Aquire(currentFrame);
		return PFrameContext(&context, [this](FrameContext* pContext)
		{
			pContext->Reset();
		});
	}

	static void WaitForGraphFenceImpl(ID3D12Device* device, ID3D12Fence* fence, uint64_t value, char const* stage)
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
		WaitForGraphFenceImpl(device, fence, value, "gpuQuery");
	}

	void FrameContext::GPUWaitIdle()
	{
		WaitForGraphFenceImpl(GetDevice().Get(), pFence, m_DirectFenceID, "slotWait");
		WaitForGraphFenceImpl(GetDevice().Get(), pComputeFence, m_ComputeFenceID, "slotWait");
	}

	void FrameContext::Signal(ComPtr<ID3D12CommandQueue> const& directQueue,
		ComPtr<ID3D12CommandQueue> const& computeQueue, GraphSubmissionResult& result)
	{
		auto signal = [&](EGPUQueueType type, ID3D12CommandQueue* queue, ID3D12Fence* fence, uint64_t& fenceID)
		{
			uint32_t const bit = static_cast<uint32_t>(type);
			if ((m_TouchedQueues & bit) == 0) return;
			HRESULT const hr = queue->Signal(fence, m_NextFenceID);
			if (FAILED(hr))
			{
				result.Fail(GraphError::Signal);
				return;
			}

			fenceID = m_NextFenceID;
			m_TouchedQueues &= ~bit;
			result.Signaled(type);
			uint64_t const completed = fence->GetCompletedValue();
			if (completed == UINT64_MAX || FAILED(GetDevice()->GetDeviceRemovedReason()))
				result.Fail(GraphError::DeviceLost);
			else if (completed >= fenceID)
				result.Completed(type);
		};

		signal(EGPUQueueType::eDirect, directQueue.Get(), pFence, m_DirectFenceID);
		signal(EGPUQueueType::eCompute, computeQueue.Get(), pComputeFence, m_ComputeFenceID);
	}

	void GPUFrameManager::WaitIdle()
	{
		++m_FrameIndex;
		ThrowIfFailed(GetApp()->GetDirectQueue()->Signal(m_FrameCounterFence.Get(), m_FrameIndex));
		ThrowIfFailed(GetApp()->GetComputeQueue()->Signal(m_ComputeCounterFence.Get(), m_FrameIndex));
		WaitForGraphFenceImpl(GetDevice().Get(), m_FrameCounterFence.Get(), m_FrameIndex, "idleWait");
		WaitForGraphFenceImpl(GetDevice().Get(), m_ComputeCounterFence.Get(), m_FrameIndex, "idleWait");
	}

	void GPUFrameManager::Release()
	{
		for (auto& context : m_FrameContexts)
		{
			context.Release();
		}
		m_FrameContexts.clear();
		m_FrameCounterFence.Reset();
		m_ComputeCounterFence.Reset();
	}

}