#include <ShaderBuild.h>
#include <ShaderLibraryArtifact.h>
#include <ShaderSpirv.h>
#include <ShaderLibrary/ShaderImporter_Vulkan.h>
#include <ShaderLibrary/VulkanBindingType.h>
#include <algorithm>
#include <set>
#include <CAResource/ResourceManagingSystem.h>
#include <CAResource/SingleResourceProductions.h>
#include <CASTL/CAUnorderedSet.h>
#include <CASTL/CADeque.h>
#include <iostream>   // 旧头删掉之后要自己带：本文件用了 `castl::cout`
#include <DebugUtils.h>

namespace graphics_backend
{
	// Task 3.1 [P]: Implement IterateHierarchyElements helper (reference D3D12)
	void IterateHierarchyElements(
		ShaderCompilerSlang::ShaderReflectionData const* reflectionData,
		castl::function<void(VulkanHierarchyElement const&)> hierarchyElementCallback)
	{
		using namespace ShaderCompilerSlang;
		auto& bindingInfo = reflectionData->m_BindingInfo;
		auto& rootHierarchy = bindingInfo.m_BindingDataHierarchies[bindingInfo.m_RootHierarchyID];

		castl::deque<VulkanHierarchyElement> hierarchies;
		hierarchies.push_back(VulkanHierarchyElement{ &rootHierarchy, (uint32_t)bindingInfo.m_RootHierarchyID, 0 });

		while (!hierarchies.empty())
		{
			VulkanHierarchyElement bounds = hierarchies.front();
			hierarchyElementCallback(bounds);
			hierarchies.pop_front();

			CA_ASSERT_BREAK(bounds.pHierarchy != nullptr, "Hierarchy Should Never Be Null");
			{
				auto& itrHierarchy = *bounds.pHierarchy;
				uint32_t offset = bounds.offset;
				for (auto subHierarchyID : itrHierarchy.m_SubBindingHierarchies)
				{
					auto& subHierarchy = bindingInfo.m_BindingDataHierarchies[subHierarchyID];

					for (uint32_t id = 0; id < subHierarchy.m_ElementCount; ++id)
					{
						uint32_t resolvedOffset = id + offset * subHierarchy.m_ElementCount;
						hierarchies.push_back(VulkanHierarchyElement{ &subHierarchy, (uint32_t)subHierarchyID, resolvedOffset });
					}
				}
			}
		}
	}

