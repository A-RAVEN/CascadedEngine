#pragma once
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <ResourceManagment/BufferRange.h>
#include <Common.h>
#include <D3D12Includes.h>
#include <GPUBuffer.h>
#include <GPUTexture.h>
#include <TextureSampler.h>
#include <ResourceManagment/GPUResourceStates.h>

namespace graphics_backend
{
	

	constexpr D3D12_BARRIER_ACCESS EBufferUsageTranslate(EBufferUsage inUsage)
	{
		switch (inUsage)
		{
		case EBufferUsage::eConstantBuffer:
			return D3D12_BARRIER_ACCESS_CONSTANT_BUFFER;
		case EBufferUsage::eStructuredBuffer:
			return D3D12_BARRIER_ACCESS_SHADER_RESOURCE;
		case EBufferUsage::eUnorderedAccess:
			return D3D12_BARRIER_ACCESS_UNORDERED_ACCESS;
			break;
		case EBufferUsage::eVertexBuffer:
			return D3D12_BARRIER_ACCESS_VERTEX_BUFFER;
		case EBufferUsage::eIndexBuffer:
			return D3D12_BARRIER_ACCESS_INDEX_BUFFER;
		case EBufferUsage::eDataDst:
			return D3D12_BARRIER_ACCESS_COPY_DEST;
		case EBufferUsage::eDataSrc:
			return D3D12_BARRIER_ACCESS_COPY_SOURCE;
		default: return D3D12_BARRIER_ACCESS_CONSTANT_BUFFER;
		}
	}

	constexpr D3D12_BARRIER_LAYOUT ETextureAccessTypeToD3D12BarrierLayout(ETextureFormat format, ETextureAccessType accessType)
	{
		switch (accessType)
		{
		case ETextureAccessType::eSampled:
		case ETextureAccessType::eSubpassInput:
			return D3D12_BARRIER_LAYOUT_SHADER_RESOURCE;
			break;
		case ETextureAccessType::eRT:
			if (IsDepthStencilFormat(format))
			{
				return D3D12_BARRIER_LAYOUT_DEPTH_STENCIL_WRITE;
			}
			else
			{
				return D3D12_BARRIER_LAYOUT_RENDER_TARGET;
			}
			break;
		case ETextureAccessType::eUnorderedAccess:
			return D3D12_BARRIER_LAYOUT_UNORDERED_ACCESS;
			break;
		case ETextureAccessType::eTransferDst:
			return D3D12_BARRIER_LAYOUT_COPY_DEST;
			break;
		case ETextureAccessType::eTransferSrc:
			return D3D12_BARRIER_LAYOUT_COPY_SOURCE;
			break;
		}
	}

	constexpr D3D12_BARRIER_ACCESS ETextureAccessTypeToD3D12BarrierAccess(ETextureFormat format, ETextureAccessTypeFlags accessType)
	{
		D3D12_BARRIER_ACCESS resultAccess = D3D12_BARRIER_ACCESS_COMMON;
		for (std::underlying_type_t<ETextureAccessType> accessTypeId = 0
			; accessTypeId <= static_cast<std::underlying_type_t<ETextureAccessType>>(ETextureAccessType::eAccessType_Max)
			; ++accessTypeId)
		{
			ETextureAccessType typemask = static_cast<ETextureAccessType>(1 << accessTypeId);
			if (accessType & typemask)
			{
				switch (typemask)
				{
				case ETextureAccessType::eSampled:
				case ETextureAccessType::eSubpassInput:
					resultAccess |= D3D12_BARRIER_ACCESS_SHADER_RESOURCE;
					break;
				case ETextureAccessType::eRT:
					if (IsDepthStencilFormat(format))
					{
						resultAccess |= D3D12_BARRIER_ACCESS_DEPTH_STENCIL_READ | D3D12_BARRIER_ACCESS_DEPTH_STENCIL_WRITE;
					}
					else
					{
						resultAccess |= D3D12_BARRIER_ACCESS_RENDER_TARGET;
					}
					break;
				case ETextureAccessType::eUnorderedAccess:
					resultAccess |= D3D12_BARRIER_ACCESS_UNORDERED_ACCESS;
					break;
				case ETextureAccessType::eTransferDst:
					resultAccess |= D3D12_BARRIER_ACCESS_COPY_DEST;
					break;
				case ETextureAccessType::eTransferSrc:
					resultAccess |= D3D12_BARRIER_ACCESS_COPY_SOURCE;
					break;
				}
			}
		}
		return resultAccess;
	}

	constexpr D3D12_RESOURCE_FLAGS EBufferUsageFlagsToD3D12ResourceFlags(EBufferUsageFlags usageFlags)
	{
		D3D12_RESOURCE_FLAGS resultFlags = D3D12_RESOURCE_FLAG_NONE;
		bool noShaderResourceUsage = true;
		for (std::underlying_type_t<EBufferUsage> accessTypeId = 0
			; accessTypeId <= static_cast<std::underlying_type_t<EBufferUsage>>(EBufferUsage::eMaxBit)
			; ++accessTypeId)
		{
			EBufferUsage typemask = static_cast<EBufferUsage>(1 << accessTypeId);
			if (usageFlags & typemask)
			{
				switch (typemask)
				{
				case EBufferUsage::eConstantBuffer:
				case EBufferUsage::eStructuredBuffer:
					noShaderResourceUsage = false;
					break;
				case EBufferUsage::eUnorderedAccess:
					resultFlags |= D3D12_RESOURCE_FLAGS::D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
					break;
				case EBufferUsage::eVertexBuffer:
				case EBufferUsage::eIndexBuffer:
				case EBufferUsage::eDataSrc:
				case EBufferUsage::eDataDst:
					break;
				default:
					CA_LOG_ERR_BREAK("Unknown Buffer Usage {}", (int)typemask);
					break;
				}
			}
		}
		if (noShaderResourceUsage)
		{
			resultFlags |= D3D12_RESOURCE_FLAGS::D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
		}
		return resultFlags;
	}

