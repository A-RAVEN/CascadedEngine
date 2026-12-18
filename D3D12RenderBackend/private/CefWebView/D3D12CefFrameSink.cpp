#include "D3D12CefFrameSink.h"

#include <RenderBackend_D3D12.h>
#include <Utils/InterfaceTranslation.h>
#include <algorithm>
#include <ResourceManagment/D3DImageObject.h>
#include <ResourceManagment/GPUResourceStates.h>

#include <cstdio>
#include <cstring>

namespace graphics_backend
{
	namespace
	{
		// CEF targets can outlive a resize through a graph or a managed texture lease.
		// Keep ownership on the same control block used by SubmissionOwner().
		class CefFrameTarget final : public D3DImageObject
		{
		public:
			using D3DImageObject::D3DImageObject;
			~CefFrameTarget() { Release(); }
		};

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
		// Device shutdown has drained the graph queues. Invalidate any remaining
		// leases before the descriptor pages and D3D12MA allocator disappear.
		for (auto const& weak : m_LiveTargets)
			if (auto image = weak.lock()) static_cast<CefFrameTarget*>(image.get())->Release();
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
		// CopyFrame has checked all dependencies on the previous target.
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
		try
		{
			auto const desc = GPUTextureDescriptor::Create(width, height, format);
			auto const native = GetResourceDescFromTextureDescriptor(desc,
				ETextureAccessType::eSampled | ETextureAccessType::eTransferDst);
			auto image = castl::make_shared<CefFrameTarget>(m_Backend);
			image->SetDescriptor(desc);
			image->SetGPUResource(m_Backend->GetMemoryManager().AllocGPUResource(native, D3D12_HEAP_TYPE_DEFAULT));
			image->SetSubmissionOwner(image);
			std::erase_if(m_LiveTargets, [](auto const& weak) { return weak.expired(); });
			m_LiveTargets.emplace_back(image);
			m_Target = std::move(image);
		}
		catch (HrException const& e)
		{
			error = "E_CEF_TARGET_ALLOC: " + HResultText(e.Error());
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
		if (m_Queue && m_Allocator && m_CommandList && m_Fence && m_FenceEvent)
		{
			return true;
		}
		if (m_Backend == nullptr || m_Backend->GetDevice() == nullptr)
		{
			error = "D3D12 设备为空";
			return false;
		}
		ID3D12Device* device = m_Backend->GetDevice().Get();
		decltype(m_Queue) queue{};
		decltype(m_Allocator) allocator{};
		decltype(m_CommandList) commandlist{};
		decltype(m_Fence) fence{};
		decltype(m_FenceEvent) fenceevent{};
		D3D12_COMMAND_QUEUE_DESC queueDesc = {};
		queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
		HRESULT hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
		if (FAILED(hr) || queue == nullptr)
		{
			error = "CreateCommandQueue 失败：" + HResultText(hr);
			return false;
		}
		hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
		if (FAILED(hr) || allocator == nullptr)
		{
			error = "CreateCommandAllocator 失败：" + HResultText(hr);
			return false;
		}
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
		hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
		                               IID_PPV_ARGS(&commandList));
		if (FAILED(hr) || commandList == nullptr)
		{
			error = "CreateCommandList 失败：" + HResultText(hr);
			return false;
		}
		hr = commandList.As(&commandlist);
		if (FAILED(hr) || commandlist == nullptr)
		{
			error = "ID3D12GraphicsCommandList7 取不到（增强屏障不可用）：" + HResultText(hr);
			return false;
		}
		hr = commandlist->Close();
		if (FAILED(hr))
		{
			error = "首次 Close 失败：" + HResultText(hr);
			return false;
		}
		hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
		if (FAILED(hr) || fence == nullptr)
		{
			error = "CreateFence 失败：" + HResultText(hr);
			return false;
		}
		fenceevent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (fenceevent == nullptr)
		{
			error = "CreateEventW 失败";
			return false;
		}
		m_Queue = std::move(queue);
		m_Allocator = std::move(allocator);
		m_CommandList = std::move(commandlist);
		m_Fence = std::move(fence);
		m_FenceEvent = std::move(fenceevent);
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

