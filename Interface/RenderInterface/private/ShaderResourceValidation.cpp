#include "ShaderResourceValidation.h"
#include <GPUGraph.h>
#include <ShaderTargetLayout.h>
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <string_view>

namespace graphics_backend
{
	namespace
	{
		using ShaderCompilerSlang::target_layout::Node;

		struct Binding
		{
			Node const& field;
			std::string_view resource;

			[[noreturn]] void Fail(std::string const& reason) const
			{
				throw std::invalid_argument(field.path + ": resource '" +
					std::string(resource.empty() ? "<unnamed>" : resource) + "': " + reason);
			}

			bool Writable() const
			{
				if (field.access == "read") return false;
				if (field.access == "readWrite" || field.access == "write") return true;
				Fail("unsupported access " + field.access);
			}

			template<class Resource, class Flags>
			void CheckOwnership(Resource const& value, void const* owner, Flags required) const
			{
				auto const& ownership = ResourceOwnership(value);
				if (!ownership.IsOwnedBy(owner)) Fail("different or expired backend owner");
				if (!ownership.Usage().HasAll(required)) Fail("incompatible resource usage");
			}
		};

		// GPUTextureView uses zero and UINT32_MAX for all remaining subresources.
		// Check before Sanitize(), which would clamp bad caller input to a valid range.
		uint32_t ViewCount(Binding const& binding, uint32_t base, uint32_t count, uint32_t total)
		{
			if (base >= total) binding.Fail("view base out of range");
			if (count == 0 || count == UINT32_MAX) return total - base;
			if (count > total - base) binding.Fail("view count out of range");
			return count;
		}

		// Shape is the SlangResourceShape value serialized in target layout v1.
		// Keep the runtime independent of the compiler SDK.
		uint64_t TextureShape(Binding const& binding, GPUTextureDescriptor const& desc)
		{
			constexpr uint64_t arrayFlag = 0x40, multisampleFlag = 0x80;
			auto ms = desc.samples == EMultiSampleCount::e1 ? 0 : multisampleFlag;
			switch (desc.textureType)
			{
			case ETextureType::e1D:
				if (!ms && desc.layers == 1 && desc.height == 1) return 1;
				break;
			case ETextureType::e2D:
				if (desc.layers == 1) return 2 | ms;
				break;
			case ETextureType::e2DArray: return 2 | arrayFlag | ms;
			case ETextureType::e3D:
				if (!ms && desc.layers == 1) return 3;
				break;
			case ETextureType::eCubeMap:
				if (!ms && desc.layers == 6 && desc.width == desc.height) return 4;
				break;
			}
			binding.Fail("invalid texture view shape");
		}
	}

	void ValidateShaderBuffer(void const* owner, Node const& field, BufferHandle const& buffer, GPUGraph const* graph)
	{
		auto external = buffer.GetExternalManagedBuffer();
		Binding binding{field, external ? std::string_view(external->GetName()) : buffer.GetName()};
		if (field.kind != "resource" || field.resource != "structuredBuffer")
			binding.Fail("expected a structured buffer field");
		bool write = binding.Writable();
		GPUBufferDescriptor const* desc;
		if (buffer.GetType() == BufferHandle::BufferType::Internal)
		{
			if (binding.resource.empty()) binding.Fail("empty buffer key");
			if (!graph) return;
			desc = graph->GetBufferManager().FindDescriptor(buffer.GetKey());
			if (!desc) binding.Fail("missing buffer allocation in this graph");
		}
		else
		{
			if (!external) binding.Fail("invalid buffer handle");
			EBufferUsageFlags required(EBufferUsage::eStructuredBuffer);
			if (write) required |= EBufferUsage::eUnorderedAccess;
			binding.CheckOwnership(*external, owner, required);
			desc = &external->GetDescriptor();
		}
		if (!desc->count || desc->count > UINT32_MAX || !desc->stride || desc->stride > UINT32_MAX)
			binding.Fail("invalid buffer element count or stride");
		if (desc->stride != field.elementStride)
			binding.Fail("expected stride " + std::to_string(field.elementStride) +
				", got " + std::to_string(desc->stride));
	}

	void ValidateShaderImage(void const* owner, Node const& field, ImageHandle const& image,
		GPUTextureView const& view, GPUGraph const* graph)
	{
		auto external = image.GetExternalManagedTexture();
		auto window = image.GetWindowHandle();
		Binding binding{field, external ? std::string_view(external->GetName()) :
			window ? std::string_view("<backbuffer>") : image.GetName()};
		if (field.kind != "resource" || field.resource != "texture") binding.Fail("expected a texture field");
		bool write = binding.Writable();
		ETextureAccessTypeFlags required(write ? ETextureAccessType::eUnorderedAccess : ETextureAccessType::eSampled);
		auto const& swizzle = view.swizzle;
		if (swizzle.r > EColorChannel::eA || swizzle.g > EColorChannel::eA ||
			swizzle.b > EColorChannel::eA || swizzle.a > EColorChannel::eA ||
			(write && swizzle != GPUTextureSwizzle::Create()))
			binding.Fail("invalid view swizzle");
		if (view.aspect > ETextureAspect::eStencil) binding.Fail("invalid view aspect");
		GPUTextureDescriptor const* desc;
		if (image.GetType() == ImageHandle::ImageType::Internal)
		{
			if (binding.resource.empty()) binding.Fail("empty texture key");
			if (!graph) return;
			desc = graph->GetImageManager().FindDescriptor(image.GetKey());
			if (!desc) binding.Fail("missing texture allocation in this graph");
		}
		else if (external)
		{
			binding.CheckOwnership(*external, owner, required);
			desc = &external->GetDescriptor();
		}
		else if (window)
		{
			binding.CheckOwnership(*window, owner, required);
			if (!window->IsValid()) binding.Fail("invalid window");
			desc = &window->GetBackbufferDescriptor();
		}
		else binding.Fail("invalid image handle");

		if (!desc->width || !desc->height || desc->samples > EMultiSampleCount::e64 ||
			desc->mipLevels > std::bit_width((std::max)(desc->width, desc->height)) ||
			(desc->samples != EMultiSampleCount::e1 && desc->mipLevels != 1) ||
			TextureShape(binding, *desc) != field.shape)
			binding.Fail("incompatible texture view shape");
		auto levels = ViewCount(binding, view.baseMip, view.mipCount, desc->mipLevels);
		auto layers = ViewCount(binding, view.baseLayer, view.layerCount, desc->layers);
		if (desc->textureType == ETextureType::eCubeMap && layers != 6) binding.Fail("incomplete cube view");
		bool depth = FormatHasDepth(desc->format);
		bool stencil = view.aspect == ETextureAspect::eStencil;
		if ((stencil && !FormatHasStencil(desc->format)) || (view.aspect == ETextureAspect::eDepth && !depth))
			binding.Fail("incompatible view aspect");
		if (write && (depth || levels != 1 || desc->samples != EMultiSampleCount::e1))
			binding.Fail("invalid writable view");
		// Missing color channels are legal for sampled views (e.g. a single-channel font atlas).
		if (stencil || IsUintFormat(desc->format))
		{
			if (field.scalar != "uint32") binding.Fail("expected unsigned texture view");
		}
		else if (IsIntFormat(desc->format))
		{
			if (field.scalar != "int32") binding.Fail("expected signed texture view");
		}
		else if ((!IsFloatFormat(desc->format) && !depth) || (field.scalar != "float32" && field.scalar != "float16"))
			binding.Fail("incompatible texture view format");
	}
}