	// Task 3.2-3.8: ConstructShaderDescriptorInfo implementation (reference D3D12 ConstructShaderDescriptorInfo)
	VulkanShaderResourceBindingInfo ConstructShaderDescriptorInfo(
		const char* pathName,
		ShaderCompilerSlang::ShaderReflectionData const& shaderReflectionData)
	{
		using namespace ShaderCompilerSlang;

		VulkanShaderResourceBindingInfo resourceBindingInfo;
		resourceBindingInfo.totalDescriptorCount = 0;
		resourceBindingInfo.samplerDescriptorCount = 0;

		auto& bindingInfo = shaderReflectionData.m_BindingInfo;
		auto& hierarchies = bindingInfo.m_BindingDataHierarchies;

		// Map to track bindings per set index for building DescriptorSetLayoutInfo
		castl::unordered_map<uint32_t, castl::vector<VulkanDescriptorBinding>> setBindings;

		// Main hierarchy traversal following D3D12 pattern
		{
			castl::deque<int32_t> hierarchyIDs;
			hierarchyIDs.push_back(bindingInfo.m_RootHierarchyID);
			resourceBindingInfo.structBindingInfos.reserve(hierarchies.size());

			{
				auto& rootHierarchy = hierarchies[bindingInfo.m_RootHierarchyID];
				resourceBindingInfo.EmplaceStruct(rootHierarchy.m_Name, 1);
			}

			size_t counter = 0;
			while (counter != hierarchyIDs.size())
			{
				uint32_t hierarchyID = hierarchyIDs[counter];
				auto& processingHierarchy = hierarchies[hierarchyID];
				auto& currentStructBindingInfo = resourceBindingInfo.structBindingInfos[counter];
				CA_ASSERT_BREAK(processingHierarchy.m_Name == currentStructBindingInfo.structBindingName, "Struct Binding Name Incompatible");
				auto& structName = processingHierarchy.m_Name;

				// Add child hierarchies
				currentStructBindingInfo.InitSubStructs(
					(uint32_t)resourceBindingInfo.structBindingInfos.size(),
					(uint32_t)processingHierarchy.m_SubBindingHierarchies.size());

				for (auto& subHierarchyID : processingHierarchy.m_SubBindingHierarchies)
				{
					auto& subHierarchy = hierarchies[subHierarchyID];
					hierarchyIDs.push_back(subHierarchyID);
					resourceBindingInfo.EmplaceStruct(subHierarchy.m_Name
						, subHierarchy.m_ElementCount * currentStructBindingInfo.elementCount);
				}

				uint32_t currentStructElementCount = currentStructBindingInfo.elementCount;

				// Collect Uniform Buffer (cbuffer) bindings
				if (processingHierarchy.m_SelfUniformBufferID != -1)
				{
					CA_ASSERT_BREAK(processingHierarchy.m_SelfUniformSpaceID != -1
						, "invalid uniform space id: {}"
						, processingHierarchy.m_SelfUniformSpaceID);

					VulkanCBufferBindingInfo cbufferInfo{};
					cbufferInfo.elementCount = currentStructElementCount;
					cbufferInfo.spaceID = processingHierarchy.m_SelfUniformSpaceID;
					cbufferInfo.bindingID = processingHierarchy.m_SelfUniformBufferID;
					cbufferInfo.usageMask = processingHierarchy.m_SelfUniformUsage;
					cbufferInfo.cbufferStructName = structName;
					currentStructBindingInfo.cbufferRefs.push_back((uint32_t)resourceBindingInfo.cbufferInfos.size());
					resourceBindingInfo.cbufferInfos.push_back(cbufferInfo);

					CA_LOG("cbuffer info[{}], bindingID[{}], spaceID[{}], elementCount[{}]",
						processingHierarchy.m_Name.Get()
						, processingHierarchy.m_SelfUniformBufferID
						, processingHierarchy.m_SelfUniformSpaceID
						, currentStructElementCount);

					// Build DescriptorSetLayoutBinding for cbuffer
					VulkanDescriptorBinding layoutBinding{};
					layoutBinding.binding = cbufferInfo.bindingID;
					layoutBinding.descriptorType = static_cast<uint32_t>(vk::DescriptorType::eUniformBuffer);
					layoutBinding.descriptorCount = cbufferInfo.elementCount;
					layoutBinding.stageFlags = static_cast<uint32_t>(vk::ShaderStageFlagBits::eAllGraphics | vk::ShaderStageFlagBits::eCompute);
					setBindings[cbufferInfo.spaceID].push_back(layoutBinding);

					resourceBindingInfo.totalDescriptorCount += cbufferInfo.elementCount;
				}

				// Collect Resources (image, buffer, sampler)
				if (!processingHierarchy.m_Bindings.empty())
				{
					for (auto& binding : processingHierarchy.m_Bindings)
					{
						auto bindingID = binding.m_BindingID;
						auto bindingSpace = binding.m_BindingSpace;
						uint32_t elementCount = currentStructElementCount * binding.m_ElementCount;

						switch (binding.m_ResourceType)
						{
						// Task 3.4: Image binding extraction
						case EShaderResourceType::eTexture:
						case EShaderResourceType::eRWTexture:
						{
							CA_LOG("image info[{}], bindingID[{}], spaceID[{}], elementCount[{}]",
								binding.m_Name.Get(), bindingID, bindingSpace, elementCount);

							VulkanImageBindingInfo imageInfo{};
							imageInfo.accessType = binding.m_Access;
							imageInfo.resourceType = binding.m_ResourceType;
							imageInfo.spaceID = bindingSpace;
							imageInfo.bindingID = bindingID;
							imageInfo.usageMask = binding.m_Usage;
							imageInfo.imageBindingName = binding.m_Name;
							imageInfo.elementCount = elementCount;
							currentStructBindingInfo.imageRefs.push_back((uint32_t)resourceBindingInfo.imageInfos.size());
							resourceBindingInfo.imageInfos.push_back(imageInfo);

							// Build DescriptorSetLayoutBinding for image
							VulkanDescriptorBinding layoutBinding{};
							layoutBinding.binding = bindingID;
							layoutBinding.descriptorType = static_cast<uint32_t>((binding.m_ResourceType == EShaderResourceType::eRWTexture)
								? vk::DescriptorType::eStorageImage
								: vk::DescriptorType::eSampledImage);
							layoutBinding.descriptorCount = elementCount;
							layoutBinding.stageFlags = static_cast<uint32_t>(vk::ShaderStageFlagBits::eAllGraphics | vk::ShaderStageFlagBits::eCompute);
							setBindings[bindingSpace].push_back(layoutBinding);

							resourceBindingInfo.totalDescriptorCount += elementCount;
							break;
						}
						// Task 3.5: Buffer binding extraction
						case EShaderResourceType::eStructuredBuffer:
						case EShaderResourceType::eRWStructuredBuffer:
						{
							CA_LOG("buffer info[{}], bindingID[{}], spaceID[{}], elementCount[{}]",
								binding.m_Name.Get(), bindingID, bindingSpace, elementCount);

							VulkanBufferBindingInfo bufferInfo{};
							bufferInfo.accessType = binding.m_Access;
							bufferInfo.resourceType = binding.m_ResourceType;
							bufferInfo.spaceID = bindingSpace;
							bufferInfo.bindingID = bindingID;
							bufferInfo.usageMask = binding.m_Usage;
							bufferInfo.bufferBindingName = binding.m_Name;
							bufferInfo.elementCount = elementCount;
							currentStructBindingInfo.bufferRefs.push_back((uint32_t)resourceBindingInfo.bufferInfos.size());
							resourceBindingInfo.bufferInfos.push_back(bufferInfo);

							// Build DescriptorSetLayoutBinding for buffer
							VulkanDescriptorBinding layoutBinding{};
							layoutBinding.binding = bindingID;
							layoutBinding.descriptorType = static_cast<uint32_t>(vk::DescriptorType::eStorageBuffer);
							layoutBinding.descriptorCount = elementCount;
							layoutBinding.stageFlags = static_cast<uint32_t>(vk::ShaderStageFlagBits::eAllGraphics | vk::ShaderStageFlagBits::eCompute);
							setBindings[bindingSpace].push_back(layoutBinding);

							resourceBindingInfo.totalDescriptorCount += elementCount;
							break;
						}
						// Task 3.6: Sampler binding extraction
						case EShaderResourceType::eSampler:
						{
							CA_LOG("sampler info[{}], bindingID[{}], spaceID[{}], elementCount[{}]",
								binding.m_Name.Get(), bindingID, bindingSpace, elementCount);

							VulkanSamplerBindingInfo samplerInfo{};
							samplerInfo.spaceID = bindingSpace;
							samplerInfo.bindingID = bindingID;
							samplerInfo.usageMask = binding.m_Usage;
							samplerInfo.samplerBindingName = binding.m_Name;
							samplerInfo.elementCount = elementCount;
							currentStructBindingInfo.samplerRefs.push_back((uint32_t)resourceBindingInfo.samplerInfos.size());
							resourceBindingInfo.samplerInfos.push_back(samplerInfo);

							// Build DescriptorSetLayoutBinding for sampler
							VulkanDescriptorBinding layoutBinding{};
							layoutBinding.binding = bindingID;
							layoutBinding.descriptorType = static_cast<uint32_t>(vk::DescriptorType::eSampler);
							layoutBinding.descriptorCount = elementCount;
							layoutBinding.stageFlags = static_cast<uint32_t>(vk::ShaderStageFlagBits::eAllGraphics | vk::ShaderStageFlagBits::eCompute);
							setBindings[bindingSpace].push_back(layoutBinding);

							resourceBindingInfo.samplerDescriptorCount += elementCount;
							break;
						}
						case EShaderResourceType::eCBuffer:
							// Already handled via m_SelfUniformBufferID
							break;
						}
					}
				}

				++counter;
			}
		}

		// Build VulkanDescriptorSetLayoutInfo per set index
		// Task 4.14 [P]: No longer store createInfo - use GetCreateInfo() on demand
		for (auto& [setIndex, bindings] : setBindings)
		{
			VulkanDescriptorSetLayoutInfo setLayoutInfo{};
			setLayoutInfo.setIndex = setIndex;
			setLayoutInfo.bindings = castl::move(bindings);
			// createInfo is rebuilt on demand via GetCreateInfo() to avoid dangling pointer
			resourceBindingInfo.setLayoutInfos.push_back(castl::move(setLayoutInfo));
		}

		// Summary logging
		CA_LOG("ConstructShaderDescriptorInfo[{}]: totalDescriptors={}, samplerDescriptors={}, sets={}, cbuffers={}, images={}, buffers={}, samplers={}, structs={}",
			pathName,
			resourceBindingInfo.totalDescriptorCount,
			resourceBindingInfo.samplerDescriptorCount,
			resourceBindingInfo.setLayoutInfos.size(),
			resourceBindingInfo.cbufferInfos.size(),
			resourceBindingInfo.imageInfos.size(),
			resourceBindingInfo.bufferInfos.size(),
			resourceBindingInfo.samplerInfos.size(),
			resourceBindingInfo.structBindingInfos.size());

		return resourceBindingInfo;
	}