	constexpr D3D12_RESOURCE_FLAGS ETextureAccessTypeToD3D12ResourceFlags(ETextureFormat format, ETextureAccessTypeFlags accessType)
	{
		D3D12_RESOURCE_FLAGS resultFlags = D3D12_RESOURCE_FLAG_NONE;
		bool anyShaderResource = false;
		for (std::underlying_type_t<ETextureAccessType> accessTypeId = 0
			; accessTypeId <= static_cast<std::underlying_type_t<ETextureAccessType>>(ETextureAccessType::eAccessType_Max)
			; ++accessTypeId)
		{
			ETextureAccessType typemask = static_cast<ETextureAccessType>(1 << accessTypeId);
			if (accessType & typemask)
			{
				switch (typemask)
				{
				case ETextureAccessType::eSampled:
					anyShaderResource = true;
					break;
				case ETextureAccessType::eRT:
					if (IsDepthStencilFormat(format))
					{
						resultFlags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
					}
					else
					{
						resultFlags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
					}
					break;
				case ETextureAccessType::eDepthStencil:
					if (IsDepthStencilFormat(format))
					{
						resultFlags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
					}
					break;
				case ETextureAccessType::eSubpassInput:
					anyShaderResource = true;
					break;
				case ETextureAccessType::eUnorderedAccess:
					anyShaderResource = true;
					resultFlags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
					break;
				case ETextureAccessType::eTransferDst:
					break;
				case ETextureAccessType::eTransferSrc:
					break;
				}
			}
		}
		if (!anyShaderResource)
		{
			if (resultFlags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)
			{
				resultFlags |= D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
			}
		}
		return resultFlags;
	}

	constexpr D3D12_RESOURCE_FLAGS GraphTextureFlags(EResourceUsageFlags resourceUsages)
	{
		D3D12_RESOURCE_FLAGS resultFlags = D3D12_RESOURCE_FLAG_NONE;
		if (resourceUsages & EResourceUsage::eShaderUnorderedAccess)
		{
			resultFlags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		}
		if (resourceUsages & EResourceUsage::eRenderTarget)
		{
			resultFlags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		}
		if (resourceUsages & EResourceUsage::eDepthStencilTarget)
		{
			resultFlags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
			if (!(resourceUsages & EResourceUsage::eShaderResource))
				resultFlags |= D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
		}
		return resultFlags;
	}


	constexpr DXGI_FORMAT ETextureFormatToDXGIFotmat(ETextureFormat inFormat)
	{
		switch (inFormat)
		{
		case ETextureFormat::E_R8_UNORM:
			return DXGI_FORMAT_R8_UNORM;
		case ETextureFormat::E_R16_UNORM:
			return DXGI_FORMAT_R16_UNORM;
        case ETextureFormat::E_R16_SFLOAT:
			return DXGI_FORMAT_R16_FLOAT;
        case ETextureFormat::E_R8G8_UNORM:
			return DXGI_FORMAT_R8G8_UNORM;
        case ETextureFormat::E_B8G8R8A8_UNORM:
			return DXGI_FORMAT_B8G8R8A8_UNORM;
        case ETextureFormat::E_R16G16_SFLOAT:
			return DXGI_FORMAT_R16G16_FLOAT;
        case ETextureFormat::E_R8G8B8A8_UNORM:
			return DXGI_FORMAT_R8G8B8A8_UNORM;
        case ETextureFormat::E_R16G16B16A16_UNORM:
			return DXGI_FORMAT_R16G16B16A16_UNORM;
        case ETextureFormat::E_R16G16B16A16_SFLOAT:
			return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case ETextureFormat::E_R32_SFLOAT:
			return DXGI_FORMAT_R32_FLOAT;
		case ETextureFormat::E_R32G32_SFLOAT:
			return DXGI_FORMAT_R32G32_FLOAT;
        case ETextureFormat::E_R32G32B32A32_SFLOAT:
			return DXGI_FORMAT_R32G32B32A32_FLOAT;
		case ETextureFormat::E_D16_UNORM:
			return DXGI_FORMAT_D16_UNORM;
		case ETextureFormat::E_D24_UNORM_S8_UINT:
			return DXGI_FORMAT_D24_UNORM_S8_UINT;
        case ETextureFormat::E_D32_SFLOAT:
			return DXGI_FORMAT_D32_FLOAT;
        case ETextureFormat::E_D32_SFLOAT_S8_UINT:
			return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        case ETextureFormat::E_INVALID:
        default:
			return DXGI_FORMAT_UNKNOWN;
        }
	}

	// Depth attachments use the typed format above. A sampled resource needs
	// storage compatible with both the DSV and the requested SRV plane.
	constexpr DXGI_FORMAT TextureStorageFormat(ETextureFormat format, bool typelessDepth)
	{
		if (typelessDepth)
		{
			switch (format)
			{
			case ETextureFormat::E_D16_UNORM: return DXGI_FORMAT_R16_TYPELESS;
			case ETextureFormat::E_D24_UNORM_S8_UINT: return DXGI_FORMAT_R24G8_TYPELESS;
			case ETextureFormat::E_D32_SFLOAT: return DXGI_FORMAT_R32_TYPELESS;
			case ETextureFormat::E_D32_SFLOAT_S8_UINT: return DXGI_FORMAT_R32G8X24_TYPELESS;
			}
		}
		return ETextureFormatToDXGIFotmat(format);
	}

