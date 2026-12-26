#pragma once
#include <GPUTexture.h>
#include <Utils/VulkanIncludes.h>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <string>

namespace graphics_backend::vulkan_texture_view
{
	inline vk::ComponentSwizzle ToComponentSwizzle(EColorChannel channel) noexcept
	{
		switch (channel)
		{
		case EColorChannel::eR: return vk::ComponentSwizzle::eR;
		case EColorChannel::eG: return vk::ComponentSwizzle::eG;
		case EColorChannel::eB: return vk::ComponentSwizzle::eB;
		case EColorChannel::eA: return vk::ComponentSwizzle::eA;
		default: return vk::ComponentSwizzle::eIdentity;
		}
	}

	inline vk::ComponentMapping ToComponentMapping(GPUTextureSwizzle const& swizzle) noexcept
	{
		if (swizzle == GPUTextureSwizzle::Create())
			return vk::ComponentMapping{};
		return vk::ComponentMapping{
			ToComponentSwizzle(swizzle.r),
			ToComponentSwizzle(swizzle.g),
			ToComponentSwizzle(swizzle.b),
			ToComponentSwizzle(swizzle.a)
		};
	}

	inline vk::ImageType ToImageType(ETextureType type) noexcept
	{
		switch (type)
		{
		case ETextureType::e1D: return vk::ImageType::e1D;
		case ETextureType::e2D:
		case ETextureType::e2DArray:
		case ETextureType::eCubeMap: return vk::ImageType::e2D;
		case ETextureType::e3D: return vk::ImageType::e3D;
		default: return vk::ImageType::e2D;
		}
	}

	inline vk::Extent3D ToExtent3D(GPUTextureDescriptor const& desc) noexcept
	{
		return vk::Extent3D{
			desc.width,
			desc.height,
			desc.textureType == ETextureType::e3D ? desc.layers : 1u
		};
	}

	inline uint32_t ToArrayLayers(GPUTextureDescriptor const& desc) noexcept
	{
		return desc.textureType == ETextureType::e3D ? 1u : desc.layers;
	}

	inline vk::ImageCreateFlags ToCreateFlags(GPUTextureDescriptor const& desc, bool aliasBit) noexcept
	{
		vk::ImageCreateFlags flags{};
		if (aliasBit)
			flags |= vk::ImageCreateFlagBits::eAlias;
		if (desc.textureType == ETextureType::eCubeMap)
			flags |= vk::ImageCreateFlagBits::eCubeCompatible;
		return flags;
	}

	inline vk::ImageViewType ToImageViewType(ETextureType type, bool isUAV) noexcept
	{
		switch (type)
		{
		case ETextureType::e1D: return vk::ImageViewType::e1D;
		case ETextureType::e2D: return vk::ImageViewType::e2D;
		case ETextureType::e2DArray: return vk::ImageViewType::e2DArray;
		case ETextureType::e3D: return vk::ImageViewType::e3D;
		case ETextureType::eCubeMap:
			return isUAV ? vk::ImageViewType::e2DArray : vk::ImageViewType::eCube;
		default: return vk::ImageViewType::e2D;
		}
	}

	// Validate texture descriptor invariants matching D3D12 InterfaceTranslation + Vulkan VUIDs.
	inline bool ValidateTextureDescriptor(GPUTextureDescriptor const& desc,
		ETextureAccessTypeFlags accessType = ETextureAccessTypeFlags{}, std::string* error = nullptr)
	{
		auto fail = [&](char const* msg) {
			if (error) *error = msg;
			return false;
		};
		if (!desc.width || !desc.height || !desc.layers || !desc.mipLevels ||
			desc.layers > UINT16_MAX || desc.mipLevels > UINT16_MAX)
			return fail("invalid Vulkan texture dimensions or mip count");
		if (desc.samples < EMultiSampleCount::e1 || desc.samples > EMultiSampleCount::e64)
			return fail("invalid Vulkan texture sample count");
		bool const ms = desc.samples != EMultiSampleCount::e1;
		bool const uav = (accessType & ETextureAccessType::eUnorderedAccess) != ETextureAccessTypeFlags{};
		bool const ds = (accessType & ETextureAccessType::eDepthStencil) != ETextureAccessTypeFlags{};
		bool const rt = (accessType & ETextureAccessType::eRT) != ETextureAccessTypeFlags{};
		bool const depthFmt = FormatHasDepth(desc.format) || FormatHasStencil(desc.format);
		if ((depthFmt && (rt || uav)) || (ds && !depthFmt))
			return fail("incompatible Vulkan depth and color usages");
		if (ms && (desc.mipLevels != 1u || uav ||
			(desc.textureType != ETextureType::e2D && desc.textureType != ETextureType::e2DArray)))
			return fail("incompatible Vulkan multisample texture descriptor");

		uint32_t largest = (std::max)(desc.width, desc.height);
		switch (desc.textureType)
		{
		case ETextureType::e1D:
			if (desc.height != 1u || desc.layers != 1u)
				return fail("invalid Vulkan 1D texture extent (requires height==1 and layers==1)");
			break;
		case ETextureType::e2D:
			if (desc.layers != 1u)
				return fail("invalid Vulkan 2D texture layers (use e2DArray for layers > 1)");
			break;
		case ETextureType::e2DArray:
			break;
		case ETextureType::eCubeMap:
			if (desc.layers != 6u || desc.width != desc.height)
				return fail("invalid Vulkan cube texture extent (requires layers==6 and square dimensions)");
			break;
		case ETextureType::e3D:
			largest = (std::max)(largest, desc.layers);
			if (depthFmt || ds)
				return fail("invalid Vulkan 3D texture (depth/stencil unsupported)");
			break;
		default:
			return fail("unknown Vulkan texture type");
		}
		if (desc.mipLevels > std::bit_width(largest))
			return fail("invalid Vulkan mip chain length");
		return true;
	}