	// The file retains the original reflection (including the hierarchy used
	// for shader object creation). Only the physical set layouts are needed
	// here. The graph resolves the corresponding values from the same ranges.
	static VulkanShaderResourceBindingInfo ConstructShaderDescriptorInfo(ShaderBindingPlan const& plan)
	{
		VulkanShaderResourceBindingInfo result{};
		for (auto const& range : plan)
		{
			auto& total = range.kind == ShaderBindingKind::Sampler
				? result.samplerDescriptorCount : result.totalDescriptorCount;
			if (!range.count || range.count > UINT32_MAX - total)
				throw std::invalid_argument(range.path + " invalid Vulkan descriptor count");
			total += range.count;

			auto& sets = result.setLayoutInfos;
			auto set = std::find_if(sets.begin(), sets.end(),
				[&](auto const& s) { return s.setIndex == range.space; });
			if (set == sets.end())
			{
				sets.push_back({range.space, {}});
				set = std::prev(sets.end());
			}
			for (auto const& binding : set->bindings)
				if (binding.binding == range.slot)
					throw std::invalid_argument(range.path + " duplicate Vulkan binding in set");
			set->bindings.push_back({range.slot, static_cast<uint32_t>(VulkanBindingType(range)), range.count,
				static_cast<uint32_t>(vk::ShaderStageFlagBits::eAllGraphics | vk::ShaderStageFlagBits::eCompute)});
		}
		return result;
	}

