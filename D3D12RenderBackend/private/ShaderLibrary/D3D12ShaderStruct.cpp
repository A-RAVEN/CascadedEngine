#include "D3D12ShaderStruct.h"
#include <ShaderBindings.h>
#include <RenderBackend_D3D12.h>

namespace graphics_backend
{
	castl::shared_ptr<ShaderStruct> D3D2ShaderStruct::CloneBlock(ShaderChildSnapshot const& capture) const
	{
		auto result = castl::make_shared<D3D2ShaderStruct>(GetApp(), p_StructData);
		result->m_Version = m_Version;
		result->m_StructLocalUniformStagingBuffer = m_StructLocalUniformStagingBuffer;
		result->m_NameToImageHandles = m_NameToImageHandles;
		result->m_NameToBufferHandles = m_NameToBufferHandles;
		result->m_NameToSamplerDescriptors = m_NameToSamplerDescriptors;
		result->m_NameToSubStructs = m_NameToSubStructs;
		for (auto& [name, children] : result->m_NameToSubStructs)
			for (auto& child : children)
				if (child) child = castl::static_pointer_cast<D3D2ShaderStruct>(capture(child));
		return result;
	}

	D3D2ShaderStruct::D3D2ShaderStruct(RenderBackend_D3D12* app, ShaderCompilerSlang::ShaderStructData const* pStructData)
		: D3D12SubobjectBase(app)
		, p_StructData(pStructData)
	{
		//m_SelfUniformBuffer.resize(p_StructData->m_StructUniforms.m_MemorySize);
		uint64_t offset = 0;
		m_UniformElementOffsetInStagingBuffer.resize(p_StructData->m_StructUniforms.m_Elements.size());
		for (uint32_t i = 0; i < pStructData->m_StructUniforms.m_Elements.size(); ++i)
		{
			auto& elementMeta = pStructData->m_StructUniforms.m_Elements[i];
			m_NameToUniformElementMetaID[elementMeta.m_Name] = i;
			m_UniformElementOffsetInStagingBuffer[i] = offset;
			uint64_t extent = elementMeta.m_ElementCount == 0 ? 0 :
				uint64_t(elementMeta.m_ElementCount - 1) * elementMeta.m_Stride + elementMeta.m_ElementMemorySize;
			if (extent > m_StructLocalUniformStagingBuffer.max_size() - offset)
				throw std::invalid_argument(elementMeta.m_Name.string() + " uniform staging size overflow");
			offset += extent;
		}
		m_StructLocalUniformStagingBuffer.resize(offset);
		for (auto& subStruct : pStructData->m_SubStructReferences)
		{
			m_NameToSubStructs[subStruct.m_Name].resize(subStruct.m_ElementCount);
		}
		for (auto& image : pStructData->m_Textures)
		{
			m_NameToImageHandles[image.m_Name].resize(image.m_ElementCount);
		}
		for (auto& sampler : pStructData->m_TextureSamplers)
		{
			m_NameToSamplerDescriptors[sampler].resize(1);
		}
		for (auto& buffer : pStructData->m_Buffers)
		{
			m_NameToBufferHandles[buffer.m_Name].resize(buffer.m_ElementCount);
		}
	}

