#include "../../../Tools/GpuSyncTrace.h"
#include <GPUGraph/VulkanResourceBindingInstance.h>
#include "../../../Tools/TransientIntervalTrace.h"
#include <GPUGraph/VulkanGraphExecutor.h>
#include <Utils/VulkanDebug.h>
#include <string>
#include <GPUGraph/VulkanConstantBufferManager.h>
#include <VulkanObjects/VulkanShaderStruct.h>
#include <ShaderLibrary/VulkanBindingType.h>
#include <RenderBackend_Vulkan.h>

namespace graphics_backend
{
	namespace
	{
		class PackedConstants final : public VulkanConstantSource
		{
			std::string path;
			std::vector<unsigned char> bytes;
		public:
			PackedConstants(ShaderBindingRange const& range, ShaderBindingValue&& value)
				: path(range.path), bytes(std::move(value.bytes))
			{
				if (!range.byteSize || bytes.size() != range.byteSize)
					throw std::invalid_argument(path + " invalid Vulkan uniform size");
			}

			uint64_t GetCBufferSize() const override
			{
				// Keep the transfer region word aligned without reading beyond the source.
				return (bytes.size() + 3u) & ~uint64_t(3);
			}

			void UploadConstants(std::span<unsigned char> destination) const override
			{
				CopyShaderBytes(path, destination, bytes, 1, bytes.size(), bytes.size());
			}
		};

		void CheckDescriptor(VulkanShaderResourceBindingInfo const& table,
			ShaderBindingRange const& range, uint32_t first, uint32_t total)
		{
			for (auto const& set : table.setLayoutInfos)
			{
				if (set.setIndex != range.space) continue;
				for (auto const& entry : set.bindings)
				{
					if (entry.binding != range.slot) continue;
					if (entry.descriptorType != static_cast<uint32_t>(VulkanBindingType(range)))
						throw std::invalid_argument(range.path + " unexpected Vulkan descriptor type");
					CheckShaderBindingCapacity(range, first, entry.descriptorCount);
					if (entry.descriptorCount != total)
						throw std::invalid_argument(range.path + " inconsistent Vulkan descriptor count");
					return;
				}
			}
			throw std::invalid_argument(range.path + " missing Vulkan descriptor binding");
		}
	}

	// ReflectResourceBindings: Walk the shader binding hierarchy (BFS) and invoke callback for each binding pair
	// References D3D12 ReflectResourceBindings in GPUResourceBindingInstance.cpp
	struct VulkanBindingPair
	{
		VulkanStructBindingInfo const* pBindingInfo;
		VulkanShaderStruct const* pStruct;
		uint32_t bindingOffset;
	};

