#include "D3D12CefFrameSink.h"

#include <RenderBackend_D3D12.h>
#include <ResourceManagment/D3DImageObject.h>
#include <ResourceManagment/GPUResourceStates.h>

#include <cstdio>
#include <cstring>

namespace graphics_backend
{
	namespace
	{
		std::string HResultText(HRESULT value)
		{
			char buffer[24] = {};
			std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned int>(value));
			return buffer;
		}

		void CopyError(char* destination, uint32_t capacity, std::string const& text)
		{
			if (destination == nullptr || capacity == 0)
			{
				return;
			}
			const size_t count = (text.size() < capacity - 1) ? text.size() : capacity - 1;
			std::memcpy(destination, text.data(), count);
			destination[count] = '\0';
		}
	}  // namespace

	D3D12CefFrameSink::D3D12CefFrameSink(RenderBackend_D3D12* backend) : m_Backend(backend) {}

	D3D12CefFrameSink::~D3D12CefFrameSink()
	{
		Release();
	}

	bool D3D12CefFrameSink::GetAdapterIds(uint32_t* vendorId, uint32_t* deviceId)
	{
		if (m_Backend == nullptr || m_Backend->GetAdapter() == nullptr)
		{
			return false;
		}
		DXGI_ADAPTER_DESC1 desc{};
		if (FAILED(m_Backend->GetAdapter()->GetDesc1(&desc)))
		{
			return false;
		}
		if (vendorId != nullptr)
		{
			*vendorId = desc.VendorId;
		}
		if (deviceId != nullptr)
		{
			*deviceId = desc.DeviceId;
		}
		return true;
	}

	void D3D12CefFrameSink::ReleaseTarget()
	{
		m_Target.reset();
		m_TargetRaw = nullptr;
		m_TargetWidth = 0;
		m_TargetHeight = 0;
		m_TargetFormat = 0;
	}

	bool D3D12CefFrameSink::EnsureTarget(uint32_t width, uint32_t height, uint32_t dxgiFormat, std::string& error)
	{
		if (m_Target != nullptr && m_TargetWidth == width && m_TargetHeight == height &&
		    m_TargetFormat == dxgiFormat)
		{
			return true;
		}
		// 面板内容区尺寸变化 ⇒ 重建 pooled 目标（3.3 的尺寸跟随路径）。旧目标可能仍被上一帧的
		// ImGui 采样图引用，先等 GPU 空闲再释放；不等会在 GPU 还读它时把内存还掉
		// （`DockingSceneTarget.EnsureSize` 对同一个“帧间重建外部纹理”问题用同一处置）。
		if (m_Target != nullptr && m_Backend != nullptr)
		{
			m_Backend->WaitIdle();
		}
		ReleaseTarget();
		ETextureFormat format = ETextureFormat::E_B8G8R8A8_UNORM;
		if (dxgiFormat == static_cast<uint32_t>(DXGI_FORMAT_B8G8R8A8_UNORM))
		{
			format = ETextureFormat::E_B8G8R8A8_UNORM;
		}
		else if (dxgiFormat == static_cast<uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM))
		{
			format = ETextureFormat::E_R8G8B8A8_UNORM;
		}
		else
		{
			error = "目标纹理格式不支持：DXGI_FORMAT=" + std::to_string(dxgiFormat);
			return false;
		}
		// pooled 目标：只在尺寸/格式变化时重建；eSampled 让后端能把它当 SRV 采样，
		// eTransferDst 是本类写它所需的用途。**不带** ALLOW_SIMULTANEOUS_ACCESS（spec MUST）。
		m_Target = m_Backend->CreateGPUTexture(
			GPUTextureDescriptor::Create(width, height, format),
			ETextureAccessType::eSampled | ETextureAccessType::eTransferDst);
		if (m_Target == nullptr)
		{
			error = "CreateGPUTexture 返回空（" + std::to_string(width) + "x" + std::to_string(height) + "）";
			return false;
		}
		m_TargetRaw = m_Target.get();
		m_TargetWidth = width;
		m_TargetHeight = height;
		m_TargetFormat = dxgiFormat;
		m_Target->SetName("CefPanelFrame");
		return true;
	}

	bool D3D12CefFrameSink::EnsureCommandObjects(std::string& error)
	{
		if (m_Queue != nullptr && m_CommandList != nullptr && m_Fence != nullptr)
		{
			return true;
		}
		if (m_Backend == nullptr || m_Backend->GetDevice() == nullptr)
		{
			error = "D3D12 设备为空";
			return false;
		}
		ID3D12Device* device = m_Backend->GetDevice().Get();
		D3D12_COMMAND_QUEUE_DESC queueDesc = {};
		queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
		HRESULT hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_Queue));
		if (FAILED(hr) || m_Queue == nullptr)
		{
			error = "CreateCommandQueue 失败：" + HResultText(hr);
			return false;
		}
		hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_Allocator));
		if (FAILED(hr) || m_Allocator == nullptr)
		{
			error = "CreateCommandAllocator 失败：" + HResultText(hr);
			return false;
		}
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
		hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_Allocator.Get(), nullptr,
		                               IID_PPV_ARGS(&commandList));
		if (FAILED(hr) || commandList == nullptr)
		{
			error = "CreateCommandList 失败：" + HResultText(hr);
			return false;
		}
		hr = commandList.As(&m_CommandList);
		if (FAILED(hr) || m_CommandList == nullptr)
		{
			error = "ID3D12GraphicsCommandList7 取不到（增强屏障不可用）：" + HResultText(hr);
			return false;
		}
		hr = m_CommandList->Close();
		if (FAILED(hr))
		{
			error = "首次 Close 失败：" + HResultText(hr);
			return false;
		}
		hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_Fence));
		if (FAILED(hr) || m_Fence == nullptr)
		{
			error = "CreateFence 失败：" + HResultText(hr);
			return false;
		}
		m_FenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (m_FenceEvent == nullptr)
		{
			error = "CreateEventW 失败";
			return false;
		}
		return true;
	}

	bool D3D12CefFrameSink::SubmitAndWait(ID3D12Resource* source, std::string& error)
	{
		const HRESULT closeResult = m_CommandList->Close();
		if (FAILED(closeResult))
		{
			error = "Close 命令列表失败：" + HResultText(closeResult);
			return false;
		}
		ID3D12CommandList* lists[] = {m_CommandList.Get()};
		m_UnconfirmedSource = source;
		m_Queue->ExecuteCommandLists(1, lists);
		++m_FenceValue;
		HRESULT hr = m_Queue->Signal(m_Fence.Get(), m_FenceValue);
		if (FAILED(hr))
		{
			error = "队列 Signal 失败：" + HResultText(hr);
			return false;
		}
		if (m_Fence->GetCompletedValue() < m_FenceValue)
		{
			hr = m_Fence->SetEventOnCompletion(m_FenceValue, m_FenceEvent);
			if (FAILED(hr))
			{
				error = "SetEventOnCompletion 失败：" + HResultText(hr);
				return false;
			}
			const DWORD wait = WaitForSingleObject(m_FenceEvent, 10000);
			if (wait != WAIT_OBJECT_0)
			{
				error = "等待 GPU 完成超时（10 秒，WaitForSingleObject=" + std::to_string(wait) + "）";
				return false;
			}
		}
		auto const deviceStatus = m_Backend->GetDevice()->GetDeviceRemovedReason();
		if (FAILED(deviceStatus) || m_Fence->GetCompletedValue() == UINT64_MAX)
		{
			error = "CEF copy device was removed: " + HResultText(deviceStatus);
			return false;
		}
		m_UnconfirmedSource.Reset();
		return true;
	}

	bool D3D12CefFrameSink::CopyFrame(uint64_t sharedHandle, CefFrameTextureDesc const& desc, char* error,
	                                  uint32_t errorCapacity)
	{
		m_LastError.clear();
		std::string failure;
		if (sharedHandle == 0)
		{
			CopyError(error, errorCapacity, "共享句柄为空");
			return Fail("共享句柄为空");
		}
		if (!m_Backend)
		{
			CopyError(error, errorCapacity, "D3D12 backend unavailable");
			return Fail("D3D12 backend unavailable");
		}
		// The CEF queue is separate. Serialize this synchronous write with
		// native graph admission so no graph can acquire a new sampled use.
		std::lock_guard gate(m_Backend->m_GraphSubmissionMutex);
		if (m_Backend->m_GraphClosing || m_Backend->m_GraphSubmissionFailed || !m_Backend->GetDevice())
		{
			CopyError(error, errorCapacity, "D3D12 graph submissions are closed");
			return Fail("D3D12 graph submissions are closed");
		}
		std::string setupError;
		if (!EnsureCommandObjects(setupError))
		{
			CopyError(error, errorCapacity, setupError);
			return Fail(setupError);
		}

		ID3D12Device* device = m_Backend->GetDevice().Get();
		Microsoft::WRL::ComPtr<ID3D12Resource> source;
		HRESULT hr = device->OpenSharedHandle(reinterpret_cast<HANDLE>(sharedHandle), IID_PPV_ARGS(&source));
		if (FAILED(hr) || source == nullptr)
		{
			failure = "OpenSharedHandle 失败：" + HResultText(hr);
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		const D3D12_RESOURCE_DESC sourceDesc = source->GetDesc();
		if (sourceDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D)
		{
			failure = "源资源不是 TEXTURE2D";
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		if (sourceDesc.Width != desc.width || sourceDesc.Height != desc.height)
		{
			failure = "D3D12 源尺寸 " + std::to_string(sourceDesc.Width) + "x" +
			          std::to_string(sourceDesc.Height) + " 与 D3D11 描述 " + std::to_string(desc.width) + "x" +
			          std::to_string(desc.height) + " 不符";
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		if (sourceDesc.Format != static_cast<DXGI_FORMAT>(desc.dxgiFormat))
		{
			failure = "D3D12 源格式 " + std::to_string(static_cast<int>(sourceDesc.Format)) + " 与 D3D11 格式 " +
			          std::to_string(desc.dxgiFormat) + " 不符";
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		// 源纹理是 D3D11 共享纹理互操作：平台会标 ALLOW_SIMULTANEOUS_ACCESS，按同时可访问处理、
		// 全程保持 COMMON（不做源屏障）。这里只记录一次（spec：记录源状态）。
		const bool sourceSimultaneous =
			(sourceDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) != 0;
		if (!m_SourceFlagLogged)
		{
			CA_LOG("[CefWebView] D3D12 源纹理 Flags=0x{:08X}（ALLOW_SIMULTANEOUS_ACCESS={}；"
			       "D3D11 共享纹理互操作常态，源全程 COMMON，不做状态转换）",
			       static_cast<unsigned int>(sourceDesc.Flags), sourceSimultaneous ? 1 : 0);
			m_SourceFlagLogged = true;
		}

		if (!EnsureTarget(desc.width, desc.height, static_cast<uint32_t>(sourceDesc.Format), setupError))
		{
			CopyError(error, errorCapacity, setupError);
			return Fail(setupError);
		}
		auto* image = static_cast<D3DImageObject*>(m_TargetRaw);
		if (image == nullptr)
		{
			failure = "目标纹理不是 D3DImageObject";
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		ID3D12Resource* target = image->GetGPUResource().GetResource();
		if (target == nullptr)
		{
			failure = "目标纹理没有 ID3D12Resource";
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		const D3D12_RESOURCE_DESC targetDesc = target->GetDesc();
		if ((targetDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) != 0)
		{
			failure = "目标纹理含 ALLOW_SIMULTANEOUS_ACCESS（pooled 目标必须为 NONE）";
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}

		auto const prior = image->GraphAccess().Dependencies(true);
		if (m_Backend->WaitGraphPoints(prior, 10'000'000'000ull) != GPUWaitStatus::Complete)
		{
			CopyError(error, errorCapacity, "CEF target still has pending graph use");
			return Fail("CEF target still has pending graph use");
		}
		auto const state = image->GetResourceState();
		auto const before = DetermineResourceBarrierUsageStates(state);
		if (state.isComputeQueueLocal() && before.queueLocalLayoutState != before.layoutState)
		{
			CopyError(error, errorCapacity, "CEF target has a compute-queue-only layout");
			return Fail("CEF target has a compute-queue-only layout");
		}

		hr = m_Allocator->Reset();
		if (FAILED(hr))
		{
			failure = "命令分配器 Reset 失败：" + HResultText(hr);
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		hr = m_CommandList->Reset(m_Allocator.Get(), nullptr);
		if (FAILED(hr))
		{
			failure = "命令列表 Reset 失败：" + HResultText(hr);
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		// A graph may leave the texture in SHADER_RESOURCE instead of
		// COMMON. Use the known graph layout before the legacy CEF copy.
		if (!state.isUndefined())
		{
			D3D12_TEXTURE_BARRIER handoff{};
			handoff.SyncBefore = before.barrierSync;
			handoff.SyncAfter = D3D12_BARRIER_SYNC_COPY;
			handoff.AccessBefore = before.accessState;
			handoff.AccessAfter = D3D12_BARRIER_ACCESS_COMMON;
			handoff.LayoutBefore = before.queueLocalLayoutState;
			handoff.LayoutAfter = D3D12_BARRIER_LAYOUT_COMMON;
			handoff.pResource = target;
			handoff.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);
			CD3DX12_BARRIER_GROUP group(1, &handoff);
			m_CommandList->Barrier(1, &group);
		}
		// The shared D3D11 source remains in COMMON; preserve the legacy
		// CEF copy path for the target after the handoff.
		D3D12_RESOURCE_BARRIER barrier = {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
		barrier.Transition.pResource = target;
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
		m_CommandList->ResourceBarrier(1, &barrier);
		m_CommandList->CopyResource(target, source.Get());
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
		m_CommandList->ResourceBarrier(1, &barrier);
		if (!SubmitAndWait(source.Get(), failure))
		{
			if (m_UnconfirmedSource) m_Backend->m_GraphSubmissionFailed = true;
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		image->GraphAccess().Clear();
		// 内容已被本类整帧覆盖：把引擎记录的状态重置成 InitializedState（UNDEFINED 起跳），
		// 下一次引擎为采样发屏障时不会拿旧 layout 与实际 COMMON 对不上。
		image->ApplyResourceState(ResourceState::InitializedState());
		return true;
	}

	GPUTexture* D3D12CefFrameSink::TargetTexture()
	{
		return m_TargetRaw;
	}

	void D3D12CefFrameSink::Release()
	{
		if (m_UnconfirmedSource)
		{
			auto const device = m_Backend->GetDevice();
			if (device && SUCCEEDED(device->GetDeviceRemovedReason()))
			{
				try
				{
					ThrowIfFailed(m_Queue->Signal(m_Fence.Get(), ++m_FenceValue));
					WaitForGraphFence(device.Get(), m_Fence.Get(), m_FenceValue);
				}
				catch (...)
				{
					if (SUCCEEDED(device->GetDeviceRemovedReason())) throw;
				}
			}
			m_UnconfirmedSource.Reset();
		}
		ReleaseTarget();
		if (m_FenceEvent != nullptr)
		{
			CloseHandle(m_FenceEvent);
			m_FenceEvent = nullptr;
		}
		m_CommandList.Reset();
		m_Allocator.Reset();
		m_Queue.Reset();
		m_Fence.Reset();
	}

	D3D12CefFrameSinkProvider::D3D12CefFrameSinkProvider(RenderBackend_D3D12* backend) : m_Backend(backend) {}

	D3D12CefFrameSinkProvider::~D3D12CefFrameSinkProvider() = default;

	ICefFrameSink* D3D12CefFrameSinkProvider::GetCefFrameSink()
	{
		if (m_Backend == nullptr || !m_Backend->DeviceInited())
		{
			return nullptr;
		}
		if (m_Sink == nullptr)
		{
			m_Sink = std::make_unique<D3D12CefFrameSink>(m_Backend);
		}
		return m_Sink.get();
	}
}  // namespace graphics_backend
