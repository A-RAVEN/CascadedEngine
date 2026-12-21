#pragma once
#include <Utils/D3D12SubobjectBase.h>
#include <GPUMemoryLedger.h>
#include "D3D12MemAlloc.h"

namespace graphics_backend
{
	class GPUResource : public D3D12SubobjectBase
	{
	public:
		GPUResource(RenderBackend_D3D12* app);
		~GPUResource() { GPUResource::Release(); }
		GPUResource(D3D12SubobjectBase* parent);
		GPUResource(GPUResource&& other) noexcept;
		GPUResource& operator=(GPUResource&& other) noexcept;
		void SetAllocation(D3D12MA::Allocation* allocation, D3D12MA::Allocator* owner,
			gpu_memory::Receipt receipt);
		void Release() override;
		D3D12MA::Allocation* GetAllocation() const;
		ID3D12Resource* GetResource() const;
	private:
		ComPtr<D3D12MA::Allocator> m_AllocationOwner;
		ComPtr<D3D12MA::Allocation> m_Allocation;
		gpu_memory::Receipt m_MemoryReceipt;
	};
}