	static void ReflectResourceBindings(VulkanShaderResourceBindingInfo const& bindingData
		, castl::unordered_map<cacore::NameHash, VulkanShaderStruct const*> const& resourceBindings
		, castl::function<void(VulkanBindingPair const&)> hierarchyBoundCallback)
	{
		castl::deque<VulkanBindingPair> hierarchies;

		// Start from root struct binding
		if (bindingData.structBindingInfos.empty())
			throw std::invalid_argument("Vulkan shader binding hierarchy unavailable");
		auto& rootBinding = bindingData.structBindingInfos[0];
		for (uint32_t id = 0; id < rootBinding.subStructCount; ++id)
		{
			auto findRootShaderStruct = [&](cacore::NameHash const& inName) -> VulkanShaderStruct const*
			{
				auto found = resourceBindings.find(inName);
				if (found != resourceBindings.end())
				{
					return found->second;
				}
				throw std::invalid_argument(std::string(inName.c_str()) + " missing root shader struct");
			};

			uint32_t subBindingID = rootBinding.subStructOffset + id;
			auto& subBindingInfo = bindingData.structBindingInfos[subBindingID];
			hierarchies.push_back(VulkanBindingPair{ &subBindingInfo, findRootShaderStruct(subBindingInfo.structBindingName), 0 });
		}

		// BFS traversal
		while (!hierarchies.empty())
		{
			VulkanBindingPair bindingPair = hierarchies.front();
			hierarchyBoundCallback(bindingPair);
			hierarchies.pop_front();

			if (bindingPair.pBindingInfo != nullptr && bindingPair.pStruct != nullptr)
			{
				auto& itrHierarchy = *bindingPair.pBindingInfo;
				auto& itrStruct = *bindingPair.pStruct;
				uint32_t offset = bindingPair.bindingOffset;

				auto findShaderStructsFromParent = [&](cacore::NameHash const& inName)
					-> castl::vector<castl::shared_ptr<VulkanShaderStruct>> const*
				{
					auto found = itrStruct.GetSubStructs().find(inName);
					if (found != itrStruct.GetSubStructs().end())
					{
						return &found->second;
					}
					throw std::invalid_argument(std::string(itrHierarchy.structBindingName.c_str()) +
						"." + inName.c_str() + " missing shader struct");
				};

				for (uint32_t id = 0; id < itrHierarchy.subStructCount; ++id)
				{
					uint32_t subBindingID = itrHierarchy.subStructOffset + id;
					auto& subHierarchy = bindingData.structBindingInfos[subBindingID];
					castl::vector<castl::shared_ptr<VulkanShaderStruct>> const* pStructs = findShaderStructsFromParent(subHierarchy.structBindingName);
					auto tryGetpStruct = [&](uint32_t elementID) -> VulkanShaderStruct const*
					{
						if (pStructs == nullptr)
							return nullptr;
						castl::vector<castl::shared_ptr<VulkanShaderStruct>> const& structs = *pStructs;
						if (structs.size() <= elementID)
							return nullptr;
						return static_cast<VulkanShaderStruct const*>(structs[elementID].get());
					};
					// Legacy files store a cumulative count for each hierarchy.
					if (!itrHierarchy.elementCount || !subHierarchy.elementCount ||
						subHierarchy.elementCount % itrHierarchy.elementCount)
						throw std::invalid_argument(std::string(subHierarchy.structBindingName.c_str()) + " invalid struct array size");
					auto const width = subHierarchy.elementCount / itrHierarchy.elementCount;
					for (uint32_t elementID = 0; elementID < width; ++elementID)
					{
						uint32_t resolvedOffset = elementID + offset * width;
						VulkanShaderStruct const* itrSubStruct = tryGetpStruct(elementID);
						hierarchies.push_back(VulkanBindingPair{ &subHierarchy, itrSubStruct, resolvedOffset });
					}
				}
			}
		}
	}