	constexpr DXGI_FORMAT TextureSRVFormat(ETextureFormat format, ETextureAspect aspect = ETextureAspect::eDefault)
	{
		const bool stencil = aspect == ETextureAspect::eStencil;
		switch (format)
		{
		case ETextureFormat::E_D16_UNORM: return DXGI_FORMAT_R16_UNORM;
		case ETextureFormat::E_D24_UNORM_S8_UINT:
			return stencil ? DXGI_FORMAT_X24_TYPELESS_G8_UINT : DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
		case ETextureFormat::E_D32_SFLOAT: return DXGI_FORMAT_R32_FLOAT;
		case ETextureFormat::E_D32_SFLOAT_S8_UINT:
			return stencil ? DXGI_FORMAT_X32_TYPELESS_G8X24_UINT : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
		default: return ETextureFormatToDXGIFotmat(format);
		}
	}

	constexpr UINT EMultiSampleCountToUint(EMultiSampleCount sampleCount)
	{
		switch (sampleCount)
		{
		case EMultiSampleCount::e1:
			return 1;
		case EMultiSampleCount::e2:
			return 2;
		case EMultiSampleCount::e4:
			return 4;
		case EMultiSampleCount::e8:
			return 8;
		case EMultiSampleCount::e16:
			return 16;
		case EMultiSampleCount::e32:
			return 32;
		case EMultiSampleCount::e64:
			return 64;
		default:
			CA_LOG_ERR("Unknown Sample Count!");
			return 1;
		}
	}

	constexpr D3D12_SRV_DIMENSION ETextureTypeToSRVDimension(ETextureType textureType)
	{
		switch (textureType)
		{
		case ETextureType::e1D:
			return D3D12_SRV_DIMENSION_TEXTURE1D;
		case ETextureType::e2D:
			return D3D12_SRV_DIMENSION_TEXTURE2D;
		case ETextureType::e3D:
			return D3D12_SRV_DIMENSION_TEXTURE3D;
		case ETextureType::e2DArray:
			return D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
		case ETextureType::eCubeMap:
			return D3D12_SRV_DIMENSION_TEXTURECUBE;
		}
		CA_LOG_ERR_BREAK("Unknown Texture Type! {}", (int)textureType);
		return D3D12_SRV_DIMENSION_UNKNOWN;
	}

	constexpr D3D12_UAV_DIMENSION ETextureTypeToUAVDimension(ETextureType textureType)
	{
		switch (textureType)
		{
		case ETextureType::e1D:
			return D3D12_UAV_DIMENSION_TEXTURE1D;
		case ETextureType::e2D:
			return D3D12_UAV_DIMENSION_TEXTURE2D;
		case ETextureType::e3D:
			return D3D12_UAV_DIMENSION_TEXTURE3D;
		case ETextureType::e2DArray:
			return D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
		case ETextureType::eCubeMap:
			return D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
		}
		CA_LOG_ERR_BREAK("Unknown Texture Type! {}", (int)textureType);
		return D3D12_UAV_DIMENSION_UNKNOWN;
	}

	constexpr D3D12_RESOURCE_DIMENSION ETextureTypeToResourceDimension(ETextureType textureType)
	{
		switch (textureType)
		{
		case ETextureType::e1D:
			return D3D12_RESOURCE_DIMENSION_TEXTURE1D;
		case ETextureType::e2D:
			return D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		case ETextureType::e3D:
			return D3D12_RESOURCE_DIMENSION_TEXTURE3D;
		case ETextureType::e2DArray:
			return D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		case ETextureType::eCubeMap:
			return D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		}
		CA_LOG_ERR("Unknown Texture Type!");
		return D3D12_RESOURCE_DIMENSION_UNKNOWN;
	}

	constexpr D3D12_BLEND EBlendFactorToD3D12Blend(EBlendFactor blendFactor)
    {
		switch (blendFactor)
		{
			case EBlendFactor::eZero:
				return D3D12_BLEND_ZERO;
			case EBlendFactor::eOne:
				return D3D12_BLEND_ONE;
			case EBlendFactor::eSrcAlpha:
				return D3D12_BLEND_SRC_ALPHA;
			case EBlendFactor::eOneMinusSrcAlpha:
				return D3D12_BLEND_INV_SRC_ALPHA;
			case EBlendFactor::eDstAlpha:
				return D3D12_BLEND_DEST_ALPHA;
			case EBlendFactor::eOneMinusDstAlpha:
				return D3D12_BLEND_INV_DEST_ALPHA;
			case EBlendFactor::eSrcColor:
				return D3D12_BLEND_SRC_COLOR;
			case EBlendFactor::eOneMinusSrcColor:
				return D3D12_BLEND_INV_SRC_COLOR;
			case EBlendFactor::eDstColor:
				return D3D12_BLEND_DEST_COLOR;
			case EBlendFactor::eOneMinusDstColor:
				return D3D12_BLEND_INV_DEST_COLOR;
			default:
				CA_LOG_ERR("Unknown Blend Factor!");
				return D3D12_BLEND_ZERO;
		}
    }

