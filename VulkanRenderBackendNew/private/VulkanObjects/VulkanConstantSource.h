#pragma once
#include <cstdint>
#include <span>

namespace graphics_backend
{
	// The source's address identifies a uniform allocation throughout graph
	// planning, aliasing and command recording. Each independent block needs
	// its own identity, including elements of a constant buffer array.
	class VulkanConstantSource
	{
	public:
		virtual uint64_t GetCBufferSize() const = 0;
		virtual void UploadConstants(std::span<unsigned char> destination) const = 0;
	protected:
		~VulkanConstantSource() = default;
	};
}
