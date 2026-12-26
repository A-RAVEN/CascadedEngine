#pragma once
#include <GPUBuffer.h>
#include "GPUResource.h" 
#include <ResourceManagment/GPUResourceStates.h>
#include <array>
#include "BufferRange.h"

namespace graphics_backend
{
	struct BufferStorage
	{
		BufferStorage(uint64_t generation, GPUResource&& allocation);
		uint64_t const deviceGeneration;
		uint64_t const identity;
#ifdef CA_SHADER_LIFETIME_PROBES
		// Members unwind in reverse order. Observe after GPUResource returns its allocation.
		struct AfterResource { uint64_t page; ~AfterResource(); } witness{identity};
#endif
		GPUResource resource;
		ResourceState state = ResourceState::InitializedState();
		GPUResourceAccess access;
	};

	class D3DBufferObject : public GPUBuffer, public D3D12SubobjectBase
	{
	public:
		D3DBufferObject(RenderBackend_D3D12* app, GPUBufferDescriptor desc,
			std::shared_ptr<BufferStorage> storage, BufferRange range, bool pooled = false);
		D3DBufferObject(D3DBufferObject const&) = delete;
		D3DBufferObject& operator=(D3DBufferObject const&) = delete;
		D3DBufferObject(D3DBufferObject&&) = delete;
		D3DBufferObject& operator=(D3DBufferObject&&) = delete;

		virtual GPUBufferDescriptor const& GetDescriptor() const override;
		virtual void SetName(castl::string const& name) override;
		virtual castl::string const& GetName() const override;

		BufferStorage& Storage() const { return *m_Storage; }
		bool IsPooled() const { return m_Pooled; }
		BufferRange const& Range() const { return m_Range; }
		uint64_t SliceGeneration() const { return m_SliceGeneration; }
		ResourceState const& GetResourceState() const { return Storage().state; }
		void ApplyResourceState(ResourceState const& state) { Storage().state = state; }
		GPUResource const& GetGPUResource() const { return Storage().resource; }
		void CopyResourceView(EResourceViewType viewType, D3D12_CPU_DESCRIPTOR_HANDLE destination);
		GPUResourceAccess& GraphAccess() { return Storage().access; }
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

		std::shared_ptr<BufferStorage> const m_Storage;
		BufferRange const m_Range;
		uint64_t const m_SliceGeneration;
		GPUBufferDescriptor const m_Descriptor;
		bool const m_Pooled;
		castl::string m_Name = { "" };

		PersistentViews m_CachedResourceViews;

	};
}