	// Single-bit aspect for descriptor-bound views (VUID-VkDescriptorImageInfo-imageView-01976).
	inline vk::ImageAspectFlags DefaultViewAspect(ETextureFormat format) noexcept
	{
		if (FormatHasDepth(format))
			return vk::ImageAspectFlagBits::eDepth;
		return vk::ImageAspectFlagBits::eColor;
	}

	inline vk::ImageAspectFlags ResolveViewAspect(ETextureFormat format, ETextureAspect aspect) noexcept
	{
		if (aspect == ETextureAspect::eStencil && FormatHasStencil(format))
			return vk::ImageAspectFlagBits::eStencil;
		if (aspect == ETextureAspect::eDepth && FormatHasDepth(format))
			return vk::ImageAspectFlagBits::eDepth;
		return DefaultViewAspect(format);
	}

	struct DerivedViewKey
	{
		vk::ImageViewType viewType = vk::ImageViewType::e2D;
		vk::ImageAspectFlags aspect{};
		uint32_t baseMip = 0;
		uint32_t levelCount = 1;
		uint32_t baseLayer = 0;
		uint32_t layerCount = 1;
		bool sliced3D = false;
		uint32_t sliceOffset = 0;
		uint32_t sliceCount = 0;
		GPUTextureSwizzle swizzle = GPUTextureSwizzle::Create();

		bool operator==(DerivedViewKey const& other) const noexcept = default;
	};

