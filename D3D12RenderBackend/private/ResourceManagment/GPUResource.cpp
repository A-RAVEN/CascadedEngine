#pragma once
#include <CASTL/CATypeTraits.h>
#include "GPUResource.h"

namespace graphics_backend
{
	GPUResource::GPUResource(RenderBackend_D3D12* app) : 
		D3D12SubobjectBase(app)
		, m_Allocation(nullptr)
	{

	}
	GPUResource::GPUResource(D3D12SubobjectBase* parent) : 
		D3D12SubobjectBase(parent->GetApp())
		, m_Allocation(nullptr)
	{

	}
	GPUResource::GPUResource(GPUResource&& other) noexcept = default;
	GPUResource& GPUResource::operator=(GPUResource&& other) noexcept
	{
		if (this != &other)
		{
			Release();
			D3D12SubobjectBase::operator=(std::move(other));
			m_AllocationOwner = std::move(other.m_AllocationOwner);
			m_Allocation = std::move(other.m_Allocation);
		}
		return *this;
	}
	void GPUResource::SetAllocation(D3D12MA::Allocation* allocation, D3D12MA::Allocator* owner)
	{
		Release();
		m_AllocationOwner = owner;
		m_Allocation.Attach(allocation);
	}
	void GPUResource::Release()
	{
		m_Allocation.Reset();
		m_AllocationOwner.Reset();
	}
	D3D12MA::Allocation* GPUResource::GetAllocation() const
	{
		return m_Allocation.Get();
	}
	ID3D12Resource* GPUResource::GetResource() const
	{
		return m_Allocation ? m_Allocation->GetResource() : nullptr;
	}
}