	constexpr D3D12_BLEND_OP EBlendOpToD3D12BlendOp(EBlendOp blendOp)
	{
		switch (blendOp)
		{
		case EBlendOp::eAdd:
			return D3D12_BLEND_OP_ADD;
		case EBlendOp::eSubtract:
			return D3D12_BLEND_OP_SUBTRACT;
		case EBlendOp::eReverseSubtract:
			return D3D12_BLEND_OP_REV_SUBTRACT;
		case EBlendOp::eMin:
			return D3D12_BLEND_OP_MIN;
		case EBlendOp::eMax:
			return D3D12_BLEND_OP_MAX;
		default:
			CA_LOG_ERR("Unknown Blend Op!");
			return D3D12_BLEND_OP_ADD;
		}
	}

	constexpr D3D12_COMPARISON_FUNC ECompareOpToD3D12Comparison(ECompareOp compareOp)
	{
		switch (compareOp)
		{
		case ECompareOp::eAlways:
			return D3D12_COMPARISON_FUNC_ALWAYS;
		case ECompareOp::eNever:
			return D3D12_COMPARISON_FUNC_NEVER;
		case ECompareOp::eLEqual:
			return D3D12_COMPARISON_FUNC_LESS_EQUAL;
		case ECompareOp::eGEqual:
			return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
		case ECompareOp::eLess:
			return D3D12_COMPARISON_FUNC_LESS;
		case ECompareOp::eGreater:
			return D3D12_COMPARISON_FUNC_GREATER;
		case ECompareOp::eEqual:
			return D3D12_COMPARISON_FUNC_EQUAL;
		case ECompareOp::eUnequal:
			return D3D12_COMPARISON_FUNC_NOT_EQUAL;
		default:
			CA_LOG_ERR("Unknown Compare Op!");
			return D3D12_COMPARISON_FUNC_ALWAYS;
		}
	}

	constexpr D3D12_CULL_MODE ECullModeToD3D12CullMode(ECullMode cullMode)
	{
		switch (cullMode)
		{
		case ECullMode::eNone:
			return D3D12_CULL_MODE_NONE;
		case ECullMode::eBack:
			return D3D12_CULL_MODE_BACK;
		case ECullMode::eFront:
			return D3D12_CULL_MODE_FRONT;
		default:
			CA_LOG_ERR("Unknown Cull Mode!");
			return D3D12_CULL_MODE_NONE;
		}
	}

	constexpr bool EFrontFaceIsClockWise(EFrontFace frontFace)
	{
		return frontFace == EFrontFace::eClockWise;
	}

	constexpr D3D12_PRIMITIVE_TOPOLOGY ETopologyToD3D12Topology(ETopology topology)
	{
		switch (topology)
		{
		case ETopology::ePointList:
			return D3D12_PRIMITIVE_TOPOLOGY::D3D10_PRIMITIVE_TOPOLOGY_POINTLIST;
		case ETopology::eLineList:
			return D3D12_PRIMITIVE_TOPOLOGY::D3D10_PRIMITIVE_TOPOLOGY_LINELIST;
		case ETopology::eLineStrip:
			return D3D12_PRIMITIVE_TOPOLOGY::D3D10_PRIMITIVE_TOPOLOGY_LINESTRIP;
		case ETopology::eTriangleList:
			return D3D12_PRIMITIVE_TOPOLOGY::D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
		case ETopology::eTriangleStrip:
			return D3D12_PRIMITIVE_TOPOLOGY::D3D10_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
		default:
			CA_LOG_ERR("Unknown Topology!");
			return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
		}
	}

	constexpr D3D12_PRIMITIVE_TOPOLOGY_TYPE ETopologyToD3D12TopologyType(ETopology topology)
	{
		switch (topology)
		{
		case ETopology::ePointList:
			return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
		case ETopology::eLineList:
		case ETopology::eLineStrip:
			return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
		case ETopology::eTriangleList:
		case ETopology::eTriangleStrip:
			return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		default:
			CA_LOG_ERR("Unknown Topology!");
			return D3D12_PRIMITIVE_TOPOLOGY_TYPE_UNDEFINED;
		}
	}

	constexpr D3D12_FILL_MODE EPolygonModeToD3D12FillMode(EPolygonMode polygonMode)
	{
		switch (polygonMode)
		{
		case EPolygonMode::eFill:
			return D3D12_FILL_MODE::D3D12_FILL_MODE_SOLID;
		case EPolygonMode::eLine:
			return D3D12_FILL_MODE::D3D12_FILL_MODE_WIREFRAME;
		default:
			return D3D12_FILL_MODE::D3D12_FILL_MODE_SOLID;
		}
	}

	constexpr D3D12_STENCIL_OP EStencilOpToD3D12StencilOp(EStencilOp op)
	{
		switch (op)
		{
		case EStencilOp::eKeep:
			return D3D12_STENCIL_OP::D3D12_STENCIL_OP_KEEP;
		case EStencilOp::eReplace:
			return D3D12_STENCIL_OP::D3D12_STENCIL_OP_REPLACE;
		case EStencilOp::eZero:
			return D3D12_STENCIL_OP::D3D12_STENCIL_OP_ZERO;
		default:
			CA_LOG_ERR_BREAK("D3D12 Unmapped Stencil Op {}", uenum::enum_name(op));
			return D3D12_STENCIL_OP_KEEP;
		}
	}

