#include <VulkanObjects/VulkanShaderStruct.h>
#include <ShaderBindings.h>
#include <RenderBackend_Vulkan.h>
#include <Utils/VulkanDebug.h>
#include <algorithm>

namespace graphics_backend
{
	bool VulkanShaderStruct::SupportsSlicedVolumeUAVViews() const
	{
		return GetApp() != nullptr && GetApp()->SupportsSlicedVolumeViews();
	}

	castl::shared_ptr<ShaderStruct> VulkanShaderStruct::CloneBlock(ShaderChildSnapshot const& capture) const
	{
		auto result = castl::make_shared<VulkanShaderStruct>();
		// Only copy CPU binding state. No new Vulkan objects are needed.
		result->p_StructData = p_StructData;
		result->m_StructTypeName = m_StructTypeName;
		result->m_NameToUniformElementMetaID = m_NameToUniformElementMetaID;
		result->m_UniformElementOffsetInStagingBuffer = m_UniformElementOffsetInStagingBuffer;
		result->m_Version = m_Version;
		result->m_StructLocalUniformStagingBuffer = m_StructLocalUniformStagingBuffer;
		result->m_NameToImageHandles = m_NameToImageHandles;
		result->m_NameToBufferHandles = m_NameToBufferHandles;
		result->m_NameToSamplerDescriptors = m_NameToSamplerDescriptors;
		result->m_NameToSubStructs = m_NameToSubStructs;
		for (auto& [name, children] : result->m_NameToSubStructs)
			for (auto& child : children)
				if (child) child = castl::static_pointer_cast<VulkanShaderStruct>(capture(child));
		return result;
	}

	void VulkanShaderStruct::Init(ShaderCompilerSlang::ShaderStructData const* pStructData)
	{
		RequireMutable();
		p_StructData = pStructData;
		if (p_StructData == nullptr)
		{
			CA_LOG_WARN("VulkanShaderStruct::Init - null pStructData");
			return;
		}
		m_StructTypeName = pStructData->m_TypeName;

		// Initialize uniform staging buffer (Phase 6.4)
		uint64_t offset = 0;
		m_UniformElementOffsetInStagingBuffer.resize(pStructData->m_StructUniforms.m_Elements.size());
		for (uint32_t i = 0; i < pStructData->m_StructUniforms.m_Elements.size(); ++i)
		{
			auto& elementMeta = pStructData->m_StructUniforms.m_Elements[i];
			m_NameToUniformElementMetaID[elementMeta.m_Name] = i;
			m_UniformElementOffsetInStagingBuffer[i] = offset;
			if (!elementMeta.m_ElementCount) continue;
			uint64_t extent = uint64_t(elementMeta.m_ElementCount - 1) * elementMeta.m_Stride + elementMeta.m_ElementMemorySize;
			if (extent > UINT32_MAX - offset)
				throw std::invalid_argument(std::string(elementMeta.m_Name.c_str()) + " uniform staging size overflow");
			offset += extent;
		}
		m_StructLocalUniformStagingBuffer.resize(offset);

		// Initialize resource handle maps (Phase 7, matching D3D12 pattern)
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

		// Descriptor object creation (DescriptorSetLayout, PipelineLayout, DescriptorPool, DescriptorSet)
		// is deferred to the BuildResources stage, which belongs to a subsequent change.
		// VulkanShaderStruct will not hold any descriptor Vulkan objects until BuildResources is implemented.

		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanShaderStruct initialized for type: {}", m_StructTypeName.c_str());
	}

	void VulkanShaderStruct::Release()
	{
		if (IsFrozen()) return;
		// GAP-C (design D5 / [AUDIT-10]): only touch GetDevice() when there is actually a Vulkan
		// object to destroy. An unconditional GetDevice() derefs pApp and would access a dangling
		// pApp if this object is released after the backend is torn down.
		if (m_DescriptorSet)
		{
			GetDevice().freeDescriptorSets(m_DescriptorPool, m_DescriptorSet);
			m_DescriptorSet = nullptr;
		}

		if (m_DescriptorPool)
		{
			GetDevice().destroyDescriptorPool(m_DescriptorPool);
			m_DescriptorPool = nullptr;
		}

		if (m_PipelineLayout)
		{
			GetDevice().destroyPipelineLayout(m_PipelineLayout);
			m_PipelineLayout = nullptr;
		}

		if (m_DescriptorSetLayout)
		{
			GetDevice().destroyDescriptorSetLayout(m_DescriptorSetLayout);
			m_DescriptorSetLayout = nullptr;
		}

		m_StructLocalUniformStagingBuffer.clear();
		m_NameToUniformElementMetaID.clear();
		m_UniformElementOffsetInStagingBuffer.clear();
		m_NameToSubStructs.clear();
		m_NameToImageHandles.clear();
		m_NameToBufferHandles.clear();
		m_NameToSamplerDescriptors.clear();
	}

	void VulkanShaderStruct::SetValueInternal(cacore::NameHash const& name
		, void const* pValue
		, uint32_t sizeInBytes
		, uint32_t elementIndex)
	{
		// Write directly to staging buffer (Phase 6 pattern)
		auto found = m_NameToUniformElementMetaID.find(name);
		if (found != m_NameToUniformElementMetaID.end())
		{
			uint32_t metaID = found->second;
			auto& elementMeta = p_StructData->m_StructUniforms.m_Elements[metaID];
			auto offset = m_UniformElementOffsetInStagingBuffer[metaID];
			if (elementMeta.m_ElementMemorySize != sizeInBytes || elementIndex >= elementMeta.m_ElementCount)
				throw std::invalid_argument(std::string(name.c_str()) + " invalid uniform size or element");
			auto writingOffset = offset + uint64_t(elementMeta.m_Stride) * elementIndex;
			if (sizeInBytes)
				memcpy(m_StructLocalUniformStagingBuffer.data() + writingOffset, pValue, sizeInBytes);
		}
		UpdateVersion();
	}

