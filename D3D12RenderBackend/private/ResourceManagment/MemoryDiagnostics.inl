#pragma once

#include <D3D12Includes.h>
#include <GPUMemoryLedger.h>

namespace graphics_backend::d3d12_memory
{
	inline DXGI_MEMORY_SEGMENT_GROUP SegmentGroup(D3D12MA::Allocator const& allocator, D3D12_HEAP_TYPE heap) noexcept
	{
		return allocator.IsUMA() || heap == D3D12_HEAP_TYPE_DEFAULT ? DXGI_MEMORY_SEGMENT_GROUP_LOCAL : DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL;
	}

	inline char const* Segment(D3D12MA::Allocator const& allocator, D3D12_HEAP_TYPE heap) noexcept
	{
		return SegmentGroup(allocator, heap) == DXGI_MEMORY_SEGMENT_GROUP_LOCAL ? "local" : "non-local";
	}

	inline void Add(gpu_memory::Ledger& ledger, uint64_t& total, uint64_t value) noexcept
	{
		if (!gpu_memory::Add(total, value)) ledger.Fail();
	}

	inline gpu_memory::Receipt TrackAllocation(gpu_memory::Ledger& ledger,
		D3D12MA::Allocator const& allocator, D3D12MA::Allocation& allocation, D3D12_HEAP_TYPE heap,
		gpu_memory::Purpose purpose, gpu_memory::Measurement requested, char const* source,
		uint64_t objects = 1, char const* reason = "texture-logical-bytes-unavailable",
		uint64_t explicitAlignment = 0) noexcept
	{
		if (!ledger.Enabled()) return {};
		try
		{
			auto alignment = allocation.GetAlignment();
			std::string explanation = requested ? "" : reason;
			if (!alignment && explicitAlignment)
				alignment = explicitAlignment;
			else if (!alignment)
			{
				// D3D12MA's committed path can expose the resource descriptor's
				// zero default. Query the created descriptor, including its flags.
				auto* resource = allocation.GetResource();
				ComPtr<ID3D12Device> device;
				if (resource && SUCCEEDED(resource->GetDevice(IID_PPV_ARGS(&device))))
				{
					auto const desc = resource->GetDesc();
					auto const info = device->GetResourceAllocationInfo(0, 1, &desc);
					if (info.SizeInBytes != UINT64_MAX) alignment = info.Alignment;
				}
				if (!explanation.empty()) explanation += ",";
				explanation += alignment ? "alignment-from-device-requirement" : "alignment-unavailable";
			}
			return ledger.Track({ purpose, requested, allocation.GetSize(),
				alignment ? gpu_memory::Measurement(alignment) : std::nullopt,
				source, Segment(allocator, heap), objects, 0, false, allocation.GetHeap() == nullptr,
				std::move(explanation) });
		}
		catch (...)
		{
			ledger.Fail();
			return {};
		}
	}

	inline gpu_memory::Receipt TrackDirectReadback(gpu_memory::Ledger& ledger, ID3D12Device& device,
		D3D12_RESOURCE_DESC const& desc, uint64_t requested, char const* source) noexcept
	{
		if (!ledger.Enabled()) return {};
		try
		{
			const auto info = device.GetResourceAllocationInfo(0, 1, &desc);
			const bool valid = info.SizeInBytes != UINT64_MAX && info.Alignment != 0;
			return ledger.Track({ gpu_memory::Purpose::Readback, requested,
				valid ? gpu_memory::Measurement(info.SizeInBytes) : std::nullopt,
				valid ? gpu_memory::Measurement(info.Alignment) : std::nullopt,
				source, "readback", 1, 0, true, true,
				valid ? "committed-resource-requirement" : "allocation-requirement-unavailable" });
		}
		catch (...)
		{
			ledger.Fail();
			return {};
		}
	}

	inline gpu_memory::Receipt TrackBorrow(gpu_memory::Ledger& ledger) noexcept
	{
		if (!ledger.Enabled()) return {};
		try
		{
			return ledger.Track({ gpu_memory::Purpose::External, std::nullopt, std::nullopt, std::nullopt,
				"d3d12-open-shared-handle", "external", 1, 0, false, false, "borrowed-external-texture" });
		}
		catch (...)
		{
			ledger.Fail();
			return {};
		}
	}

	struct DirectResource
	{
		ComPtr<ID3D12Resource> resource;
		gpu_memory::Receipt receipt;

		DirectResource() = default;
		DirectResource(DirectResource&&) noexcept = default;
		~DirectResource()
		{
			auto mutation = receipt.Mutate();
			resource.Reset();
			receipt.Reset();
		}
	};
}
