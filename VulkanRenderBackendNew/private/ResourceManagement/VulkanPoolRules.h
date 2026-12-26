#pragma once

#include <ResourceManagement/VulkanPlacementRules.h>

namespace graphics_backend::pool_rules
{
	// Round the virtual extent only. The physical request uses the actual used end.
	constexpr uint64_t BlockCapacity(uint64_t initial, uint64_t size, uint64_t alignment, uint64_t limit) noexcept
	{
		if (!size || size > limit || !alignment || (alignment & (alignment - 1)) ||
			size > UINT64_MAX - (alignment - 1)) return 0;
		auto const rounded = (size + alignment - 1) & ~(alignment - 1);
		// Even when each resource fits, packing past the physical limit
		// would leave an otherwise valid group impossible to commit.
		auto const desired = rounded > initial ? rounded : initial;
		return desired > limit ? limit : desired;
	}

	constexpr bool Recoverable(VkResult result) noexcept
	{
		return result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY;
	}

	constexpr VkMemoryPropertyFlags RequiredProperties(bool buffer) noexcept
	{
		return buffer ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	}

	constexpr uint32_t SharedTypes(uint32_t types, uint32_t eligible, bool dedicated) noexcept
	{
		return dedicated ? 0 : types & eligible;
	}

	constexpr uint32_t GroupTypes(uint32_t current, uint32_t incoming, bool sameClass) noexcept
	{
		return sameClass ? current & incoming : 0;
	}

	constexpr bool Reusable(VkMemoryRequirements const& req, uint32_t type, VkMemoryPropertyFlags props,
		uint64_t base, uint64_t capacity, bool needsMapped, bool mapped, bool retired) noexcept
	{
		return retired && (props & RequiredProperties(needsMapped)) != 0 &&
			placement::Fits(req, false, type, props, base, capacity, 0, needsMapped, mapped);
	}

	constexpr bool Append(uint64_t used, uint64_t capacity, uint64_t base, uint64_t size,
		uint64_t alignment, uint64_t& offset) noexcept
	{
		if (size == 0 || alignment == 0 || (alignment & (alignment - 1)) != 0 ||
			capacity > UINT64_MAX - base || used > capacity)
			return false;
		uint64_t const remainder = (base + used) % alignment;
		uint64_t const padding = remainder ? alignment - remainder : 0;
		uint64_t const remaining = capacity - used;
		if (padding > remaining || size > remaining - padding)
			return false;
		offset = used + padding;
		return true;
	}

#if defined(CA_SHADER_LIFETIME_PROBES)
	inline bool CheckBlockValues() noexcept
	{
		constexpr VkMemoryRequirements req{64, 64, 2};
		auto const pair = GroupTypes(3, 6, true);
		return BlockCapacity(1024, 1024, 64, 4096) == 1024 &&
			BlockCapacity(1024, 1025, 64, 4096) == 1088 &&
			BlockCapacity(1024, 256, 64, 512) == 512 &&
			BlockCapacity(1024, 1040, 64, 1040) == 1040 &&
			!BlockCapacity(1024, UINT64_MAX, 2, UINT64_MAX) &&
			!BlockCapacity(1024, 4097, 64, 4096) && !BlockCapacity(1024, 512, 3, 4096) &&
			pair == 2 && !GroupTypes(pair, 5, true) && !SharedTypes(7, 7, true) &&
			!SharedTypes(1, 6, false) && !GroupTypes(7, 7, false) &&
			Reusable(req, 1, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 64, 64, true, true, true) &&
			!Reusable(req, 1, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 32, 64, true, true, true) &&
			!Reusable(req, 1, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 64, 64, true, true, false) &&
			!Reusable(req, 1, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 64, 64, true, false, true) &&
			placement::Separated(64, 128, true, 128, 192, false, 128) &&
			!placement::Separated(64, 128, true, 128, 192, false, 256) &&
			!Recoverable(VK_ERROR_DEVICE_LOST) && !Recoverable(VK_ERROR_INITIALIZATION_FAILED) &&
			Recoverable(VK_ERROR_OUT_OF_DEVICE_MEMORY);
	}