	// Older v3 files already contain target layouts, but their cached
	// descriptor tables were derived from legacy reflection.
	void VulkanShaderFileInfo::ValidateDescriptorCopies() const
	{
		ValidateShaderDescriptorCopies(reflectionData.m_BindingInfo, shaderBindingInfo.cbufferInfos,
			shaderBindingInfo.imageInfos, shaderBindingInfo.bufferInfos, shaderBindingInfo.samplerInfos);
	}

	void ShaderLibrary::PrepareBindings(ShaderCompilerSlang::target_layout::Modules const& layouts)
	{
		for (auto const& [name, layout] : layouts)
		{
			auto& file = m_ShaderFiles.at(std::filesystem::path(name).replace_extension());
			VisitShaderEntryUsage(file.reflectionData.m_BindingInfo, [&](auto const& path, ShaderBindingKind kind, auto const& usage) {
				CA_LOG("Shader hierarchy {} {} kind={} {} stages={} sync={}", name, path, uint32_t(kind), usage.Describe(),
					static_cast<uint32_t>(file.GetShaderStageUsage(usage)),
					static_cast<uint32_t>(file.GetSynchronizationStages(usage)));
			});
			auto describe = [&](auto const& path, ShaderCompilerSlang::ShaderEntryUsage const& usage) {
				CA_LOG("Shader binding {} {} {} stages={} sync={}", name, path, usage.Describe(),
					static_cast<uint32_t>(file.GetShaderStageUsage(usage)),
					static_cast<uint32_t>(file.GetSynchronizationStages(usage)));
			};
			if (UsesShaderBindings(layout))
			{
				auto plan = DescribeShaderBindings(layout);
				file.shaderBindingInfo = ConstructShaderDescriptorInfo(plan);
				auto const& ranges = file.reflectionData.m_BindingInfo.m_NativeUsage.ranges;
				for (size_t i = 0; i < plan.size(); ++i) describe(plan[i].path, ranges.at(i));
				continue;
			}
			auto const& bindings = file.shaderBindingInfo;
			for (auto const& item : bindings.cbufferInfos) describe(item.cbufferStructName, item.usageMask);
			for (auto const& item : bindings.imageInfos) describe(item.imageBindingName, item.usageMask);
			for (auto const& item : bindings.bufferInfos) describe(item.bufferBindingName, item.usageMask);
			for (auto const& item : bindings.samplerInfos) describe(item.samplerBindingName, item.usageMask);
		}
	}

