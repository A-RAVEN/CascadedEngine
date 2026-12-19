#pragma once
#include <ShaderBindings.h>
#include <Utils/VulkanIncludes.h>

namespace graphics_backend
{
	inline vk::DescriptorType VulkanBindingType(ShaderBindingRange const& range)
	{
		switch (range.kind)
		{
		case ShaderBindingKind::Constant: return vk::DescriptorType::eUniformBuffer;
		case ShaderBindingKind::Image:
			return range.writable ? vk::DescriptorType::eStorageImage : vk::DescriptorType::eSampledImage;
		case ShaderBindingKind::Buffer: return vk::DescriptorType::eStorageBuffer;
		case ShaderBindingKind::Sampler: return vk::DescriptorType::eSampler;
		}
		throw std::invalid_argument(range.path + " unsupported Vulkan descriptor type");
	}
}