	inline void CheckValues() noexcept
	{
		struct GroupValue
		{
			char const* name;
			uint32_t first, second, third, eligible;
			bool sameClass = true, dedicated = false;
		};
		constexpr GroupValue groups[] = {
			{"share", 7, 6, 3, 7},
			{"disjoint", 1, 2, 3, 7},
			{"pairwise_only", 3, 6, 5, 7},
			{"missing_required_properties", 7, 7, 2, 1},
			{"different_classes", 7, 7, 7, 7, false},
			{"dedicated_required", 7, 7, 7, 7, true, true},
		};
		for (auto const& v : groups)
		{
			auto const first = SharedTypes(v.first, v.eligible, false);
			auto const second = SharedTypes(v.second, v.eligible, false);
			auto const third = SharedTypes(v.third, v.eligible, v.dedicated);
			auto const pair = GroupTypes(first, second, true);
			auto const all = GroupTypes(pair, third, v.sameClass);
			GS_EVENT("pool_value case=%s kind=group first=%u second=%u third=%u eligible=%u same_class=%u dedicated=%u pair=%u all=%u",
				v.name, v.first, v.second, v.third, v.eligible, unsigned(v.sameClass), unsigned(v.dedicated), pair, all);
		}

		struct ReuseValue
		{
			char const* name;
			uint32_t type = 1;
			VkMemoryPropertyFlags props = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
			uint64_t base = 64, capacity = 4096;
			bool needsMapped = true, mapped = true, retired = true;
		};
		constexpr VkMemoryRequirements req{128, 64, 2};
		constexpr ReuseValue reuse[] = {
			{.name = "legacy_pool"},
			{.name = "different_type", .type = 0},
			{.name = "bad_base", .base = 32},
			{.name = "unmapped", .mapped = false},
			{.name = "not_host_visible", .props = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT},
			{.name = "in_flight", .retired = false},
			{.name = "too_small", .capacity = 127},
			{.name = "unmapped_device_local", .props = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, .needsMapped = false, .mapped = false},
			{.name = "image_missing_device_local", .needsMapped = false, .mapped = false},
		};
		for (auto const& v : reuse)
		{
			bool const ok = Reusable(req, v.type, v.props, v.base, v.capacity, v.needsMapped, v.mapped, v.retired);
			GS_EVENT("pool_value case=%s kind=reuse size=%llu align=%llu types=%u type=%u props=%u base=%llu capacity=%llu needs_mapped=%u mapped=%u retired=%u ok=%u",
				v.name, gs_trace::id(req.size), gs_trace::id(req.alignment), req.memoryTypeBits, v.type, unsigned(v.props),
				gs_trace::id(v.base), gs_trace::id(v.capacity), unsigned(v.needsMapped), unsigned(v.mapped), unsigned(v.retired), unsigned(ok));
		}

		struct AppendValue
		{
			char const* name;
			uint64_t used, capacity, base, size, alignment;
		};
		constexpr AppendValue appends[] = {
			{"padding_and_exact_end", 33, 128, 64, 64, 64},
			{"align_absolute_base", 17, 96, 32, 32, 64},
			{"no_room_after_padding", 33, 127, 64, 64, 64},
			{"used_outside", 129, 128, 64, 1, 1},
			{"empty_append", 0, 128, 0, 0, 64},
			{"invalid_alignment", 0, 128, 0, 1, 3},
			{"largest_exact_end", 10, 64, UINT64_MAX - 64, 54, 1},
			{"base_plus_capacity_overflow", 0, 65, UINT64_MAX - 64, 1, 1},
			{"rounding_overflow", UINT64_MAX - 1, UINT64_MAX, 0, 1, 64},
			{"end_overflow", UINT64_MAX - 1, UINT64_MAX, 0, 2, 1},
		};
		for (auto const& v : appends)
		{
			uint64_t offset = UINT64_MAX;
			bool const ok = Append(v.used, v.capacity, v.base, v.size, v.alignment, offset);
			GS_EVENT("pool_value case=%s kind=append used=%llu capacity=%llu base=%llu size=%llu align=%llu offset=%llu ok=%u",
				v.name, gs_trace::id(v.used), gs_trace::id(v.capacity), gs_trace::id(v.base), gs_trace::id(v.size),
				gs_trace::id(v.alignment), gs_trace::id(offset), unsigned(ok));
		}
	}
#endif
}
