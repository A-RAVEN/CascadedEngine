#pragma once

#include <cstdint>
#include <vulkan/vulkan_core.h>

#if defined(CA_SHADER_LIFETIME_PROBES)
#include "../../../Tools/GpuSyncTrace.h"
#endif

namespace graphics_backend::placement
{
	// The base is the VMA allocation's offset in VkDeviceMemory. The offset
	// is relative to that allocation, including when indexing its mapped data.
	// A dedicated flag describes an allocation already dedicated to this resource.
	constexpr bool Fits(VkMemoryRequirements const& req, bool dedicatedRequired,
		uint32_t memoryType, VkMemoryPropertyFlags props, uint64_t base, uint64_t capacity,
		uint64_t offset, bool needsMapped, bool mapped, bool standaloneDedicated = false) noexcept
	{
		if (req.size == 0 || req.alignment == 0 || memoryType >= VK_MAX_MEMORY_TYPES ||
			(req.memoryTypeBits & (uint32_t{1} << memoryType)) == 0)
			return false;
		if ((dedicatedRequired && !standaloneDedicated) ||
			(standaloneDedicated && (base != 0 || offset != 0)))
			return false;
		if (needsMapped && (!mapped || (props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0))
			return false;
		if (capacity > UINT64_MAX - base || offset > capacity || req.size > capacity - offset)
			return false;
		return (base + offset) % req.alignment == 0;
	}

	// Both nonempty half-open ranges belong to the same VkDeviceMemory. The
	// graph's buffers and optimal images must also occupy distinct pages.
	constexpr bool Separated(uint64_t firstBegin, uint64_t firstEnd, bool firstBuffer,
		uint64_t secondBegin, uint64_t secondEnd, bool secondBuffer, uint64_t granularity) noexcept
	{
		if (firstBegin >= firstEnd || secondBegin >= secondEnd || granularity == 0)
			return false;
		if (firstEnd <= secondBegin)
			return firstBuffer == secondBuffer || (firstEnd - 1) / granularity < secondBegin / granularity;
		if (secondEnd <= firstBegin)
			return firstBuffer == secondBuffer || (secondEnd - 1) / granularity < firstBegin / granularity;
		return false;
	}

#if defined(CA_SHADER_LIFETIME_PROBES)
	inline void CheckValues() noexcept
	{
		if (!gs_trace::enabled())
			return;

		struct FitValue
		{
			char const* name;
			VkMemoryRequirements req{64, 64, 2};
			uint32_t type = 1;
			VkMemoryPropertyFlags props = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
			uint64_t base = 0;
			uint64_t capacity = 512;
			uint64_t offset = 0;
			bool needsMapped = true;
			bool mapped = true;
			bool required = false;
			bool preferred = false;
			bool dedicated = false;
		};
		constexpr FitValue fits[] = {
			{.name = "fits"},
			{.name = "exact_end", .base = 64, .offset = 448},
			{.name = "size_outside", .req = {65, 64, 2}, .offset = 448},
			{.name = "offset_outside", .offset = 576},
			{.name = "empty", .req = {0, 64, 2}},
			{.name = "zero_alignment", .req = {64, 0, 2}},
			{.name = "small", .req = {1, 1, 2}, .capacity = 1},
			{.name = "relative_unaligned", .offset = 1},
			{.name = "high_alignment_bad_base", .req = {64, 8192, 2}, .base = 4096, .capacity = 8192},
			{.name = "high_alignment_adjusted", .req = {64, 8192, 2}, .base = 4096, .capacity = 8192, .offset = 4096},
			{.name = "highest_type", .req = {64, 64, uint32_t{1} << 31}, .type = 31},
			{.name = "invalid_type", .req = {64, 64, 1}, .type = 32},
			{.name = "empty_type_mask", .req = {64, 64, 0}},
			{.name = "missing_host_visible", .props = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT},
			{.name = "missing_mapping", .mapped = false},
			{.name = "mapping_optional", .props = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, .needsMapped = false, .mapped = false},
			{.name = "dedicated_preferred", .preferred = true},
			{.name = "dedicated_required_shared", .required = true, .preferred = true},
			{.name = "dedicated_required_standalone", .required = true, .preferred = true, .dedicated = true},
			{.name = "dedicated_base", .base = 64, .required = true, .preferred = true, .dedicated = true},
			{.name = "dedicated_offset", .offset = 64, .required = true, .preferred = true, .dedicated = true},
			{.name = "legacy_pool_fits", .base = 64, .capacity = 4096},
			{.name = "legacy_pool_wrong_type", .type = 0, .base = 64, .capacity = 4096},
			{.name = "legacy_pool_bad_base", .base = 32, .capacity = 4096},
			{.name = "largest_end", .req = {64, 1, 2}, .base = UINT64_MAX - 64, .capacity = 64},
			{.name = "allocation_end_overflow", .req = {1, 1, 2}, .base = UINT64_MAX - 64, .capacity = 65},
			{.name = "binding_begin_overflow", .req = {1, 1, 2}, .base = UINT64_MAX - 64, .capacity = 128, .offset = 65},
			{.name = "relative_end_overflow", .req = {2, 1, 2}, .capacity = UINT64_MAX, .offset = UINT64_MAX - 1},
		};
		for (auto const& v : fits)
		{
			bool const ok = Fits(v.req, v.required, v.type, v.props, v.base, v.capacity,
				v.offset, v.needsMapped, v.mapped, v.dedicated);
			GS_EVENT("placement_value case=%s kind=fit size=%llu align=%llu types=%u type=%u props=%u base=%llu capacity=%llu offset=%llu needs_mapped=%u mapped=%u required=%u preferred=%u dedicated=%u ok=%u",
				v.name, gs_trace::id(v.req.size), gs_trace::id(v.req.alignment), unsigned(v.req.memoryTypeBits),
				unsigned(v.type), unsigned(v.props), gs_trace::id(v.base), gs_trace::id(v.capacity),
				gs_trace::id(v.offset), unsigned(v.needsMapped), unsigned(v.mapped), unsigned(v.required),
				unsigned(v.preferred), unsigned(v.dedicated), unsigned(ok));
		}

		struct PairValue
		{
			char const* name;
			uint64_t firstBegin;
			uint64_t firstEnd;
			uint64_t secondBegin;
			uint64_t secondEnd;
			bool firstBuffer = true;
			bool secondBuffer = true;
			unsigned secondHeap = 1;
			uint64_t granularity = 64;
		};
		constexpr unsigned firstHeap = 1;
		constexpr PairValue pairs[] = {
			{"different_heaps_same_offset", 0, 32, 0, 32, true, false, 2},
			{"same_heap_same_offset", 0, 32, 0, 32},
			{"same_heap_adjacent", 0, 32, 32, 64},
			{"same_heap_overlap", 0, 32, 31, 64},
			{"images_same_page", 0, 32, 32, 64, false, false},
			{"mixed_same_page", 0, 32, 32, 64, true, false},
			{"mixed_same_page_reversed", 32, 64, 0, 32, false, true},
			{"mixed_page_boundary", 0, 64, 64, 65, true, false},
			{"mixed_page_boundary_reversed", 64, 65, 0, 64, false, true},
			{"mixed_overlap", 0, 65, 64, 128, true, false},
			{"mixed_byte_granularity", 0, 32, 32, 64, true, false, 1, 1},
			{"empty_range", 0, 0, 32, 64},
			{"inverted_range", 32, 64, 16, 8},
			{"zero_granularity", 0, 32, 32, 64, true, false, 1, 0},
		};
		for (auto const& v : pairs)
		{
			bool const ok = firstHeap != v.secondHeap || Separated(v.firstBegin, v.firstEnd,
				v.firstBuffer, v.secondBegin, v.secondEnd, v.secondBuffer, v.granularity);
			GS_EVENT("placement_value case=%s kind=pair heap1=%u begin1=%llu end1=%llu buffer1=%u heap2=%u begin2=%llu end2=%llu buffer2=%u granularity=%llu ok=%u",
				v.name, firstHeap, gs_trace::id(v.firstBegin), gs_trace::id(v.firstEnd), unsigned(v.firstBuffer),
				v.secondHeap, gs_trace::id(v.secondBegin), gs_trace::id(v.secondEnd), unsigned(v.secondBuffer),
				gs_trace::id(v.granularity), unsigned(ok));
		}
	}
#endif
}