	void VulkanResourceBindingInstance::Init(VulkanShaderResourceSet const& resourceSet)
	{
		m_DescriptorSets.clear();
		m_PendingWrites.clear();
		m_BufferInfos.clear();
		m_ImageInfos.clear();
		m_CBufferBindings.clear();
		m_ImageBindings.clear();
		m_BufferBindings.clear();
		m_SamplerBindings.clear();

		m_Generation = resourceSet.generation;
		p_ShaderFileInfo = GetApp()->GetShaderFileInfo(resourceSet.shaderInfo, m_Generation);
		if (p_ShaderFileInfo == nullptr)
		{
			CA_LOG_WARN("VulkanResourceBindingInstance::Init - shader file info not found for {}", resourceSet.shaderInfo.path.GetHash());
			return;
		}

		auto& shaderBindingInfo = p_ShaderFileInfo->shaderBindingInfo;
		auto ref = ShaderReference::Parse(resourceSet.shaderInfo.path.Get());
		auto layout = GetApp()->FindTargetLayoutAt(m_Generation, ref.entry + ".slang");
		if (layout && UsesShaderBindings(*layout))
		{
			auto plan = ResolveShaderBindings(*layout, [&](std::string const& name) -> ShaderParameters const*
			{
				auto it = resourceSet.resourceDic.find(name.c_str());
				return it != resourceSet.resourceDic.end() && it->second ? it->second->Parameters() : nullptr;
			});

			// Validate the complete plan before registering any graph resources.
			for (auto const& range : plan)
			{
				CheckDescriptor(shaderBindingInfo, range, 0, range.count);
				if (range.space >= GetApp()->GetDeviceLimits().maxBoundDescriptorSets)
					throw std::invalid_argument(range.path + " Vulkan descriptor set exceeds device limit");
				if (range.elements.size() != range.count)
					throw std::invalid_argument(range.path + " incomplete Vulkan binding");
			}

			using Type = ShaderCompilerSlang::EShaderResourceType;
			using Access = ShaderCompilerSlang::EShaderResourceAccess;
			size_t rangeIndex = 0;
			for (auto& range : plan)
			{
				auto const& members = p_ShaderFileInfo->reflectionData.m_BindingInfo.m_NativeUsage.ranges.at(rangeIndex++);
				auto usage = range.writable ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource;
				auto access = range.writable ? Access::eReadWrite : Access::eReadOnly;
				auto name = range.path.c_str();
				switch (range.kind)
				{
				case ShaderBindingKind::Constant:
					for (uint32_t i = 0; i < range.count; ++i)
					{
						auto& cbuffer = m_CBufferBindings.emplace_back();
						cbuffer.bindingInfo = {range.space, range.count, range.slot, members, name};
						cbuffer.offset = i;
						cbuffer.ownedSource = castl::make_shared<PackedConstants>(range, std::move(range.elements[i]));
						cbuffer.source = cbuffer.ownedSource.get();
					}
					break;
				case ShaderBindingKind::Image:
				{
					auto& image = m_ImageBindings.emplace_back();
					image.bindingInfo = {range.writable ? Type::eRWTexture : Type::eTexture, access,
						range.space, range.count, range.slot, members, name};
					image.resourceUsages = usage;
					image.bindings.reserve(range.count);
					for (auto const& value : range.elements)
						image.bindings.emplace_back(value.image, value.view);
					break;
				}
				case ShaderBindingKind::Buffer:
				{
					auto& buffer = m_BufferBindings.emplace_back();
					buffer.bindingInfo = {range.writable ? Type::eRWStructuredBuffer : Type::eStructuredBuffer, access,
						range.space, range.count, range.slot, members, name};
					buffer.resourceUsages = usage;
					buffer.bindings.reserve(range.count);
					for (auto const& value : range.elements) buffer.bindings.push_back(value.buffer);
					break;
				}
				case ShaderBindingKind::Sampler:
				{
					auto& sampler = m_SamplerBindings.emplace_back();
					sampler.bindingInfo = {range.space, range.count, range.slot, members, name};
					sampler.samplerDescriptors.reserve(range.count);
					for (auto const& value : range.elements) sampler.samplerDescriptors.push_back(value.sampler);
					break;
				}
				}
			}
			return;
		}

		ReflectResourceBindings(shaderBindingInfo, resourceSet.resourceDic, [&](VulkanBindingPair const& hierarchyBound)
		{
			CA_ASSERT_BREAK(hierarchyBound.pBindingInfo != nullptr, "Invalid Hierarchy");
			if (!hierarchyBound.pStruct)
				throw std::invalid_argument(std::string(hierarchyBound.pBindingInfo->structBindingName.c_str()) + " unbound shader struct");

			auto& structBindingInfo = *hierarchyBound.pBindingInfo;
			auto pStruct = hierarchyBound.pStruct;
			uint32_t offset = hierarchyBound.bindingOffset;
			auto firstElement = [&](auto const& info, cacore::NameHash const& name, ShaderBindingKind kind,
				size_t width, bool writable = false)
			{
				ShaderBindingRange range{};
				range.kind = kind;
				range.space = info.spaceID;
				range.slot = info.bindingID;
				range.path = name.c_str();
				range.writable = writable;
				if (!width || width > UINT32_MAX || width * structBindingInfo.elementCount != info.elementCount ||
					offset >= structBindingInfo.elementCount)
					throw std::invalid_argument(range.path + " invalid legacy Vulkan descriptor extent");
				range.count = static_cast<uint32_t>(width);
				auto first = offset * range.count;
				CheckDescriptor(shaderBindingInfo, range, first, info.elementCount);
				return first;
			};

			// CBuffer bindings
			for (auto cbufferID : structBindingInfo.cbufferRefs)
			{
				auto& bindingInfo = shaderBindingInfo.cbufferInfos[cbufferID];
				CBufferBindingElement cbufferElement{};
				cbufferElement.bindingInfo = bindingInfo;
				cbufferElement.offset = firstElement(bindingInfo, bindingInfo.cbufferStructName, ShaderBindingKind::Constant, 1);
				cbufferElement.source = pStruct;
				m_CBufferBindings.push_back(cbufferElement);
			}

			// Image bindings
			auto& imageHandles = pStruct->GetImageHandles();
			for (auto imageID : structBindingInfo.imageRefs)
			{
				auto& bindingInfo = shaderBindingInfo.imageInfos[imageID];
				auto found = imageHandles.find(bindingInfo.imageBindingName);
				if (found == imageHandles.end())
					throw std::invalid_argument(std::string(bindingInfo.imageBindingName.c_str()) + " missing legacy image");
				auto& imageList = found->second;
				ImageBindingElement imageElement{};
				imageElement.bindingInfo = bindingInfo;
				imageElement.offset = firstElement(bindingInfo, bindingInfo.imageBindingName,
					ShaderBindingKind::Image, imageList.size(), bindingInfo.isUAV());
				imageElement.resourceUsages = bindingInfo.isUAV() ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource;
				for (uint32_t imgID = 0; imgID < imageList.size(); ++imgID)
				{
					imageElement.bindings.push_back(imageList[imgID]);
				}
				m_ImageBindings.push_back(imageElement);
			}

			// Buffer bindings
			auto& bufferHandles = pStruct->GetBufferHandles();
			for (auto bufferID : structBindingInfo.bufferRefs)
			{
				auto& bindingInfo = shaderBindingInfo.bufferInfos[bufferID];
				auto found = bufferHandles.find(bindingInfo.bufferBindingName);
				if (found == bufferHandles.end())
					throw std::invalid_argument(std::string(bindingInfo.bufferBindingName.c_str()) + " missing legacy buffer");
				auto& bufferList = found->second;
				BufferBindingElement bufferElement{};
				bufferElement.bindingInfo = bindingInfo;
				bufferElement.offset = firstElement(bindingInfo, bindingInfo.bufferBindingName,
					ShaderBindingKind::Buffer, bufferList.size(), bindingInfo.isUAV());
				bufferElement.resourceUsages = bindingInfo.isUAV() ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource;
				for (uint32_t bufID = 0; bufID < bufferList.size(); ++bufID)
				{
					bufferElement.bindings.push_back(bufferList[bufID]);
				}
				m_BufferBindings.push_back(bufferElement);
			}

			// Sampler bindings
			auto& samplerDescs = pStruct->GetSamplerDescriptors();
			for (auto samplerID : structBindingInfo.samplerRefs)
			{
				auto& bindingInfo = shaderBindingInfo.samplerInfos[samplerID];
				auto found = samplerDescs.find(bindingInfo.samplerBindingName);
				if (found == samplerDescs.end())
					throw std::invalid_argument(std::string(bindingInfo.samplerBindingName.c_str()) + " missing legacy sampler");
				auto& samplerList = found->second;
				SamplerBindingElement samplerElement{};
				samplerElement.bindingInfo = bindingInfo;
				samplerElement.offset = firstElement(bindingInfo, bindingInfo.samplerBindingName,
					ShaderBindingKind::Sampler, samplerList.size());
				for (uint32_t smpID = 0; smpID < samplerList.size(); ++smpID)
				{
					samplerElement.samplerDescriptors.push_back(samplerList[smpID]);
				}
				m_SamplerBindings.push_back(samplerElement);
			}
		});
	}

