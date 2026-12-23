#pragma once
#include <GPUBuffer.h>
#include "GPUResource.h" 
#include <ResourceManagment/GPUResourceStates.h>
#include <array>

namespace graphics_backend
{
	class D3DBufferObject : public GPUBuffer, public D3D12SubobjectBase
	{
	public:
		D3DBufferObject(RenderBackend_D3D12* app);
		D3DBufferObject(D3DBufferObject const&) = delete;
		D3DBufferObject& operator=(D3DBufferObject const&) = delete;
		D3DBufferObject(D3DBufferObject&&) = delete;
		D3DBufferObject& operator=(D3DBufferObject&&) = delete;

		virtual GPUBufferDescriptor const& GetDescriptor() const override;
		virtual void SetName(castl::string const& name) override;
		virtual castl::string const& GetName() const override;

		void SetGPUResource(GPUResource&& resource);
		void SetDescriptor(GPUBufferDescriptor const& desc);
		ResourceState const& GetResourceState() const { return m_LastResourceState; }
		ResourceState& GetResourceState() { return m_LastResourceState; }
		void ApplyResourceState(ResourceState const& state) { m_LastResourceState = state; }
		GPUResource const& GetGPUResource() const
		{
			return m_Resource;
		}
		void CopyResourceView(EResourceViewType viewType, D3D12_CPU_DESCRIPTOR_HANDLE destination);
		GPUResourceAccess& GraphAccess() { return m_GraphAccess; }
#ifdef CA_SHADER_LIFETIME_PROBES
		bool ProbeViewCleanup();
		static bool ProbeViewInventory(CPUDescriptorAllocatorSet const& owner);
#endif
	private:
		class PersistentViews
		{
		public:
			PersistentViews() = default;
			PersistentViews(PersistentViews const&) = delete;
			PersistentViews& operator=(PersistentViews const&) = delete;
			~PersistentViews() { Clear(); }
			void Clear();
			void Copy(D3DBufferObject const& buffer, EResourceViewType type, D3D12_CPU_DESCRIPTOR_HANDLE destination);
#ifdef CA_SHADER_LIFETIME_PROBES
			bool ProbeCleanup(D3DBufferObject const& buffer);
#endif
		private:
			struct Entry
			{
				EResourceViewType type;
				DescriptorAllocation allocation;
#ifdef CA_SHADER_LIFETIME_PROBES
				uint64_t sequence = 0;
				std::array<char, 96> object{};
#endif
			};
			Entry const& Ensure(D3DBufferObject const& buffer, EResourceViewType type);
			void Return(Entry& entry);
			std::shared_ptr<CPUDescriptorAllocatorSet> m_Owner;
			std::array<Entry, 3> m_Entries{{ {EResourceViewType::eSRV}, {EResourceViewType::eUAV}, {EResourceViewType::eCBV} }};
#ifdef CA_SHADER_LIFETIME_PROBES
			void Trace(char const* event, Entry const& entry) const noexcept;
			bool m_FailNextPublication = false;
#endif
		};

		GPUResourceAccess m_GraphAccess;
		GPUResource m_Resource;
		GPUBufferDescriptor m_Descriptor{};
		castl::string m_Name = { "" };
		ResourceState m_LastResourceState;

		PersistentViews m_CachedResourceViews;

	};
}