	void D3D2ShaderStruct::SetValueInternal(cacore::NameHash const& name, void const* pValue, uint32_t sizeInBytes, uint32_t elementIndex)
	{
		auto found = m_NameToUniformElementMetaID.find(name);
		if (found != m_NameToUniformElementMetaID.end())
		{
			uint32_t metaID = found->second;
			auto& elementMeta = p_StructData->m_StructUniforms.m_Elements[metaID];
			auto offset = m_UniformElementOffsetInStagingBuffer[metaID];
			if (elementMeta.m_ElementMemorySize != sizeInBytes || elementIndex >= elementMeta.m_ElementCount)
				throw std::invalid_argument(name.string() + " invalid uniform size or index");
			auto writingOffset = offset + uint64_t(elementMeta.m_Stride) * elementIndex;
			if (sizeInBytes) memcpy(&m_StructLocalUniformStagingBuffer[writingOffset], pValue, sizeInBytes);
		}
		UpdateVersion();
	}
	void D3D2ShaderStruct::SetImageInternal(cacore::NameHash const& name, ImageHandle const& imageHandle, GPUTextureView const& view, uint32_t elementIndex)
	{
		auto found = m_NameToImageHandles.find(name);
		if (found != m_NameToImageHandles.end())
		{
			auto& imageList = found->second;
			if (elementIndex >= imageList.size()) throw std::out_of_range(name.string() + " invalid image index");
			imageList[elementIndex] = { imageHandle, view };
		}
		UpdateVersion();
	}
	void D3D2ShaderStruct::SetBufferInternal(cacore::NameHash const& name, BufferHandle const& bufferHandle, uint32_t elementIndex)
	{
		auto found = m_NameToBufferHandles.find(name);
		if (found != m_NameToBufferHandles.end())
		{
			auto& bufferList = found->second;
			if (elementIndex >= bufferList.size()) throw std::out_of_range(name.string() + " invalid buffer index");
			bufferList[elementIndex] = bufferHandle;
		}
		UpdateVersion();
	}
	void D3D2ShaderStruct::SetSamplerInternal(cacore::NameHash const& name, TextureSamplerDescriptor const& samplerDesc, uint32_t elementIndex)
	{
		auto found = m_NameToSamplerDescriptors.find(name);
		if (found != m_NameToSamplerDescriptors.end())
		{
			auto& samplerList = found->second;
			// Legacy reflection records sampler names only. The v3 cursor
			// checked the index and carries the complete array extent.
			if (elementIndex >= samplerList.size())
			{
				if (!Parameters()) throw std::invalid_argument("No sampler array layout");
				auto const& type = Parameters()->Root().Field(name.Get()).Type();
				if (type.kind != "array" || elementIndex >= type.length)
					throw std::invalid_argument(type.path + " invalid sampler element");
				samplerList.resize(type.length);
			}
			samplerList[elementIndex] = samplerDesc;
		}
		UpdateVersion();
	}
	void D3D2ShaderStruct::SetStructInternal(cacore::NameHash const& name, castl::shared_ptr<ShaderStruct> const& subStruct, uint32_t elementIndex)
	{
		auto found = m_NameToSubStructs.find(name);
		if (found != m_NameToSubStructs.end())
		{
			auto& structList = found->second;
			if (elementIndex >= structList.size()) throw std::out_of_range(name.string() + " invalid struct index");
			structList[elementIndex] = castl::static_pointer_cast<D3D2ShaderStruct>(subStruct);
		}

		UpdateVersion();
	}
	uint64_t D3D2ShaderStruct::ComputeMaxChildrenVersion() const
	{
		auto latest = m_Version;
		for (auto const& pair : m_NameToSubStructs)
			for (auto const& child : pair.second)
				if (child) latest = castl::max(latest, child->ComputeMaxChildrenVersion());
		return latest;
	}
	void D3D2ShaderStruct::UpdateUniformBuffer(uint64_t uniformBufferVersion, void* pOutBuffer, uint32_t bufferSize, uint32_t offset) const
	{
		//Update Elements(Non Struct)
		if (m_Version > uniformBufferVersion)
		{
			for (uint32_t metaID = 0; metaID < p_StructData->m_StructUniforms.m_Elements.size(); ++metaID)
			{
				auto& elementMeta = p_StructData->m_StructUniforms.m_Elements[metaID];
				auto elementOffset = m_UniformElementOffsetInStagingBuffer[metaID];
				if (!elementMeta.m_ElementCount || !elementMeta.m_ElementMemorySize) continue;
				auto writingOffset = uint64_t(offset) + elementMeta.m_MemoryOffset;
				if (writingOffset > bufferSize)
					throw std::invalid_argument(elementMeta.m_Name.string() + " uniform offset exceeds capacity");
				CopyShaderBytes(elementMeta.m_Name.string(),
					std::span(static_cast<unsigned char*>(pOutBuffer), bufferSize).subspan(writingOffset),
					std::span(m_StructLocalUniformStagingBuffer).subspan(elementOffset),
					elementMeta.m_ElementCount, elementMeta.m_Stride, elementMeta.m_ElementMemorySize);
			}
		}

		//Update Child Structs
		if (!m_NameToSubStructs.empty())
		{
			for (auto& structRef : p_StructData->m_SubStructReferences)
			{
				auto found = m_NameToSubStructs.find(structRef.m_Name);
				CA_ASSERT(found != m_NameToSubStructs.end(), "Sub Struct {} Not Found In Shader Struct {}", structRef.m_Name, p_StructData->m_TypeName);
				if (found != m_NameToSubStructs.end())
				{
					auto& subStructList = found->second;
					for (uint32_t elementID = 0; elementID < structRef.m_ElementCount; ++elementID)
					{
						CA_ASSERT(elementID < subStructList.size(), "Sub Struct {} In Shader Struct {} Has Not Been Set At Element {}", structRef.m_Name, p_StructData->m_TypeName, elementID);
						if (elementID < subStructList.size())
						{
							auto& pSubStruct = subStructList[elementID];
							if (pSubStruct)
							{
								uint64_t childOffset = uint64_t(offset) + structRef.m_MemoryOffset + uint64_t(structRef.m_Stride) * elementID;
								if (childOffset > bufferSize || structRef.m_ElementMemorySize > bufferSize - childOffset)
									throw std::invalid_argument(structRef.m_Name.string() + " child uniform exceeds capacity");
								pSubStruct->UpdateUniformBuffer(uniformBufferVersion, pOutBuffer,
									static_cast<uint32_t>(childOffset + structRef.m_ElementMemorySize), static_cast<uint32_t>(childOffset));
							}
						}
					}
				}
			}
		}

	}
	void D3D2ShaderStruct::Upload(std::span<unsigned char> destination) const
	{
		// A recycled staging allocation can contain values from a previous graph.
		std::fill(destination.begin(), destination.end(), 0);
		UpdateUniformBuffer(0, destination.data(), static_cast<uint32_t>(destination.size()), 0);
	}
	uint64_t D3D2ShaderStruct::GetCBufferSize() const
	{
		return p_StructData->m_StructUniforms.m_MemorySize;
	}
	castl::unordered_map<cacore::NameHash, castl::vector<castl::shared_ptr<D3D2ShaderStruct>>> const& D3D2ShaderStruct::GetSubStructs() const
	{
		return m_NameToSubStructs;
	}