	void VulkanResourceBindingInstance::Release()
	{
		m_DescriptorSets.clear();
		m_PendingWrites.clear();
		m_BufferInfos.clear();
		m_ImageInfos.clear();
		m_CBufferBindings.clear();
		m_ImageBindings.clear();
		m_BufferBindings.clear();
		m_SamplerBindings.clear();
		p_ShaderFileInfo = nullptr;
		m_Generation.reset();
	}

	static vk::ShaderStageFlags ToShaderStageFlags(EShaderTypeFlags flags)
	{
		vk::ShaderStageFlags result{};
		IterateShaderTypeFlags(flags, [&result](EShaderTypeMask mask)
		{
			switch (mask)
			{
			case EShaderTypeMask::eVert: result |= vk::ShaderStageFlagBits::eVertex; break;
			case EShaderTypeMask::eFrag: result |= vk::ShaderStageFlagBits::eFragment; break;
			case EShaderTypeMask::eComp: result |= vk::ShaderStageFlagBits::eCompute; break;
			case EShaderTypeMask::eTessCtr: result |= vk::ShaderStageFlagBits::eTessellationControl; break;
			case EShaderTypeMask::eTessEvl: result |= vk::ShaderStageFlagBits::eTessellationEvaluation; break;
			case EShaderTypeMask::eGeom: result |= vk::ShaderStageFlagBits::eGeometry; break;
			default: break;
			}
		});
		return result;
	}

