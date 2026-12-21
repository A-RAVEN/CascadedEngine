#include "CommandListManager.h"
#include "RenderBackend_D3D12.h"

namespace graphics_backend
{
	CommandListManager::CommandListManager(RenderBackend_D3D12* app) : D3D12SubobjectBase(app),
		m_DirectAllocator(app, D3D12_COMMAND_LIST_TYPE_DIRECT),
		m_BundleAllocator(app, D3D12_COMMAND_LIST_TYPE_BUNDLE),
		m_ComputeAllocator(app, D3D12_COMMAND_LIST_TYPE_COMPUTE),
		m_CopyAllocator(app, D3D12_COMMAND_LIST_TYPE_COPY)
	{
	}

	void CommandListManager::Release()
	{
		m_DirectAllocator.Release();
		m_BundleAllocator.Release();
		m_ComputeAllocator.Release();
		m_CopyAllocator.Release();
	}
	void CommandListManager::Reset()
	{
		m_DirectAllocator.Reset();
		m_BundleAllocator.Reset();
		m_ComputeAllocator.Reset();
		m_CopyAllocator.Reset();
	}
	ID3D12GraphicsCommandList7* CommandListManager::DirectCommand()
	{
		return m_DirectAllocator.Alloc();
	}
	ID3D12GraphicsCommandList7* CommandListManager::BundleCommand()
	{
		return m_BundleAllocator.Alloc();

	}
	ID3D12GraphicsCommandList7* CommandListManager::ComputeCommand()
	{
		return m_ComputeAllocator.Alloc();

	}
	ID3D12GraphicsCommandList7* CommandListManager::CopyCommand()
	{
		return m_CopyAllocator.Alloc();

	}
	PooledCommandAllocator::PooledCommandAllocator(RenderBackend_D3D12* app, D3D12_COMMAND_LIST_TYPE cmdType)
		: D3D12SubobjectBase(app)
		, m_AllocatorType(cmdType)
	{
		app->OnDeviceInit([this]()
		{
			ThrowIfFailed(GetDevice()->CreateCommandAllocator(m_AllocatorType, IID_PPV_ARGS(&m_Allocator)));
		});
	}
	ID3D12GraphicsCommandList7* PooledCommandAllocator::Alloc()
	{
		if (m_InUseCount < m_CommandLists.size())
		{
			auto cmd = m_CommandLists[m_InUseCount];
			auto const hr = cmd->Reset(m_Allocator.Get(), nullptr);
			if (SUCCEEDED(hr))
			{
				++m_InUseCount;
				return cmd;
			}
			// A command list whose Close failed can never be reset. Evict only
			// this idle entry; the prefix still belongs to the current recording.
			m_CommandLists[m_InUseCount] = m_CommandLists.back();
			m_CommandLists.pop_back();
			cmd->Release();
			ThrowIfFailed(hr);
		}
		ComPtr<ID3D12GraphicsCommandList7> commandList;
		ThrowIfFailed(GetDevice()->CreateCommandList(0,
			m_AllocatorType, m_Allocator.Get(), nullptr, IID_PPV_ARGS(&commandList)));
		m_CommandLists.push_back(commandList.Get());
		++m_InUseCount;
		return commandList.Detach();
	}
	void PooledCommandAllocator::Reset()
	{
		if (m_InUseCount == 0) return;
		ThrowIfFailed(m_Allocator->Reset());
		m_InUseCount = 0;
	}
	void PooledCommandAllocator::Release()
	{
		// Frame teardown has already drained the queues or confirmed device
		// removal. Recycling the native allocator is unnecessary here.
		m_InUseCount = 0;
		for (auto& cmd : m_CommandLists)
		{
			cmd->Release();
		}
		m_CommandLists.clear();
		m_Allocator.Reset();
	}
}