	ETextureAccessType D3D2ShaderStruct::GetTextureAccessType(cacore::NameHash const& textureName) const
	{
		for (auto& texture : p_StructData->m_Textures)
		{
			if (texture.m_Name == textureName)
			{
				switch (texture.m_RWType)
				{
				case ShaderCompilerSlang::EShaderResourceAccess::eReadOnly:
					return ETextureAccessType::eSampled;
				case ShaderCompilerSlang::EShaderResourceAccess::eWriteOnly:
				case ShaderCompilerSlang::EShaderResourceAccess::eReadWrite:
					return ETextureAccessType::eUnorderedAccess;
				}
			}
		}
		return ETextureAccessType::eAccessType_Max;
	}
	ShaderCompilerSlang::EShaderResourceAccess D3D2ShaderStruct::GetBufferRWType(cacore::NameHash const& bufferName) const
	{
		for (auto& buffer : p_StructData->m_Buffers)
		{
			if (buffer.m_Name == bufferName)
			{
				return buffer.m_RWType;
			}
		}
		return ShaderCompilerSlang::EShaderResourceAccess::eUnknown;
	}
	EBufferUsage D3D2ShaderStruct::GetBufferUsage(cacore::NameHash const& bufferName) const
	{
		for (auto& buffer : p_StructData->m_Buffers)
		{
			if (buffer.m_Name == bufferName)
			{
				switch (buffer.m_RWType)
				{
				case ShaderCompilerSlang::EShaderResourceAccess::eReadOnly:
					return EBufferUsage::eStructuredBuffer;
				case ShaderCompilerSlang::EShaderResourceAccess::eWriteOnly:
				case ShaderCompilerSlang::EShaderResourceAccess::eReadWrite:
					return EBufferUsage::eStructuredBuffer;
				}
			}
		}
		return EBufferUsage::eMaxBit;
	}
	void D3D2ShaderStruct::UpdateVersion()
	{
		m_Version = GetApp()->GetCurrentFrameVersion();
	}
}