	void VulkanResourceBindingInstance::BuildResources(VulkanGraphLocalResourceManager& resourceManager, VulkanConstantBufferManager& cbufferManager, GPUGraph const& graph)
	{
		if (p_ShaderFileInfo == nullptr)
			return;

		// 3.2: Lookup CBuffer resource IDs (pre-registered in RegisterCBufferForAliasing)
		for (auto& cbuffer : m_CBufferBindings)
		{
			cbuffer.gpuBufferResourceId = cbufferManager.GetResourceId(cbuffer.source);
			if (!cbuffer.gpuBufferResourceId)
				throw std::invalid_argument(std::string(cbuffer.bindingInfo.cbufferStructName.c_str()) + " missing uniform allocation");
			cbuffer.usingStages = ToShaderStageFlags(p_ShaderFileInfo->GetSynchronizationStages(cbuffer.bindingInfo.usageMask));
		}

		// Check views when staging the writes below, after graph allocation
		// and aliasing. Never allocate a fallback resource here.
		for (auto& image : m_ImageBindings)
			image.usingStages = ToShaderStageFlags(p_ShaderFileInfo->GetSynchronizationStages(image.bindingInfo.usageMask));
		for (auto& buffer : m_BufferBindings)
			buffer.usingStages = ToShaderStageFlags(p_ShaderFileInfo->GetSynchronizationStages(buffer.bindingInfo.usageMask));

		// 3.5: Set usingStages for sampler bindings
		for (auto& sampler : m_SamplerBindings)
		{
			sampler.usingStages = ToShaderStageFlags(p_ShaderFileInfo->GetSynchronizationStages(sampler.bindingInfo.usageMask));
		}
	}