	constexpr DXGI_FORMAT VertexInputFormatToDXGIFormat(VertexInputFormat vertexInputFormat)
	{
		switch (vertexInputFormat)
		{
		case VertexInputFormat::eR32_SFloat:
			return DXGI_FORMAT_R32_FLOAT;
		case VertexInputFormat::eR32G32_SFloat:
			return DXGI_FORMAT_R32G32_FLOAT;
		case VertexInputFormat::eR32G32B32_SFloat:
			return DXGI_FORMAT_R32G32B32_FLOAT;
		case VertexInputFormat::eR32G32B32A32_SFloat:
			return DXGI_FORMAT_R32G32B32A32_FLOAT;
		case VertexInputFormat::eR8G8B8A8_UNorm:
			return DXGI_FORMAT_R8G8B8A8_UNORM;
		case VertexInputFormat::eR32_UInt:
			return DXGI_FORMAT_R32_UINT;
		case VertexInputFormat::eR32_SInt:
			return DXGI_FORMAT_R32_SINT;
		default:
			CA_LOG_ERR("Unknown Vertex Input Format!");
			return DXGI_FORMAT_UNKNOWN;
		}
	}

	static D3D12_RESOURCE_DESC GetResourceDescFromGPUBufferDescriptor(GPUBufferDescriptor const& inDescriptor, EBufferUsageFlags usageFlags)
	{
		return CD3DX12_RESOURCE_DESC::Buffer(CheckedBufferBytes(inDescriptor), EBufferUsageFlagsToD3D12ResourceFlags(usageFlags));
	}

	inline D3D12_RESOURCE_DESC GetResourceDescFromGPUBufferDescriptor(GPUBufferDescriptor const& desc,
		EResourceUsageFlags usages, uint64_t identity = 0)
	{
		constexpr auto structured = EResourceUsage::eShaderResource | EResourceUsage::eShaderUnorderedAccess;
		constexpr auto allowed = structured | EResourceUsage::eCopy | EResourceUsage::eConstantBuffer |
			EResourceUsage::eIndexInput | EResourceUsage::eVertexInput;
		auto const flags = (usages & EResourceUsage::eShaderUnorderedAccess)
			? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
		try
		{
			if (!usages || (usages & ~allowed))
				throw std::invalid_argument("Invalid D3D12 graph buffer usage");
			if ((usages & structured) && (desc.count > UINT32_MAX ||
				desc.stride > D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES || desc.stride % 4))
				throw std::invalid_argument("Invalid D3D12 structured buffer extent");
			return CD3DX12_RESOURCE_DESC::Buffer(CheckedBufferBytes(desc), flags);
		}
		catch (std::invalid_argument const& error)
		{
			CA_LOG_ERR("D3D12 graph stage=description buffer={} count={} stride={} usage={} flags={} reason={}",
				identity, desc.count, desc.stride, uint32_t(usages), uint32_t(flags), error.what());
			throw;
		}
	}

	constexpr D3D12_RESOURCE_DESC GetResourceDescFromTextureDescriptor(GPUTextureDescriptor const& inDescriptor, ETextureAccessTypeFlags accessType)
	{
		D3D12_RESOURCE_DESC resourceDesc{};
		resourceDesc.Alignment = 0;
		resourceDesc.Dimension = ETextureTypeToResourceDimension(inDescriptor.textureType);
		resourceDesc.Format = TextureStorageFormat(inDescriptor.format,
			accessType.HasAny(ETextureAccessType::eSampled | ETextureAccessType::eSubpassInput));
		resourceDesc.Width = inDescriptor.width;
		resourceDesc.Height = inDescriptor.height;
		resourceDesc.DepthOrArraySize = inDescriptor.layers;
		resourceDesc.MipLevels = inDescriptor.mipLevels;
		resourceDesc.Flags = ETextureAccessTypeToD3D12ResourceFlags(inDescriptor.format, accessType);
		resourceDesc.SampleDesc.Count = EMultiSampleCountToUint(inDescriptor.samples);
		resourceDesc.SampleDesc.Quality = 0;
		resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		return resourceDesc;
	}