	// SetCompiler method following D3D12ShaderResourceImporter pattern
	void ShaderImporter_Vulkan::SetCompiler(ShaderCompilerSlang::IShaderCompilerManager* compiler)
	{
		m_ShaderCompilerManager = compiler;
		CA_LOG("ShaderImporter_Vulkan: Shader compiler manager set");
	}

	namespace
	{
		struct PublishedLibrary final : ShaderLibrary, resource_management::IPublishedResource {};
		constexpr auto target = shader_build::Target::eSpirV;
		constexpr auto filename = "VulkanShaderLibrary.shLib";

		std::unique_ptr<PublishedLibrary> AssembleLibrary(shader_build::Library const& input,
			std::filesystem::path const& path)
		{
			shader_build::Validate(input, target);
			auto shaderLibrary = std::make_unique<PublishedLibrary>();
			shader_library_detail::LayoutMerge namedLayouts, rootLayouts;
			shader_library_detail::Declarations declarations;
			ShaderCompilerSlang::target_layout::Modules descriptions;
			for (auto const& module : input.modules)
			{
				auto const& sourceName = module.name;
				auto shaderpath = std::filesystem::path(sourceName);
				shaderpath.replace_extension();
				cacore::PathHash shaderPathHash = shaderpath;
				auto const& result = module.artifact.result;
				auto const& description = module.artifact.layout;
				declarations.Check(sourceName, description, result.m_ReflectionData.m_ShaderStructs);
				const bool inserted = descriptions.emplace(sourceName, description).second;
				if (!inserted) throw std::runtime_error("Duplicate shader module: " + sourceName);
				for (const auto& [name, shaderStruct] : result.m_ReflectionData.m_ShaderStructs)
				{
					if (name == CANAME("__Root"))
					{
						if (rootLayouts.Add(shaderLibrary->m_ShaderRootStructs, shaderPathHash, shaderStruct, sourceName))
							castl::cout << "Root Struct For " << shaderpath.generic_string() << castl::endl;
					}
					else if (namedLayouts.Add(shaderLibrary->m_ShaderStructs, name, shaderStruct, sourceName, true))
						castl::cout << "Add Shader Struct: " << name.Get() << castl::endl;
				}

				auto& shaderInfo = shaderLibrary->m_ShaderFiles[shaderPathHash];
				shaderInfo.path = shaderPathHash;
				shaderInfo.entryPointToShaderProgram.clear();
				shaderInfo.reflectionData = result.m_ReflectionData;

				shaderInfo.shaderBindingInfo = ConstructShaderDescriptorInfo(sourceName.c_str(), shaderInfo.reflectionData);

				auto const& layout = descriptions.at(sourceName);
				if (result.programs.size() != layout.entries.size())
					throw std::runtime_error(sourceName + ": SPIR-V entry count mismatch");
				std::set<std::pair<ECompileShaderType, std::string>> seen;
				for (auto const& program : result.programs)
				{
					try
					{
						if (!seen.emplace(program.shaderType, program.entryPointName.c_str()).second)
							throw std::runtime_error("Duplicate SPIR-V entry");
						shader_spirv::ValidateProgram({program.data.data(), program.data.size()},
							program.entryPointName.c_str(), program.shaderType, layout);
					}
					catch (std::exception const& error)
					{
						throw std::runtime_error(sourceName + ": SPIR-V entry " +
							program.entryPointName.c_str() + ": " + error.what());
					}
					auto shaHash = cahash::getHash<cahash::sha256_hash>(
						program.data.data(),
						program.data.size());

					auto found = shaderLibrary->m_ShaderPrograms.find(shaHash);
					if (found == shaderLibrary->m_ShaderPrograms.end())
					{
						VulkanShaderCode shaderCode;
						shaderCode.shaderType = program.shaderType;

						// Validation rejects partial words. Publish exactly the checked bytes.
						shaderCode.spirvCode.resize(program.data.size() / sizeof(uint32_t));
						memcpy(shaderCode.spirvCode.data(), program.data.data(), program.data.size());

						found = shaderLibrary->m_ShaderPrograms.insert(
							castl::make_pair(shaHash, castl::move(shaderCode))).first;
					}

					cacore::NameHash entryPointName = program.entryPointName;
					VulkanShaderFileInfo::ProgramInfo programInfo{};
					programInfo.entryPointName = entryPointName;
					programInfo.programHash = shaHash;
					programInfo.shaderType = program.shaderType;
					shaderInfo.entryPointToShaderProgram.push_back(programInfo);
				}
			}
			ShaderLibraryArtifact<ShaderLibrary>::Publish(*shaderLibrary, path, "vulkan", descriptions);
			return shaderLibrary;
		}
	}