	void VulkanResourceBindingInstance::BuildDescriptors(VulkanGraphLocalResourceManager& resourceManager, vk::DescriptorPool pool)
	{
		// NOTE: Every frame, VulkanFrameContext::Aquire() calls vkResetDescriptorPool,
		// which returns ALL descriptor sets in the pool to the initial (blank) state.
		// Consequently, every vkDescriptorSet allocated from this pool is empty and
		// requires full vkUpdateDescriptorSets rewrite — even if the underlying buffer/
		// image/sampler handles are unchanged from the previous frame.
		//
		// TODO: future work — descriptor write caching can be implemented once the
		// descriptor pool lifecycle is restructured to support cross-frame set reuse.
		// See design.md D1 for three candidate strategies (FREE_DESCRIPTOR_SET_BIT +
		// vkFreeDescriptorSets, cross-frame set reuse, or multi-pool rotation).
		if (p_ShaderFileInfo == nullptr)
			return;

		auto& shaderBindingInfo = p_ShaderFileInfo->shaderBindingInfo;
		if (shaderBindingInfo.setLayoutInfos.empty())
			return;

		m_DescriptorSets.clear();
		m_PendingWrites.clear();
		m_BufferInfos.clear();
		m_ImageInfos.clear();
		// F42 audit fix: reserve by TOTAL ELEMENT count, not binding count — the
		// per-element write loops below push image.bindings.size() /
		// samplerDescriptors.size() / bindings.size() entries per binding. Reserving too
		// little lets the vector reallocate mid-write, dangling the &back() pointers
		// stored in pending writes (memory bug).
		{
			size_t bufferInfoCount = m_CBufferBindings.size();
			for (auto const& b : m_BufferBindings) bufferInfoCount += b.bindings.size();
			size_t imageInfoCount = 0;
			for (auto const& img : m_ImageBindings) imageInfoCount += img.bindings.size();
			for (auto const& smp : m_SamplerBindings) imageInfoCount += smp.samplerDescriptors.size();
			m_BufferInfos.reserve(bufferInfoCount);
			m_ImageInfos.reserve(imageInfoCount);
		}

		// 5.2: Allocate descriptor sets from cached layouts
		castl::vector<castl::pair<uint32_t, vk::DescriptorSetLayout>> setLayoutPairs;
		for (auto& setLayoutInfo : shaderBindingInfo.setLayoutInfos)
		{
			vk::DescriptorSetLayout layout = GetApp()->GetOrCreateDescriptorSetLayout(m_Generation, setLayoutInfo);
			if (!layout)
				throw std::runtime_error("Vulkan descriptor set layout unavailable for set " + std::to_string(setLayoutInfo.setIndex));
			setLayoutPairs.push_back({ setLayoutInfo.setIndex, layout });
		}

		if (setLayoutPairs.empty())
			return;

		// Sort by setIndex to ensure correct ordering for allocation
		castl::sort(setLayoutPairs.begin(), setLayoutPairs.end(),
			[](auto const& a, auto const& b) { return a.first < b.first; });

		if (!AllocateDescriptorSets(pool, setLayoutPairs))
			throw std::runtime_error("Failed to allocate Vulkan descriptor sets");

		// 5.3: Write CBuffer descriptors
		for (auto& cbuffer : m_CBufferBindings)
		{
			vk::Buffer buffer = resourceManager.GetBuffer(cbuffer.gpuBufferResourceId);
			if (!buffer)
				throw std::invalid_argument(std::string(cbuffer.bindingInfo.cbufferStructName.c_str()) + " missing uniform buffer");

			SetUniformBuffer(cbuffer.bindingInfo.spaceID, cbuffer.bindingInfo.bindingID, buffer, 0,
				cbuffer.source->GetCBufferSize(), cbuffer.offset);
		}

		// 5.4: Write Image descriptors
		for (auto& image : m_ImageBindings)
		{
			if (image.bindings.empty())
				continue;

			bool isUAV = (image.resourceUsages == EResourceUsage::eShaderUnorderedAccess);

			// F42: write EVERY array element — the layout declares descriptorCount =
			// bindings.size(); writing only bindings[0] would mismatch it.
			for (uint32_t elemIdx = 0; elemIdx < image.bindings.size(); ++elemIdx)
			{
				// D1: sampled descriptors honor the bound swizzle (IMGUI font SingleChannel(R) reads R on
				// .aaaa). Storage (UAV) descriptors MUST use identity components (VkComponentMapping must
				// be identity for storage image descriptors), so only the sampled path threads the view.
				vk::ImageView imageView = isUAV
					? resourceManager.GetTextureView(image.bindings[elemIdx].first)
					: resourceManager.GetTextureView(image.bindings[elemIdx].first, image.bindings[elemIdx].second);
				if (!imageView)
					throw std::invalid_argument(std::string(image.bindingInfo.imageBindingName.c_str()) + " missing Vulkan image view");

				// R4-5: the descriptor's imageLayout MUST match the image's ACTUAL layout
				// at sampling time (VUID-VkDescriptorImageInfo-imageLayout-00344). The
				// barrier/layout-tracking chain transitions sampled images to
				// SHADER_READ_ONLY_OPTIMAL everywhere (ComputeAccessToImageLayout,
				// transfer-pass, finalize pass) — so the descriptor uses the same layout
				// for all formats. Depth views are single-aspect (GetImageViewAspect /
				// graph-local GetImageAspectMask) per VUID-VkDescriptorImageInfo-imageView-01976.
				vk::ImageLayout layout = isUAV
					? vk::ImageLayout::eGeneral
					: vk::ImageLayout::eShaderReadOnlyOptimal;

				if (isUAV)
				{
					SetStorageImage(image.bindingInfo.spaceID, image.bindingInfo.bindingID, imageView, layout, image.offset + elemIdx);
				}
				else
				{
					SetSampledImage(image.bindingInfo.spaceID, image.bindingInfo.bindingID, imageView, layout, image.offset + elemIdx);
				}
			}
		}

		// 5.5: Write Buffer descriptors
		for (auto& buffer : m_BufferBindings)
		{
			if (buffer.bindings.empty())
				continue;

			// F42: write every array element (same descriptorCount consistency as images).
			for (uint32_t elemIdx = 0; elemIdx < buffer.bindings.size(); ++elemIdx)
			{
				vk::Buffer vkBuffer = resourceManager.GetBuffer(buffer.bindings[elemIdx]);
				if (!vkBuffer)
					throw std::invalid_argument(std::string(buffer.bindingInfo.bufferBindingName.c_str()) + " missing Vulkan storage buffer");

				SetStorageBuffer(buffer.bindingInfo.spaceID, buffer.bindingInfo.bindingID, vkBuffer, 0, VK_WHOLE_SIZE, buffer.offset + elemIdx);
			}
		}

		// 5.6: Write Sampler descriptors
		for (auto& sampler : m_SamplerBindings)
		{
			if (sampler.samplerDescriptors.empty())
				continue;

			// F42: write every array element (same descriptorCount consistency as images).
			for (uint32_t elemIdx = 0; elemIdx < sampler.samplerDescriptors.size(); ++elemIdx)
			{
				auto const& samplerDesc = sampler.samplerDescriptors[elemIdx];
				vk::Sampler vkSampler = GetApp()->GetSamplerManager().GetOrCreateSampler(samplerDesc);
				if (!vkSampler)
					throw std::invalid_argument(std::string(sampler.bindingInfo.samplerBindingName.c_str()) + " missing Vulkan sampler");
				SetSampler(sampler.bindingInfo.spaceID, sampler.bindingInfo.bindingID, vkSampler, sampler.offset + elemIdx);
			}
		}

		// 5.7: Submit all pending writes
		UpdateDescriptorSets();
	}