	inline D3D12_RESOURCE_DESC GetResourceDescFromTextureDescriptor(GPUTextureDescriptor const& desc,
		EResourceUsageFlags usages, uint64_t identity = 0)
	{
		constexpr auto allowed = EResourceUsage::eRenderTarget | EResourceUsage::eDepthStencilTarget |
			EResourceUsage::eShaderResource | EResourceUsage::eShaderUnorderedAccess | EResourceUsage::eCopy;
		const bool depth = IsDepthStencilFormat(desc.format);
		const bool ds = usages.HasAny(EResourceUsage::eDepthStencilTarget);
		const bool rt = usages.HasAny(EResourceUsage::eRenderTarget);
		const bool uav = usages.HasAny(EResourceUsage::eShaderUnorderedAccess);
		D3D12_RESOURCE_DESC native{};
		native.Flags = GraphTextureFlags(usages);
		native.Format = TextureStorageFormat(desc.format, !ds || usages.HasAny(EResourceUsage::eShaderResource));
		auto reject = [&](char const* reason) {
			CA_LOG_ERR("D3D12 graph stage=description texture={} type={} width={} height={} layers={} mips={} "
				"sampleEnum={} format={} dxgi={} usage={} flags={} reason={}",
				identity, int(desc.textureType), desc.width, desc.height, desc.layers, desc.mipLevels,
				int(desc.samples), int(desc.format), int(native.Format), uint32_t(usages), uint32_t(native.Flags), reason);
			throw std::invalid_argument(reason);
		};

		if (!usages || (usages & ~allowed) || native.Format == DXGI_FORMAT_UNKNOWN)
			reject("Invalid D3D12 texture usage or format");
		if ((depth && (rt || uav)) || (ds && !depth))
			reject("Incompatible D3D12 depth and color usages");
		if (!desc.width || !desc.height || !desc.layers || desc.layers > UINT16_MAX ||
			!desc.mipLevels || desc.mipLevels > UINT16_MAX)
			reject("Invalid D3D12 texture extent");
		if (desc.samples < EMultiSampleCount::e1 || desc.samples > EMultiSampleCount::e64)
			reject("Invalid D3D12 sample count");
		native.SampleDesc.Count = EMultiSampleCountToUint(desc.samples);
		if (native.SampleDesc.Count > D3D12_MAX_MULTISAMPLE_SAMPLE_COUNT ||
			(native.SampleDesc.Count > 1 && (desc.mipLevels != 1 || uav || !(ds || rt) ||
				(desc.textureType != ETextureType::e2D && desc.textureType != ETextureType::e2DArray))))
			reject("Incompatible D3D12 multisample texture");

		auto largest = (std::max)(desc.width, desc.height);
		switch (desc.textureType)
		{
		case ETextureType::e1D:
			if (desc.height != 1 || desc.layers != 1 || desc.width > D3D12_REQ_TEXTURE1D_U_DIMENSION)
				reject("Invalid D3D12 1D extent");
			break;
		case ETextureType::e2D:
		case ETextureType::e2DArray:
		case ETextureType::eCubeMap:
			if (largest > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || desc.layers > D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION ||
				(desc.textureType == ETextureType::e2D && desc.layers != 1) ||
				(desc.textureType == ETextureType::eCubeMap && (desc.width != desc.height || desc.layers != 6)))
				reject("Invalid D3D12 2D or cube extent");
			break;
		case ETextureType::e3D:
			largest = (std::max)(largest, desc.layers);
			if (ds || largest > D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION)
				reject("Invalid D3D12 3D texture");
			break;
		default:
			reject("Unknown D3D12 texture type");
		}
		if (desc.mipLevels > std::bit_width(largest))
			reject("Invalid D3D12 mip chain");
		native.Dimension = ETextureTypeToResourceDimension(desc.textureType);
		native.Width = desc.width;
		native.Height = desc.height;
		native.DepthOrArraySize = static_cast<UINT16>(desc.layers);
		native.MipLevels = static_cast<UINT16>(desc.mipLevels);
		native.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		return native;
	}

	constexpr D3D12_UNORDERED_ACCESS_VIEW_DESC GetUAVDescFromGPUTextureDescriptor(
		GPUTextureDescriptor const& inDescriptor
		, GPUTextureView textureView)
	{
		if (inDescriptor.textureType == ETextureType::e3D)
		{
			if (!ResolveVolumeShaderView(inDescriptor, true, textureView))
				throw std::invalid_argument("Invalid D3D12 volume shader view range");
		}
		else textureView.Sanitize(inDescriptor);
		D3D12_UNORDERED_ACCESS_VIEW_DESC result{};
		result.Format = ETextureFormatToDXGIFotmat(inDescriptor.format);
		result.ViewDimension = ETextureTypeToUAVDimension(inDescriptor.textureType);
		switch (inDescriptor.textureType)
		{
		case ETextureType::e1D:
		{
			result.Texture1D.MipSlice = textureView.baseMip;
		}
		break;
		case ETextureType::e2D:
			result.Texture2D.PlaneSlice = 0;
			result.Texture2D.MipSlice = textureView.baseMip;
			break;
		case ETextureType::e3D:
			result.Texture3D.MipSlice = textureView.baseMip;
			result.Texture3D.FirstWSlice = textureView.baseLayer;
			result.Texture3D.WSize = textureView.layerCount;
			break;
		case ETextureType::eCubeMap:
		case ETextureType::e2DArray:
			result.Texture2DArray.PlaneSlice = 0;
			result.Texture2DArray.MipSlice = textureView.baseMip;
			result.Texture2DArray.FirstArraySlice = textureView.baseLayer;
			result.Texture2DArray.ArraySize = textureView.layerCount;
			break;
		}
		return result;
	}

	constexpr uint32_t EColorChannelToInt(EColorChannel colorChannel)
	{
		return static_cast<uint32_t>(colorChannel);
	}