	struct DerivedViewKeyHash
	{
		size_t operator()(DerivedViewKey const& k) const noexcept
		{
			auto mix = [](size_t seed, uint64_t value) noexcept -> size_t {
				return seed ^ (std::hash<uint64_t>{}(value) + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2));
			};
			size_t h = 0;
			h = mix(h, static_cast<uint64_t>(k.viewType));
			h = mix(h, static_cast<uint64_t>(static_cast<VkImageAspectFlags>(k.aspect)));
			h = mix(h, (static_cast<uint64_t>(k.baseMip) << 32) | k.levelCount);
			h = mix(h, (static_cast<uint64_t>(k.baseLayer) << 32) | k.layerCount);
			h = mix(h, (static_cast<uint64_t>(k.sliced3D ? 1u : 0u) << 63)
				| (static_cast<uint64_t>(k.sliceOffset) << 32) | k.sliceCount);
			uint64_t sw = static_cast<uint64_t>(k.swizzle.r)
				| (static_cast<uint64_t>(k.swizzle.g) << 8)
				| (static_cast<uint64_t>(k.swizzle.b) << 16)
				| (static_cast<uint64_t>(k.swizzle.a) << 24);
			return mix(h, sw);
		}
	};

	struct NormalizedImageView
	{
		DerivedViewKey key{};
		bool isDefaultFullRange = false;
	};

	inline bool NormalizeView(GPUTextureDescriptor const& desc, GPUTextureView const& raw,
		bool isUAV, bool supportsSliced3D, NormalizedImageView& out, std::string* error = nullptr)
	{
		auto fail = [&](char const* msg) {
			if (error) *error = msg;
			return false;
		};
		if (!desc.width || !desc.height || !desc.mipLevels || !desc.layers)
			return fail("invalid texture descriptor dimensions");
		if (raw.baseMip >= desc.mipLevels)
			return fail("view baseMip out of range");
		uint32_t const remainingMips = desc.mipLevels - raw.baseMip;
		uint32_t const levelCount = (raw.mipCount == 0u || raw.mipCount == UINT32_MAX) ? remainingMips : raw.mipCount;
		if (!levelCount || levelCount > remainingMips)
			return fail("view mipCount out of range");
		if (isUAV && levelCount != 1u)
			return fail("storage image view must reference exactly 1 mip level");
		if (isUAV && raw.swizzle != GPUTextureSwizzle::Create())
			return fail("storage image view requires identity swizzle");
		if (raw.aspect == ETextureAspect::eStencil && !FormatHasStencil(desc.format))
			return fail("stencil aspect requested on format without stencil");
		if (raw.aspect == ETextureAspect::eDepth && !FormatHasDepth(desc.format))
			return fail("depth aspect requested on format without depth");

		DerivedViewKey key{};
		key.viewType = ToImageViewType(desc.textureType, isUAV);
		key.aspect = ResolveViewAspect(desc.format, raw.aspect);
		key.baseMip = raw.baseMip;
		key.levelCount = levelCount;
		key.swizzle = raw.swizzle;

		if (desc.textureType == ETextureType::e3D)
		{
			GPUTextureView resolved = raw;
			if (!ResolveVolumeShaderView(desc, isUAV, resolved))
				return fail("invalid 3D volume view range");
			uint32_t const mipDepth = resolved.baseMip < 32u ? (std::max)(1u, desc.layers >> resolved.baseMip) : 1u;
			// VUID-VkImageViewCreateInfo-imageViewType-04973: 3D view always uses baseArrayLayer=0, layerCount=1.
			key.baseLayer = 0u;
			key.layerCount = 1u;
			if (isUAV && (resolved.baseLayer != 0u || resolved.layerCount != mipDepth))
			{
				if (!supportsSliced3D)
					return fail("Vulkan device lacks VK_EXT_image_sliced_view_of_3d for partial 3D storage slices");
				key.sliced3D = true;
				key.sliceOffset = resolved.baseLayer;
				key.sliceCount = resolved.layerCount;
			}
		}
		else
		{
			if (raw.baseLayer >= desc.layers)
				return fail("view baseLayer out of range");
			uint32_t const remainingLayers = desc.layers - raw.baseLayer;
			uint32_t const layerCount = (raw.layerCount == 0u || raw.layerCount == UINT32_MAX) ? remainingLayers : raw.layerCount;
			if (!layerCount || layerCount > remainingLayers)
				return fail("view layerCount out of range");
			if (desc.textureType == ETextureType::eCubeMap && !isUAV && layerCount != 6u)
				return fail("cube image view requires exactly 6 layers");
			key.baseLayer = raw.baseLayer;
			key.layerCount = layerCount;
		}

		out.key = key;
		out.isDefaultFullRange = !key.sliced3D
			&& key.viewType == ToImageViewType(desc.textureType, false)
			&& key.aspect == DefaultViewAspect(desc.format)
			&& key.swizzle == GPUTextureSwizzle::Create()
			&& key.baseMip == 0u && key.levelCount == desc.mipLevels
			&& key.baseLayer == 0u && key.layerCount == ToArrayLayers(desc);
		return true;
	}

	inline vk::ImageView CreateImageView(vk::Device device, vk::Image image, vk::Format format,
		DerivedViewKey const& key)
	{
		vk::ImageViewCreateInfo info{};
		info.image = image;
		info.viewType = key.viewType;
		info.format = format;
		info.components = ToComponentMapping(key.swizzle);
		info.subresourceRange.aspectMask = key.aspect;
		info.subresourceRange.baseMipLevel = key.baseMip;
		info.subresourceRange.levelCount = key.levelCount;
		info.subresourceRange.baseArrayLayer = key.baseLayer;
		info.subresourceRange.layerCount = key.layerCount;

		vk::ImageViewUsageCreateInfo storageUsage{};
		vk::ImageViewSlicedCreateInfoEXT slicedInfo{};
		if (key.sliced3D)
		{
			storageUsage.usage = vk::ImageUsageFlagBits::eStorage;
			slicedInfo.sliceOffset = key.sliceOffset;
			slicedInfo.sliceCount = key.sliceCount;
			slicedInfo.pNext = &storageUsage;
			info.pNext = &slicedInfo;
		}
		return device.createImageView(info);
	}
}
