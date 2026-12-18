#pragma once
#include <GPUTexture.h>
#include "GPUResource.h" 
#include <ResourceManagment/GPUResourceStates.h>
#include <CASTL/CAMutex.h>

namespace graphics_backend
{
	class D3DImageObject : public GPUTexture, public D3D12SubobjectBase
	{
	public:
		D3DImageObject(RenderBackend_D3D12* app);
		~D3DImageObject() { Release(); }
		void Release();
		D3DImageObject& operator=(D3DImageObject&& other) noexcept = default;

		virtual GPUTextureDescriptor const& GetDescriptor() const override;
		virtual void SetName(castl::string const& name) override;
		virtual castl::string const& GetName() const override;

		void SetGPUResource(GPUResource&& resource);
		void SetDescriptor(GPUTextureDescriptor const& desc);
		ResourceState const& GetResourceState() const { return m_LastResourceState; }
		ResourceState& GetResourceState() { return m_LastResourceState; }
		void ApplyResourceState(ResourceState const& state) { m_LastResourceState = state; }
		GPUResource const& GetGPUResource() const { return m_Resource; }

		DescriptorAllocation const& EnsureResourceView(EResourceViewType viewType, GPUTextureView const& textureView);
		DescriptorAllocation const& EnsureSRV(GPUTextureView const& textureView);
		DescriptorAllocation const& EnsureUAV(GPUTextureView const& textureView);
		DescriptorAllocation const& EnsureRTV(GPUTextureView const& textureView);
		DescriptorAllocation const& EnsureDSV(GPUTextureView const& textureView);
	GPUResourceAccess& GraphAccess() { return m_GraphAccess; }
		void SetSubmissionOwner(castl::shared_ptr<GPUTexture> const& owner,
			std::shared_ptr<CPUDescriptorAllocatorSet> const& descriptorOwner, ETextureAccessTypeFlags usage)
		{
			m_SubmissionOwner = owner;
			m_DescriptorOwner = descriptorOwner;
			m_Usage = usage;
		}
		castl::shared_ptr<GPUTexture> SubmissionOwner() const { return m_SubmissionOwner.lock(); }
		bool CanReceiveTransfer() const { return bool(m_Usage & ETextureAccessTypeFlags(ETextureAccessType::eTransferDst)); }
	private:
		ETextureAccessTypeFlags m_Usage{};
		GPUResourceAccess m_GraphAccess;
		castl::weak_ptr<GPUTexture> m_SubmissionOwner;
		std::shared_ptr<CPUDescriptorAllocatorSet> m_DescriptorOwner;
		mutable castl::shared_mutex m_SharedMutex;
		GPUResource m_Resource;
		GPUTextureDescriptor m_Descriptor{};
		castl::string m_Name = { "" };
		ResourceState m_LastResourceState;
		TextureResourceViews m_CachedResourceViews;
	};
}