	void VulkanResourceBindingInstance::SetUniformBuffer(uint32_t set, uint32_t binding, vk::Buffer buffer, vk::DeviceSize offset, vk::DeviceSize range, uint32_t arrayElement)
	{
		auto it = m_DescriptorSets.find(set);
		CA_ASSERT_BREAK(it != m_DescriptorSets.end(), "DescriptorSet not allocated for set {}", set);

		m_BufferInfos.push_back({ buffer, offset, range });

		vk::WriteDescriptorSet write{};
		write.dstSet = it->second;
		write.dstBinding = binding;
		write.dstArrayElement = arrayElement;
		write.descriptorCount = 1;
		write.descriptorType = vk::DescriptorType::eUniformBuffer;
		GS_EVENT("uniform table=%llu binding=%u element=%u res=%llu offset=%llu size=%llu",
			gs_trace::id(static_cast<VkDescriptorSet>(write.dstSet)), unsigned(binding), unsigned(arrayElement),
			gs_trace::id(static_cast<VkBuffer>(buffer)), gs_trace::id(offset), gs_trace::id(range));
		write.pBufferInfo = &m_BufferInfos.back();
		m_PendingWrites.push_back(write);
	}

	void VulkanResourceBindingInstance::SetStorageBuffer(uint32_t set, uint32_t binding, vk::Buffer buffer, vk::DeviceSize offset, vk::DeviceSize range, uint32_t arrayElement)
	{
		auto it = m_DescriptorSets.find(set);
		CA_ASSERT_BREAK(it != m_DescriptorSets.end(), "DescriptorSet not allocated for set {}", set);

		m_BufferInfos.push_back({ buffer, offset, range });

		vk::WriteDescriptorSet write{};
		write.dstSet = it->second;
		write.dstBinding = binding;
		write.dstArrayElement = arrayElement;
		write.descriptorCount = 1;
		write.descriptorType = vk::DescriptorType::eStorageBuffer;
		GS_EVENT("storage table=%llu binding=%u element=%u res=%llu offset=%llu size=%llu",
			gs_trace::id(static_cast<VkDescriptorSet>(write.dstSet)), unsigned(binding), unsigned(arrayElement),
			gs_trace::id(static_cast<VkBuffer>(buffer)), gs_trace::id(offset), gs_trace::id(range));
		write.pBufferInfo = &m_BufferInfos.back();
		m_PendingWrites.push_back(write);
	}

	void VulkanResourceBindingInstance::SetSampledImage(uint32_t set, uint32_t binding, vk::ImageView imageView, vk::ImageLayout layout, uint32_t arrayElement)
	{
		auto it = m_DescriptorSets.find(set);
		CA_ASSERT_BREAK(it != m_DescriptorSets.end(), "DescriptorSet not allocated for set {}", set);

		m_ImageInfos.push_back({ {}, imageView, layout });

		vk::WriteDescriptorSet write{};
		write.dstSet = it->second;
		write.dstBinding = binding;
		write.dstArrayElement = arrayElement;
		write.descriptorCount = 1;
		write.descriptorType = vk::DescriptorType::eSampledImage;
		IV_EVENT("sampled_view table=%llu binding=%u element=%u view=%llu layout=%u",
			gs_trace::id(static_cast<VkDescriptorSet>(write.dstSet)), unsigned(binding), unsigned(arrayElement),
			gs_trace::id(static_cast<VkImageView>(imageView)), unsigned(layout));
		write.pImageInfo = &m_ImageInfos.back();
		m_PendingWrites.push_back(write);
	}

	void VulkanResourceBindingInstance::SetStorageImage(uint32_t set, uint32_t binding, vk::ImageView imageView, vk::ImageLayout layout, uint32_t arrayElement)
	{
		auto it = m_DescriptorSets.find(set);
		CA_ASSERT_BREAK(it != m_DescriptorSets.end(), "DescriptorSet not allocated for set {}", set);

		m_ImageInfos.push_back({ {}, imageView, layout });

		vk::WriteDescriptorSet write{};
		write.dstSet = it->second;
		write.dstBinding = binding;
		write.dstArrayElement = arrayElement;
		write.descriptorCount = 1;
		write.descriptorType = vk::DescriptorType::eStorageImage;
		write.pImageInfo = &m_ImageInfos.back();
		m_PendingWrites.push_back(write);
	}

