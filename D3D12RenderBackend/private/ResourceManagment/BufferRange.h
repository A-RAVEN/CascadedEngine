#pragma once
#include <GPUBuffer.h>
#include <optional>
#include <stdexcept>

namespace graphics_backend
{
	inline uint64_t CheckedBufferBytes(GPUBufferDescriptor const& desc)
	{
		if (!desc.count || !desc.stride || desc.count > UINT64_MAX / desc.stride)
			throw std::invalid_argument("Invalid D3D12 buffer extent");
		return desc.count * desc.stride;
	}

	// All fields and requests use bytes. Reserved padding belongs to the allocation only.
	struct BufferRange
	{
		uint64_t base;
		uint64_t length;
		uint64_t reserved;

		static BufferRange Whole(uint64_t bytes) { return { 0, bytes, bytes }; }

		std::optional<uint64_t> Resolve(uint64_t capacity, uint64_t relative, uint64_t bytes) const noexcept
		{
			if (!bytes || length > reserved || base > capacity || reserved > capacity - base ||
				relative > length || bytes > length - relative)
				return std::nullopt;
			return base + relative;
		}

		uint64_t FirstElement(GPUBufferDescriptor const& desc) const
		{
			if (CheckedBufferBytes(desc) != length || desc.count > UINT32_MAX || desc.stride > UINT32_MAX ||
				base % desc.stride)
				throw std::invalid_argument("Invalid D3D12 structured buffer view");
			return base / desc.stride;
		}
	};
}