	void VulkanShaderStruct::SetImageInternal(cacore::NameHash const& name
		, ImageHandle const& imageHandle, GPUTextureView const& view
		, uint32_t elementIndex)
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

	void VulkanShaderStruct::SetBufferInternal(cacore::NameHash const& name
		, BufferHandle const& bufferHandle
		, uint32_t elementIndex)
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

	void VulkanShaderStruct::SetSamplerInternal(cacore::NameHash const& name
		, TextureSamplerDescriptor const& samplerDesc
		, uint32_t elementIndex)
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

	void VulkanShaderStruct::SetStructInternal(cacore::NameHash const& name
		, castl::shared_ptr<ShaderStruct> const& subStruct
		, uint32_t elementIndex)
	{
		auto found = m_NameToSubStructs.find(name);
		if (found != m_NameToSubStructs.end())
		{
			auto& structList = found->second;
			if (elementIndex >= structList.size()) throw std::out_of_range(name.string() + " invalid struct index");
			structList[elementIndex] = castl::static_pointer_cast<VulkanShaderStruct>(subStruct);
		}
		UpdateVersion();
	}

	void VulkanShaderStruct::UpdateVersion()
	{
		++m_Version;
	}

	uint64_t VulkanShaderStruct::ComputeMaxChildrenVersion() const
	{
		auto latest = m_Version;
		for (auto const& pair : m_NameToSubStructs)
			for (auto const& child : pair.second)
				if (child) latest = castl::max(latest, child->ComputeMaxChildrenVersion());
		return latest;
	}

	// Phase 6.5: UpdateUniformBuffer implementation
	void VulkanShaderStruct::UpdateUniformBuffer(uint64_t uniformBufferVersion, void* pOutBuffer, uint32_t bufferSize, uint32_t offset) const
	{
		if (p_StructData == nullptr)
			return;

		// Update Elements (Non Struct)
		if (m_Version > uniformBufferVersion)
		{
			for (uint32_t metaID = 0; metaID < p_StructData->m_StructUniforms.m_Elements.size(); ++metaID)
			{
				auto& elementMeta = p_StructData->m_StructUniforms.m_Elements[metaID];
				auto elementOffset = m_UniformElementOffsetInStagingBuffer[metaID];
				if (!elementMeta.m_ElementCount || !elementMeta.m_ElementMemorySize) continue;
				auto writingOffset = uint64_t(offset) + elementMeta.m_MemoryOffset;
				auto path = std::string(m_StructTypeName.c_str()) + "." + elementMeta.m_Name.c_str();
				if (writingOffset > bufferSize)
					throw std::invalid_argument(path + " invalid uniform destination offset");
				auto destination = std::span(static_cast<unsigned char*>(pOutBuffer), bufferSize);
				auto source = std::span(m_StructLocalUniformStagingBuffer);
				CopyShaderBytes(path, destination.subspan(writingOffset), source.subspan(elementOffset),
					elementMeta.m_ElementCount, elementMeta.m_Stride, elementMeta.m_ElementMemorySize);
			}
		}

		// Update Child Structs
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
								auto childOffset = uint64_t(offset) + structRef.m_MemoryOffset + uint64_t(structRef.m_Stride) * elementID;
								if (childOffset > bufferSize)
									throw std::invalid_argument(std::string(structRef.m_Name.c_str()) + " invalid uniform child offset");
								pSubStruct->UpdateUniformBuffer(uniformBufferVersion
									, pOutBuffer
									, bufferSize
									, static_cast<uint32_t>(childOffset));
							}
						}
					}
				}
			}
		}
	}

	void VulkanShaderStruct::UploadConstants(std::span<unsigned char> destination) const
	{
		auto size = p_StructData->m_StructUniforms.m_MemorySize;
		if (size > destination.size())
			throw std::invalid_argument(std::string(m_StructTypeName.c_str()) + " short Vulkan uniform allocation");
		// A never-written block (or an absent child) still has zero-valued
		// ordinary data, even when the upload allocation is recycled.
		std::fill(destination.begin(), destination.end(), 0);
		UpdateUniformBuffer(0, destination.data(), size, 0);
	}

	uint64_t VulkanShaderStruct::GetCBufferSize() const
	{
		if (p_StructData == nullptr)
			return 0;
		uint64_t size = p_StructData->m_StructUniforms.m_MemorySize;
		return (size + 255) & ~255ULL;
	}

	ETextureAccessType VulkanShaderStruct::GetTextureAccessType(cacore::NameHash const& textureName) const
	{
		if (p_StructData == nullptr)
			return ETextureAccessType::eAccessType_Max;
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

	ShaderCompilerSlang::EShaderResourceAccess VulkanShaderStruct::GetBufferRWType(cacore::NameHash const& bufferName) const
	{
		if (p_StructData == nullptr)
			return ShaderCompilerSlang::EShaderResourceAccess::eUnknown;
		for (auto& buffer : p_StructData->m_Buffers)
		{
			if (buffer.m_Name == bufferName)
			{
				return buffer.m_RWType;
			}
		}
		return ShaderCompilerSlang::EShaderResourceAccess::eUnknown;
	}
}