	constexpr D3D12_SHADER_RESOURCE_VIEW_DESC GetSRVDescFromGPUTextureDescriptor(
		GPUTextureDescriptor const& inDescriptor
		, GPUTextureView textureView)
	{
		if (inDescriptor.textureType == ETextureType::e3D)
		{
			if (!ResolveVolumeShaderView(inDescriptor, false, textureView))
				throw std::invalid_argument("Invalid D3D12 volume shader view range");
		}
		else textureView.Sanitize(inDescriptor);
		D3D12_SHADER_RESOURCE_VIEW_DESC result{};
		result.Format = TextureSRVFormat(inDescriptor.format, textureView.aspect);
		result.ViewDimension = ETextureTypeToSRVDimension(inDescriptor.textureType);
		result.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
			EColorChannelToInt(textureView.swizzle.r),
			EColorChannelToInt(textureView.swizzle.g),
			EColorChannelToInt(textureView.swizzle.b),
			EColorChannelToInt(textureView.swizzle.a)
		);
		if (inDescriptor.samples != EMultiSampleCount::e1)
		{
			if (inDescriptor.textureType == ETextureType::e2DArray)
			{
				result.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY;
				result.Texture2DMSArray.FirstArraySlice = textureView.baseLayer;
				result.Texture2DMSArray.ArraySize = textureView.layerCount;
			}
			else result.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
			return result;
		}
		UINT const plane = textureView.aspect == ETextureAspect::eStencil ? 1u : 0u;
		switch (inDescriptor.textureType)
		{
		case ETextureType::e1D:
		{
			result.Texture1D.MipLevels = textureView.mipCount;
			result.Texture1D.MostDetailedMip = textureView.baseMip;
			result.Texture1D.ResourceMinLODClamp = 0;
		}
			break;
		case ETextureType::e2D:
			result.Texture2D.PlaneSlice = plane;
			result.Texture2D.MipLevels = textureView.mipCount;
			result.Texture2D.MostDetailedMip = textureView.baseMip;
			result.Texture2D.ResourceMinLODClamp = 0;
			break;
		case ETextureType::e3D:
			result.Texture3D.MipLevels = textureView.mipCount;
			result.Texture3D.MostDetailedMip = textureView.baseMip;
			result.Texture3D.ResourceMinLODClamp = 0;
			break;
		case ETextureType::e2DArray:
			result.Texture2DArray.PlaneSlice = plane;
			result.Texture2DArray.MipLevels = textureView.mipCount;
			result.Texture2DArray.MostDetailedMip = textureView.baseMip;
			result.Texture2DArray.ResourceMinLODClamp = 0;
			result.Texture2DArray.FirstArraySlice = textureView.baseLayer;
			result.Texture2DArray.ArraySize = textureView.layerCount;
			break;
		case ETextureType::eCubeMap:
			result.TextureCube.MipLevels = textureView.mipCount;
			result.TextureCube.MostDetailedMip = textureView.baseMip;
			result.TextureCube.ResourceMinLODClamp = 0;
			break;
		}
		return result;
	}

	 
	inline D3D12_SHADER_RESOURCE_VIEW_DESC GetSRVDescFromGPUBufferDescriptor(GPUBufferDescriptor const& inDescriptor, BufferRange range)
	{
		D3D12_SHADER_RESOURCE_VIEW_DESC result{};
		result.Format = DXGI_FORMAT_UNKNOWN;
		result.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
		result.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		result.Buffer.FirstElement = range.FirstElement(inDescriptor);
		result.Buffer.NumElements = static_cast<UINT>(inDescriptor.count);
		result.Buffer.StructureByteStride = static_cast<UINT>(inDescriptor.stride);
		result.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
		return result;
	}

	inline D3D12_UNORDERED_ACCESS_VIEW_DESC GetUAVDescFromGPUBufferDescriptor(GPUBufferDescriptor const& inDescriptor, BufferRange range)
	{
		D3D12_UNORDERED_ACCESS_VIEW_DESC result{};
		result.Format = DXGI_FORMAT_UNKNOWN;
		result.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
		result.Buffer.CounterOffsetInBytes = 0;
		result.Buffer.FirstElement = range.FirstElement(inDescriptor);
		result.Buffer.NumElements = static_cast<UINT>(inDescriptor.count);
		result.Buffer.StructureByteStride = static_cast<UINT>(inDescriptor.stride);
		result.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
		return result;
	}

	constexpr D3D12_CONSTANT_BUFFER_VIEW_DESC GetCBVDescFromGPUBufferDescriptor(D3D12_GPU_VIRTUAL_ADDRESS address,
		uint32_t bufferSizeInBytes)
	{
		D3D12_CONSTANT_BUFFER_VIEW_DESC result{};
		result.BufferLocation = address;
		result.SizeInBytes = castl::alignto<uint32_t>(bufferSizeInBytes, 256);
		return result;
	}

	constexpr D3D12_RTV_DIMENSION ETextureTypeToRTVDimension(ETextureType textureType, EMultiSampleCount ms)
	{
		switch (textureType)
		{
			case ETextureType::e1D:
				return D3D12_RTV_DIMENSION_TEXTURE1D;
			case ETextureType::e2D:
				if (ms == EMultiSampleCount::e1)
					return D3D12_RTV_DIMENSION_TEXTURE2D;
				else
					return D3D12_RTV_DIMENSION_TEXTURE2DMS;
			case ETextureType::e3D:
				return D3D12_RTV_DIMENSION_TEXTURE3D;
			case ETextureType::e2DArray:
			case ETextureType::eCubeMap:
				if (ms == EMultiSampleCount::e1)
					return D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
				else
					return D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY;
		}
		return D3D12_RTV_DIMENSION_UNKNOWN;
	}

	constexpr D3D12_DSV_DIMENSION ETextureTypeToDSVDimension(ETextureType textureType, EMultiSampleCount ms)
	{
		switch (textureType)
		{
		case ETextureType::e1D:
			return D3D12_DSV_DIMENSION_TEXTURE1D;
		case ETextureType::e2D:
			if (ms == EMultiSampleCount::e1)
				return D3D12_DSV_DIMENSION_TEXTURE2D;
			else
				return D3D12_DSV_DIMENSION_TEXTURE2DMS;
		case ETextureType::e2DArray:
		case ETextureType::eCubeMap:
			if (ms == EMultiSampleCount::e1)
				return D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
			else
				return D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY;
		}
		return D3D12_DSV_DIMENSION_UNKNOWN;
	}

	constexpr D3D12_RENDER_TARGET_VIEW_DESC GetRTVDescFromTextureDescriptor(GPUTextureDescriptor const& inDescriptor)
	{
		D3D12_RENDER_TARGET_VIEW_DESC result{};
		result.Format = ETextureFormatToDXGIFotmat(inDescriptor.format);
		result.ViewDimension = ETextureTypeToRTVDimension(inDescriptor.textureType, inDescriptor.samples);
		if (result.ViewDimension == D3D12_RTV_DIMENSION_TEXTURE2DARRAY) result.Texture2DArray.ArraySize = 1;
		if (result.ViewDimension == D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY) result.Texture2DMSArray.ArraySize = 1;
		if (result.ViewDimension == D3D12_RTV_DIMENSION_TEXTURE3D) result.Texture3D.WSize = 1;
		return result;
	}

	constexpr D3D12_DEPTH_STENCIL_VIEW_DESC GetDSVDescFromTextureDescriptor(GPUTextureDescriptor const& inDescriptor)
	{
		D3D12_DEPTH_STENCIL_VIEW_DESC result{};
		result.Format = ETextureFormatToDXGIFotmat(inDescriptor.format);
		result.ViewDimension = ETextureTypeToDSVDimension(inDescriptor.textureType, inDescriptor.samples);
		if (result.ViewDimension == D3D12_DSV_DIMENSION_TEXTURE2DARRAY) result.Texture2DArray.ArraySize = 1;
		if (result.ViewDimension == D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY) result.Texture2DMSArray.ArraySize = 1;
		return result;
	}

	constexpr D3D12_TEXTURE_ADDRESS_MODE ETextureSamplerAddressModeToD3D12TextureAddressMode(ETextureSamplerAddressMode addressMode)
	{
		switch (addressMode)
		{
		case ETextureSamplerAddressMode::eRepeat:
			return D3D12_TEXTURE_ADDRESS_MODE::D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		case ETextureSamplerAddressMode::eMirroredRepeat:
			return D3D12_TEXTURE_ADDRESS_MODE::D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
		case ETextureSamplerAddressMode::eClampToEdge:
			return D3D12_TEXTURE_ADDRESS_MODE::D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		case ETextureSamplerAddressMode::eClampToBorder:
			return D3D12_TEXTURE_ADDRESS_MODE::D3D12_TEXTURE_ADDRESS_MODE_BORDER;
		default:
			CA_LOG_ERR_BREAK("D3D12 Unknown Texture Address Mode {}", uenum::enum_name(addressMode));
			return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		}
	}

	constexpr D3D12_FILTER_TYPE ETextureSamplerFilterModeToD3D12FilterType(ETextureSamplerFilterMode filterMode)
	{
		switch (filterMode)
		{
		case ETextureSamplerFilterMode::eLinear:
			return D3D12_FILTER_TYPE::D3D12_FILTER_TYPE_LINEAR;
		case ETextureSamplerFilterMode::eNearest:
			return D3D12_FILTER_TYPE::D3D12_FILTER_TYPE_POINT;
		}
	}

	constexpr D3D12_VIEWPORT ViewRectDataToD3D12Viewport(ViewRectData const& inData)
	{
		D3D12_VIEWPORT result{};
		result.TopLeftX = inData.x;
		result.TopLeftY = inData.y;
		result.Width = inData.width;
		result.Height = inData.height;
		result.MinDepth = 0.0f;
		result.MaxDepth = 1.0f;
		return result;
	}

	constexpr D3D12_RECT ViewRectDataToD3D12Rect(ViewRectData const& inData)
	{
		D3D12_RECT result{};
		result.left = static_cast<LONG>(inData.x);
		result.top = static_cast<LONG>(inData.y);
		result.right = static_cast<LONG>(inData.x + inData.width);
		result.bottom = static_cast<LONG>(inData.y + inData.height);
		return result;
	}

	constexpr void TranslateClearColor(GraphicsClearValue const& clearColor, float* pOutClearColor)
	{
		pOutClearColor[0] = clearColor.color.r;
		pOutClearColor[1] = clearColor.color.g;
		pOutClearColor[2] = clearColor.color.b;
		pOutClearColor[3] = clearColor.color.a;
	}

	constexpr void TranslateClearDepthStencil(GraphicsClearValue const& clearDepthStencil, D3D12_DEPTH_STENCIL_VALUE& outClearDepthStencil)
	{
		outClearDepthStencil.Depth = clearDepthStencil.depthStencil.depth;
		outClearDepthStencil.Stencil = clearDepthStencil.depthStencil.stencil;
	}

	constexpr D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE EAttachmentLoadOpToD3D12RenderPassBeginAccess(EAttachmentLoadOp loadOp)
	{
		switch (loadOp)
		{
		case EAttachmentLoadOp::eLoad:
			return D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE::D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE;
		case EAttachmentLoadOp::eClear:
			return D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE::D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR;
		case EAttachmentLoadOp::eDontCare:
			return D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE::D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_DISCARD;
		}
	}

	constexpr D3D12_RENDER_PASS_ENDING_ACCESS_TYPE EAttachmentStoreOpToD3D12RenderPassEndAccess(EAttachmentStoreOp storeOp)
	{
		switch (storeOp)
		{
		case EAttachmentStoreOp::eStore:
			return D3D12_RENDER_PASS_ENDING_ACCESS_TYPE::D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
		case EAttachmentStoreOp::eDontCare:
			return D3D12_RENDER_PASS_ENDING_ACCESS_TYPE::D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD;
		}
	}

}