	resource_management::ResourceImporterProductions* ShaderImporter_Vulkan::Produce()
	{
		m_LastError.clear();
		try
		{
			if (!m_ShaderCompilerManager) throw std::runtime_error("No shader compiler");
			shader_build::Request request{GetScanSourceDirectory(), {target}};
			auto batch = shader_build::Compile(*m_ShaderCompilerManager, request);
			if (batch.front().modules.empty()) return new resource_management::SingleResourceProductions("", nullptr);
			std::unique_ptr<PublishedLibrary> library;
			auto file = std::filesystem::path(GetScanDestDirectory()) / filename;
			shader_build::Publish({{batch.front(), file, [&](auto const& input, auto const& path) {
				library = AssembleLibrary(input, path);
			}}});
			return new resource_management::SingleResourceProductions(filename, library.release());
		}
		catch (std::exception const& error)
		{
			m_LastError = GetScanSourceDirectory() + ": " + error.what();
			CA_LOG_ERR("Shader import failed: {}", m_LastError);
			return new resource_management::SingleResourceProductions("", nullptr);
		}
	}
}

extern "C" __declspec(dllexport) shader_build::Assemble GetShaderLibraryAssembler()
{
	return [](shader_build::Library const& input, shader_build::Path const& path) {
		graphics_backend::AssembleLibrary(input, path);
	};
}

extern "C" __declspec(dllexport) bool CompileShaderLibrary(ShaderCompilerSlang::IShaderCompilerManager* compiler,
	char const* source, char const* destination)
{
	graphics_backend::ShaderImporter_Vulkan importer;
	importer.SetCompiler(compiler);
	importer.SetScanDirectories(source, destination);
	std::unique_ptr<resource_management::ResourceImporterProductions> output(importer.Produce());
	if (!output->HasNext()) return false;
	std::unique_ptr<resource_management::IResource> library(output->NextResource());
	return true;
}
