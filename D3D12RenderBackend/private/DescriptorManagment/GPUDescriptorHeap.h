#pragma once
#include <D3D12Includes.h>
#include <Utils/D3D12SubobjectBase.h>
#include <CASTL/CARange.h>
#include <CASTL/CADeque.h>
#include <TextureSampler.h>
#include <memory>
#include <mutex>
#include <CASTL/CAUnorderedMap.h>

namespace graphics_backend
{
	class DescriptorHeapAllocator;
	class DescriptorAllocation
	{
	public:
		DescriptorAllocation() = default;
		DescriptorAllocation(castl::range<uint32_t> const& range, DescriptorHeapAllocator* allocator) : m_Range(range), m_Allocator(allocator) {}
		DescriptorAllocation Split(uint32_t count);
		DescriptorAllocation Slice(uint32_t index);
		CD3DX12_CPU_DESCRIPTOR_HANDLE CPUHandle() const;
		CD3DX12_GPU_DESCRIPTOR_HANDLE GPUHandle() const;
		bool IsValid() const;
		uint32_t Capacity() const { return m_Range.size(); }
		void Release();
#ifdef CA_SHADER_LIFETIME_PROBES
		uint64_t PageId() const;
		uint32_t FirstSlot() const { return m_Range.head(); }
#endif
	private:
		castl::range<uint32_t> m_Range;
		DescriptorHeapAllocator* m_Allocator = nullptr;
	};

	//Free list based descriptor heap allocator
	class DescriptorHeapAllocator : public D3D12SubobjectBase
	{
	public:
		DescriptorHeapAllocator(RenderBackend_D3D12* app, D3D12_DESCRIPTOR_HEAP_TYPE heapType, bool shaderVisible, uint32_t size);
		DescriptorHeapAllocator(DescriptorHeapAllocator&& other) noexcept = default;
		void Release() override;
		void Reset();
		bool CanAllocate(uint32_t descCount) const;
		DescriptorAllocation AllocDescriptors(uint32_t descCount);
		CD3DX12_CPU_DESCRIPTOR_HANDLE GetCPUHandle(uint32_t offset) const;
		CD3DX12_GPU_DESCRIPTOR_HANDLE GetGPUHandle(uint32_t offset) const;
		void FreeDescriptors(castl::range<uint32_t> range);
#ifdef CA_SHADER_LIFETIME_PROBES
		uint64_t PageId() const { return m_PageId; }
		uint32_t CountFreeDescriptors() const;
#endif
		ComPtr<ID3D12DescriptorHeap> const& GetHeap() const
		{
			return m_DescriptorHeap;
		}
	private:
		ComPtr<ID3D12DescriptorHeap> m_DescriptorHeap;
		castl::list<castl::range<uint32_t>> m_FreeList;
		std::unique_ptr<std::mutex> m_FreeListMutex = std::make_unique<std::mutex>();
#ifdef CA_SHADER_LIFETIME_PROBES
		uint64_t m_PageId;
#endif
	};

	class CPUPagedDescriptorAllocator : D3D12SubobjectBase
	{
	public:
		CPUPagedDescriptorAllocator() = delete;
		CPUPagedDescriptorAllocator(RenderBackend_D3D12* app, D3D12_DESCRIPTOR_HEAP_TYPE heapType);
		DescriptorAllocation AllocDescriptors(uint32_t descCount);
		void Release() override;
		void Reset();
#ifdef CA_SHADER_LIFETIME_PROBES
		struct Inventory { uint64_t pages; uint64_t free; uint64_t total; };
		Inventory ReadInventory() const;
#endif
	private:
		std::unique_ptr<std::mutex> m_PagesMutex = std::make_unique<std::mutex>();
		castl::deque<DescriptorHeapAllocator> m_Pages;
		D3D12_DESCRIPTOR_HEAP_TYPE m_HeapType;
	};

	class GPUDescriptorHeap : public D3D12SubobjectBase
	{
	public:
		GPUDescriptorHeap(RenderBackend_D3D12* app, D3D12_DESCRIPTOR_HEAP_TYPE heapType);
		DescriptorAllocation AllocDescriptorChunk(uint32_t descCount);
		ComPtr<ID3D12DescriptorHeap> const& GetHeap() const
		{
			return m_HugeHeap.GetHeap();
		}
		void Release() override
		{
			m_HugeHeap.Release();
		}
		void Reset()
		{
			m_HugeHeap.Reset();
		}
	private:
		DescriptorHeapAllocator m_HugeHeap;
	};

	class CPUDescriptorAllocatorSet
	{
	public:
		CPUDescriptorAllocatorSet() = delete;
		CPUDescriptorAllocatorSet(RenderBackend_D3D12* app);
		void Release();
		void Reset();
		CPUPagedDescriptorAllocator m_SRV_UAV_CBV_Allocator;
		CPUPagedDescriptorAllocator m_RTV_Allocator;
		CPUPagedDescriptorAllocator m_DSV_Allocator;
#ifdef CA_SHADER_LIFETIME_PROBES
		uint64_t Generation() const { return m_Generation; }
	private:
		uint64_t m_Generation;
#endif
	};

	class SamplerManager : public D3D12SubobjectBase
	{
	public:
		SamplerManager() = delete;
		SamplerManager(RenderBackend_D3D12* app);
		void Release()override;
		CD3DX12_CPU_DESCRIPTOR_HANDLE GetCPUHandle(TextureSamplerDescriptor const& samplerDesc);
		castl::unordered_map<TextureSamplerDescriptor, DescriptorAllocation> m_TextureSamplers;
		CPUPagedDescriptorAllocator m_Sampler_Allocator;
	};


}