	bool D3D12CefFrameSink::CopyFrame(uint64_t sharedHandle, CefFrameTextureDesc& desc, CefFrameCopyProbe* probe,
	                                  char* error,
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
		if ((desc.width && sourceDesc.Width != desc.width) || (desc.height && sourceDesc.Height != desc.height) ||
		    sourceDesc.Width == 0 || sourceDesc.Width > UINT32_MAX || !sourceDesc.Height ||
		    sourceDesc.MipLevels != 1 || sourceDesc.DepthOrArraySize != 1 || sourceDesc.SampleDesc.Count != 1)
		{
			failure = "E_CEF_TEXTURE_DESC: incompatible D3D12 source";
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		desc.width = static_cast<uint32_t>(sourceDesc.Width);
		desc.height = sourceDesc.Height;
		desc.dxgiFormat = static_cast<int32_t>(sourceDesc.Format);
		desc.mipLevels = desc.arraySize = desc.sampleCount = 1;
		LUID luid{};
		auto const expected = device->GetAdapterLuid();
		Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
		hr = m_Backend->GetAdapter()->GetParent(IID_PPV_ARGS(&factory));
		if (SUCCEEDED(hr))
			hr = factory->GetSharedResourceAdapterLuid(reinterpret_cast<HANDLE>(sharedHandle), &luid);
		if (FAILED(hr) || luid.HighPart != expected.HighPart || luid.LowPart != expected.LowPart)
		{
			failure = "E_CEF_ADAPTER_MISMATCH: shared handle LUID check " + HResultText(hr);
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		desc.adapterLuid = (uint64_t(uint32_t(luid.HighPart)) << 32) | luid.LowPart;
		if (!GetAdapterIds(&desc.adapterVendorId, &desc.adapterDeviceId))
		{
			CopyError(error, errorCapacity, "E_CEF_ADAPTER: D3D12 device unavailable");
			return Fail("E_CEF_ADAPTER: D3D12 device unavailable");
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

		if (m_TargetRaw)
		{
			auto const prior = static_cast<D3DImageObject*>(m_TargetRaw)->GraphAccess().Dependencies(true);
			if (m_Backend->WaitGraphPoints(prior, 10'000'000'000ull) != GPUWaitStatus::Complete)
			{
				CopyError(error, errorCapacity, "CEF target still has pending graph use");
				return Fail("CEF target still has pending graph use");
			}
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

		auto const state = image->GetResourceState();
		auto const before = DetermineResourceBarrierUsageStates(state);
		if (state.isComputeQueueLocal() && before.queueLocalLayoutState != before.layoutState)
		{
			CopyError(error, errorCapacity, "CEF target has a compute-queue-only layout");
			return Fail("CEF target has a compute-queue-only layout");
		}

		Microsoft::WRL::ComPtr<ID3D12Resource> rows;
		const UINT rowPitch = (desc.width * 4u + 255u) & ~255u;
		const UINT stride = (rowPitch + 511u) & ~511u;
		if (probe)
		{
			auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
			auto buffer = CD3DX12_RESOURCE_DESC::Buffer(stride * 2ull);
			hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rows));
			if (FAILED(hr))
			{
				failure = "E_CEF_PROBE_ALLOC: " + HResultText(hr);
				CopyError(error, errorCapacity, failure);
				return Fail(failure);
			}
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
		if (!probe || !probe->omitCopy) m_CommandList->CopyResource(target, source.Get());
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
		if (probe)
		{
			barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
			m_CommandList->ResourceBarrier(1, &barrier);
			barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
			const UINT y = probe->Row(desc.height);
			const D3D12_BOX box{0, y, 0, desc.width, y + 1, 1};
			for (UINT i = 0; i < 2; ++i)
			{
				const D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{
					i * stride, {sourceDesc.Format, desc.width, 1, 1, rowPitch}};
				const CD3DX12_TEXTURE_COPY_LOCATION dest(rows.Get(), footprint);
				const CD3DX12_TEXTURE_COPY_LOCATION src(i ? target : source.Get(), 0u);
				m_CommandList->CopyTextureRegion(&dest, 0, 0, 0, &src, &box);
			}
		}
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
		m_CommandList->ResourceBarrier(1, &barrier);
		// Publish an explicit shader-readable layout. UNDEFINED would discard
		// the freshly copied pixels on a graph transition or direct readback.
		D3D12_TEXTURE_BARRIER sampled{};
		sampled.SyncBefore = D3D12_BARRIER_SYNC_COPY;
		sampled.SyncAfter = D3D12_BARRIER_SYNC_PIXEL_SHADING;
		sampled.AccessBefore = D3D12_BARRIER_ACCESS_COMMON;
		sampled.AccessAfter = D3D12_BARRIER_ACCESS_SHADER_RESOURCE;
		sampled.LayoutBefore = D3D12_BARRIER_LAYOUT_COMMON;
		sampled.LayoutAfter = D3D12_BARRIER_LAYOUT_SHADER_RESOURCE;
		sampled.pResource = target;
		sampled.Subresources = CD3DX12_BARRIER_SUBRESOURCE_RANGE(UINT_MAX);
		CD3DX12_BARRIER_GROUP sampledGroup(1, &sampled);
		m_CommandList->Barrier(1, &sampledGroup);
		if (!SubmitAndWait(source.Get(), failure))
		{
			if (m_UnconfirmedSource)
			{
				// The external frame cannot be returned to CEF while the GPU can read it.
				m_Backend->m_GraphSubmissionFailed = true;
				if (SUCCEEDED(device->GetDeviceRemovedReason()))
				{
					try
					{
						ThrowIfFailed(m_Queue->Signal(m_Fence.Get(), ++m_FenceValue));
						WaitForGraphFence(device, m_Fence.Get(), m_FenceValue);
					}
					catch (...)
					{
						if (SUCCEEDED(device->GetDeviceRemovedReason())) std::terminate();
					}
				}
				m_UnconfirmedSource.Reset();
			}
			CopyError(error, errorCapacity, failure);
			return Fail(failure);
		}
		image->GraphAccess().Clear();
		ResourceState sampledState{};
		sampledState.isImage = true;
		sampledState.shaderStages = EShaderTypeMask::eFrag;
		sampledState.resourceAccess = ShaderCompilerSlang::EShaderResourceAccess::eReadOnly;
		sampledState.resourceUsage = EResourceUsage::eShaderResource;
		sampledState.queueTypes = EGPUQueueType::eDirect;
		image->ApplyResourceState(sampledState);
		++completedCopies_;
		if (probe)
		{
			void* mapped = nullptr;
			hr = rows->Map(0, nullptr, &mapped);
			if (FAILED(hr))
			{
				failure = "E_CEF_PROBE_MAP: " + HResultText(hr);
				CopyError(error, errorCapacity, failure);
				return Fail(failure);
			}
			probe->matched = std::memcmp(mapped, static_cast<char*>(mapped) + stride, desc.width * 4u) == 0;
			rows->Unmap(0, nullptr);
		}
		return true;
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
