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
	void ShaderLibrary::PrepareBindings(ShaderCompilerSlang::target_layout::Modules const& layouts)
	{
		for (auto const& [name, layout] : layouts)
		{
			if (!UsesShaderBindings(layout)) continue;
			auto& file = m_ShaderFiles.at(std::filesystem::path(name).replace_extension());
			file.shaderBindingInfo = ConstructShaderDescriptorInfo(DescribeShaderBindings(layout));
		}
	}

	// SetCompiler method following D3D12ShaderResourceImporter pattern
	void ShaderImporter_Vulkan::SetCompiler(ShaderCompilerSlang::IShaderCompilerManager* compiler)
	{
		m_ShaderCompilerManager = compiler;
		CA_LOG("ShaderImporter_Vulkan: Shader compiler manager set");
	}

	// Test method for debugging (following D3D12 pattern)
	void ShaderImporter_Vulkan::Test()
	{
		castl::string sourcePath = "E:/Projects/CascadedEngine/CAResources/Shaders";
		castl::string filePath = "E:/Projects/CascadedEngine/CAResources/Shaders/TestBindingShader.slang";
		auto pCompiler = m_ShaderCompilerManager->AquireShaderCompilerShared();
		pCompiler->BeginCompileTask();
		pCompiler->AddInlcudePath(sourcePath.c_str());
		pCompiler->AddSourceFile(filePath.c_str());
		pCompiler->EnableDebugInfo();
		pCompiler->SetTarget(ShaderCompilerSlang::EShaderTargetType::eSpirV);
		pCompiler->Compile();

		if (pCompiler->HasError())
		{
			CA_LOG_ERR("Shader compile failed");
		}
		else
		{
			auto compileResults = pCompiler->GetResults();
			for (auto& result : compileResults)
			{
				ConstructShaderDescriptorInfo(filePath.c_str(), result.m_ReflectionData);
			}
		}
		pCompiler->EndCompileTask();
	}

	// 目录级导入（v3 拉取式）：扫源 → 编译 → 一条产出（VulkanShaderLibrary.shLib）。
	// 只产对象、不注册：管线负责包 shared_ptr / 替换 / SerializeAll。
	resource_management::ResourceImporterProductions* ShaderImporter_Vulkan::Produce()
	{
		m_LastError.clear();
		try
		{
			// NOTE: ShaderLibrary internal maps (m_ShaderPrograms, m_ShaderFiles, etc.) are NOT thread-safe.
			// Produce MUST only be called during single-threaded initialization (before rendering begins).
			// Any future hot-reload or background-compilation feature must add synchronization.

			// 源根来自本次导入配置。
			cafs::path effectiveSourcePath(GetScanSourceDirectory(), cafs::path::format::generic_format);

			// 新建库：导入器只产对象，注册交给管线（不再走资源系统的旧建库模板 —— 那会把旧库静默留下）。
			struct PublishedLibrary final : ShaderLibrary, resource_management::IPublishedResource {};
			auto shaderLibrary = std::make_unique<PublishedLibrary>();
			// 每次导入都从干净的库开始（新对象本来就是空的；保留显式清理，语义与旧行为一致）。
			shaderLibrary->m_ShaderPrograms.clear();
			shaderLibrary->m_ShaderFiles.clear();
			shaderLibrary->m_ShaderStructs.clear();
			shaderLibrary->m_ShaderRootStructs.clear();
			shader_library_detail::LayoutMerge namedLayouts, rootLayouts;
			shader_library_detail::Declarations declarations;
			ShaderCompilerSlang::target_layout::Modules descriptions;

			// Task 4.4: Directory traversal using recursive_directory_iterator
			bool foundSource = false;
			for (auto& p : cafs::recursive_directory_iterator(effectiveSourcePath))
			{
				if (p.is_regular_file())
				{
					auto postfix = p.path().extension();
					if (postfix == ".slang")
					{
						foundSource = true;
						auto relative_path = cafs::relative(p.path(), effectiveSourcePath);
						auto shaderpath = relative_path;
						shaderpath.replace_extension("");

						auto pCompiler = m_ShaderCompilerManager->AquireShaderCompilerShared();
						pCompiler->BeginCompileTask();
						pCompiler->AddInlcudePath(effectiveSourcePath.generic_string().c_str());
						pCompiler->AddSourceFile(p.path().generic_string().c_str());
						pCompiler->EnableDebugInfo();

						// Task 4.5: Set compile target to SPIR-V (not eDXIL like D3D12)
						pCompiler->SetTarget(ShaderCompilerSlang::EShaderTargetType::eSpirV);

						pCompiler->Compile();

						if (pCompiler->HasError())
						{
							auto error = p.path().string() + ": " + pCompiler->GetDiagnostics();
							pCompiler->EndCompileTask();
							throw std::runtime_error(error);
						}
						else
						{
							// Task 4.7: PathHash for shader file lookup
							cacore::PathHash shaderPathHash = shaderpath;
							auto compileResults = pCompiler->GetResults();
							auto description = pCompiler->GetTargetLayout(ShaderCompilerSlang::EShaderTargetType::eSpirV);
							pCompiler->EndCompileTask();

							for (auto& result : compileResults)
							{
								// Task 4.5: Only process SPIR-V results
								if (result.targetType == ShaderCompilerSlang::EShaderTargetType::eSpirV)
								{
									const auto sourceName = relative_path.generic_string();
									declarations.Check(sourceName, description, result.m_ReflectionData.m_ShaderStructs);
									const bool inserted = descriptions.emplace(sourceName, std::move(description)).second;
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

									// Task 4.7: Populate m_ShaderFiles[pathHash]
									auto& shaderInfo = shaderLibrary->m_ShaderFiles[shaderPathHash];
									shaderInfo.path = shaderPathHash;
									shaderInfo.entryPointToShaderProgram.clear();
									shaderInfo.reflectionData = result.m_ReflectionData;

									// Task 4.10: Call ConstructShaderDescriptorInfo to generate bindingInfo
									shaderInfo.shaderBindingInfo = ConstructShaderDescriptorInfo(sourceName.c_str(), shaderInfo.reflectionData);

									// Task 4.8: Populate m_ShaderPrograms[shaHash]
									auto const& layout = descriptions.at(sourceName);
									if (result.programs.size() != layout.entries.size())
										throw std::runtime_error(sourceName + ": SPIR-V entry count mismatch");
									std::set<std::pair<ECompileShaderType, std::string>> seen;
									for (auto& program : result.programs)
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
											// Task 4.8: Create VulkanShaderCode with spirvCode and shaderType
											VulkanShaderCode shaderCode;
											shaderCode.shaderType = program.shaderType;

											// Validation rejects partial words. Publish exactly the checked bytes.
											shaderCode.spirvCode.resize(program.data.size() / sizeof(uint32_t));
											memcpy(shaderCode.spirvCode.data(), program.data.data(), program.data.size());

											found = shaderLibrary->m_ShaderPrograms.insert(
												castl::make_pair(shaHash, castl::move(shaderCode))).first;
										}

										// Task 4.7: Add entry point mapping
										cacore::NameHash entryPointName = program.entryPointName;
										VulkanShaderFileInfo::ProgramInfo programInfo{};
										programInfo.entryPointName = entryPointName;
										programInfo.programHash = shaHash;
										programInfo.shaderType = program.shaderType;
										shaderInfo.entryPointToShaderProgram.push_back(programInfo);
									}
								}
							}
						}
					}
				}
			}

			CA_LOG("ShaderImporter_Vulkan: Import complete. Files={}, Programs={}, Structs={}, RootStructs={}",
				shaderLibrary->m_ShaderFiles.size(),
				shaderLibrary->m_ShaderPrograms.size(),
				shaderLibrary->m_ShaderStructs.size(),
				shaderLibrary->m_ShaderRootStructs.size());

			// 单条产出：注册键 / 落盘路径与旧行为逐字相同（消费者按同一个键取库）。
			if (!foundSource) return new resource_management::SingleResourceProductions("", nullptr);
			if (shaderLibrary->m_ShaderFiles.empty())
				throw std::runtime_error("No shader modules in " + GetScanSourceDirectory());
			const auto path = std::filesystem::path(GetScanDestDirectory()) / "VulkanShaderLibrary.shLib";
			ShaderLibraryArtifact<ShaderLibrary>::Publish(*shaderLibrary, path, "vulkan", descriptions);
			return new resource_management::SingleResourceProductions("VulkanShaderLibrary.shLib", shaderLibrary.release());
		}
		catch (std::exception const& error)
		{
			m_LastError = GetScanSourceDirectory() + ": " + error.what();
			CA_LOG_ERR("Shader import failed: {}", m_LastError);
			return new resource_management::SingleResourceProductions("", nullptr);
		}
	}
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