	void VulkanResourceBindingInstance::SetSampler(uint32_t set, uint32_t binding, vk::Sampler sampler, uint32_t arrayElement)
	{
		auto it = m_DescriptorSets.find(set);
		CA_ASSERT_BREAK(it != m_DescriptorSets.end(), "DescriptorSet not allocated for set {}", set);

		m_ImageInfos.push_back({ sampler, {}, {} });

		vk::WriteDescriptorSet write{};
		write.dstSet = it->second;
		write.dstBinding = binding;
		write.dstArrayElement = arrayElement;
		write.descriptorCount = 1;
		write.descriptorType = vk::DescriptorType::eSampler;
		write.pImageInfo = &m_ImageInfos.back();
		m_PendingWrites.push_back(write);
	}

	castl::vector<castl::pair<uint32_t, vk::DescriptorSet>> VulkanResourceBindingInstance::GetDescriptorSetsSorted() const
	{
		castl::vector<castl::pair<uint32_t, vk::DescriptorSet>> result;
		result.reserve(m_DescriptorSets.size());
		for (auto& [setIndex, set] : m_DescriptorSets)
		{
			if (set)
			{
				result.push_back({ setIndex, set });
			}
		}
		castl::sort(result.begin(), result.end(),
			[](auto const& a, auto const& b) { return a.first < b.first; });
		return result;
	}

	vk::DescriptorSet VulkanResourceBindingInstance::GetDescriptorSet(uint32_t set) const
	{
		auto it = m_DescriptorSets.find(set);
		if (it != m_DescriptorSets.end())
		{
			return it->second;
		}
		return nullptr;
	}

	bool VulkanResourceBindingInstance::AllocateDescriptorSets(vk::DescriptorPool pool, castl::vector<castl::pair<uint32_t, vk::DescriptorSetLayout>> const& setLayoutPairs)
	{
		if (setLayoutPairs.empty())
			return true;

		auto device = GetDevice();

		castl::vector<vk::DescriptorSetLayout> layouts;
		layouts.reserve(setLayoutPairs.size());
		for (auto const& pair : setLayoutPairs)
		{
			layouts.push_back(pair.second);
		}

		vk::DescriptorSetAllocateInfo allocInfo{};
		allocInfo.descriptorPool = pool;
		allocInfo.descriptorSetCount = static_cast<uint32_t>(layouts.size());
		allocInfo.pSetLayouts = layouts.data();

		try
		{
			auto sets = device.allocateDescriptorSets(allocInfo);
			for (uint32_t i = 0; i < sets.size(); ++i)
			{
				m_DescriptorSets[setLayoutPairs[i].first] = sets[i];
				IV_EVENT("descriptor_alloc table=%llu slot=%u pool=%llu", gs_trace::id(static_cast<VkDescriptorSet>(sets[i])),
					unsigned(setLayoutPairs[i].first), gs_trace::id(static_cast<VkDescriptorPool>(pool)));
#ifndef NDEBUG
				std::string dsName = "DescSet:set" + std::to_string(setLayoutPairs[i].first);
				SetVKObjectDebugName(device, sets[i], dsName.c_str());
#endif
			}
			return true;
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("VulkanResourceBindingInstance: Failed to allocate descriptor sets: {}", e.what());
			return false;
		}
	}

	void VulkanResourceBindingInstance::UpdateDescriptorSets()
	{
		if (m_PendingWrites.empty())
			return;

		GetDevice().updateDescriptorSets(m_PendingWrites, {});
#ifdef CA_SHADER_LIFETIME_PROBES
		if (transient_interval_trace::enabled())
		{
			for (auto const& write : m_PendingWrites)
			{
				for (uint32_t i = 0; i < write.descriptorCount; ++i)
				{
					auto const* buffer = write.pBufferInfo ? &write.pBufferInfo[i] : nullptr;
					auto const* image = write.pImageInfo ? &write.pImageInfo[i] : nullptr;
					IV_EVENT("descriptor_update table=%llu binding=%u element=%u type=%u res=%llu offset=%llu size=%llu view=%llu layout=%u sampler=%llu",
						gs_trace::id(static_cast<VkDescriptorSet>(write.dstSet)), write.dstBinding, write.dstArrayElement + i,
						unsigned(write.descriptorType), buffer ? gs_trace::id(static_cast<VkBuffer>(buffer->buffer)) : 0ull,
						buffer ? gs_trace::id(buffer->offset) : 0ull, buffer ? gs_trace::id(buffer->range) : 0ull,
						image ? gs_trace::id(static_cast<VkImageView>(image->imageView)) : 0ull,
						image ? unsigned(image->imageLayout) : 0u, image ? gs_trace::id(static_cast<VkSampler>(image->sampler)) : 0ull);
				}
			}
		}
#endif
		m_PendingWrites.clear();
		m_BufferInfos.clear();
		m_ImageInfos.clear();
	}
}
