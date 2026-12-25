#pragma once
#include <Common.h>
#include <stdexcept>
#include <ShaderTargetLayout.h>
#include <CASTL/CASharedPtr.h>
#include <CASTL/CAUnorderedMap.h>
#include <CodeGenMeta.h>   // CA_REFLECT 标记宏

namespace ShaderCompilerSlang
{

	enum class EShaderTargetType : uint8_t
	{
		eSpirV,
		eDXIL,
		eHLSL,
	};

	enum class EShaderResourceAccess : uint8_t
	{
		eUnknown = 0,
		eReadOnly = 1,
		eWriteOnly = 2,
		eReadWrite = 3,
	};

	using EShaderResourceAccessFlags = uenum::EnumFlags<EShaderResourceAccess>;

	enum class EShaderResourceType : uint8_t
	{
		eTexture,
		eRWTexture,
		eSampler,
		eStructuredBuffer,
		eRWStructuredBuffer,
		eCBuffer,
	};

	//某个数值：scalar，vector，matrix，也可能是某个结构体
	CA_REFLECT(serializable)
	struct UniformElement
	{
		cacore::NameHash m_TypeName;
		cacore::NameHash m_Name;
		uint32_t m_MemoryOffset;
		uint32_t m_ElementMemorySize;

		//
		uint32_t m_Stride;
		uint32_t m_ElementCount;

		uint32_t GetFullSize() const
		{
			return m_ElementCount * m_Stride;
		}

		bool isArray() const
		{
			return m_ElementCount > 1;
		}
		void Init(cacore::NameHash const& typeName, cacore::NameHash const& name, uint32_t memoryOffset, uint32_t memorySize, uint32_t stride, uint32_t elementCount)
		{
			m_TypeName = typeName;
			m_Name = name;
			m_MemoryOffset = memoryOffset;
			m_ElementMemorySize = memorySize;
			m_Stride = stride;
			m_ElementCount = elementCount;
		}
	};

	CA_REFLECT(serializable)
	struct ShaderStructUniforms
	{
		//TODO: Make Struct Local Memory Size
		uint32_t m_MemorySize;
		uint32_t m_Stride;
		castl::vector<UniformElement> m_Elements;

		void SetSize(uint32_t size, uint32_t stride)
		{
			m_MemorySize = size;
			m_Stride = stride;
		}

		void EnsureElement(UniformElement const& element)
		{
			for (auto& e : m_Elements)
			{
				if (e.m_Name == element.m_Name)
				{
					return;
				}
			}
			m_Elements.push_back(element);
		}
	};

	

	CA_REFLECT(serializable)
	struct BufferData
	{
		cacore::NameHash m_Name;
		EShaderResourceAccess m_RWType;
		uint32_t m_ElementCount;
	};

	CA_REFLECT(serializable)
	struct ShaderTextureData
	{
		cacore::NameHash m_Name;
		EShaderResourceAccess m_RWType;
		uint32_t m_ElementCount;
	};

	//子结构引用，和StructUniform中的Element不同，这里是另一个binding，只是逻辑上是子结构体
	CA_REFLECT(serializable)
	struct SubStructReference
	{
		cacore::NameHash m_Name;
		cacore::NameHash m_StructTypeName;
		uint32_t m_ElementCount;

		// For Uniform Memory Layout
		uint32_t m_MemoryOffset;
		uint32_t m_ElementMemorySize;
		uint32_t m_Stride;
	};

	CA_REFLECT(serializable)
	struct ShaderStructData
	{
		cacore::NameHash m_TypeName;
		ShaderStructUniforms m_StructUniforms;
		//Other Non Uniform Resources
		castl::vector<ShaderTextureData> m_Textures;
		castl::vector<cacore::NameHash> m_TextureSamplers;
		castl::vector<BufferData> m_Buffers;
		castl::vector<SubStructReference> m_SubStructReferences;
		// Zero for older libraries and types without a generated parameter contract.
		uint64_t m_ParameterLayoutKey = 0;

		void Init(cacore::NameHash const& typeName)
		{
			m_TypeName = typeName;
		}

		void EnsureShaderTexture(ShaderTextureData const& textureData)
		{
			for (auto& texture : m_Textures)
			{
				if (texture.m_Name == textureData.m_Name)
				{
					return;
				}
			}
			m_Textures.push_back(textureData);
		}

		void EnsureShaderBuffer(BufferData const& bufferData)
		{
			for (auto& buffer : m_Buffers)
			{
				if (buffer.m_Name == bufferData.m_Name)
				{
					return;
				}
			}
			m_Buffers.push_back(bufferData);
		}

		void EnsureSubStructReference(SubStructReference const& subStructReference)
		{
			for (auto& subStruct : m_SubStructReferences)
			{
				if (subStruct.m_Name == subStructReference.m_Name)
				{
					return;
				}
			}
			m_SubStructReferences.push_back(subStructReference);
		}

		void EnsureTextureSampler(cacore::NameHash const& samplerName)
		{
			for (auto& sampler : m_TextureSamplers)
			{
				if (sampler == samplerName)
				{
					return;
				}
			}
			m_TextureSamplers.push_back(samplerName);
		}
	};

	// Indices refer to the program sequence of one compiled target. Descriptor
	// synchronization may conservatively cover more stages than these members.
	enum class EntryUsageKind : uint32_t { Unbound, Exact, Conservative, Legacy };

	CA_REFLECT(serializable)
	struct ShaderEntryUsage
	{
		EntryUsageKind kind = EntryUsageKind::Unbound;
		uint32_t count = 0;
		castl::vector<uint32_t> words;

		static ShaderEntryUsage Exact(size_t size)
		{
			if (size > UINT32_MAX) throw std::length_error("Too many shader programs");
			ShaderEntryUsage usage{EntryUsageKind::Exact, static_cast<uint32_t>(size)};
			usage.words.resize(size / 32 + (size % 32 != 0));
			return usage;
		}

		static ShaderEntryUsage Conservative(size_t size)
		{
			if (size > UINT32_MAX) throw std::length_error("Too many shader programs");
			return {EntryUsageKind::Conservative, static_cast<uint32_t>(size)};
		}

		void Include(size_t index)
		{
			if (kind != EntryUsageKind::Exact || index >= count)
				throw std::out_of_range("Invalid shader entry index");
			words.at(index / 32) |= uint32_t{1} << (index % 32);
		}

		bool Contains(size_t index) const
		{
			return index < count && (kind == EntryUsageKind::Conservative ||
				(words.at(index / 32) & (uint32_t{1} << (index % 32))) != 0);
		}

		// Bound descriptors retain module-wide synchronization even when unused.
		bool CoversForSync(size_t index) const { return index < count; }

		bool Valid(size_t programs) const
		{
			if (count != programs || !count) return false;
			if (kind == EntryUsageKind::Conservative) return words.empty();
			if (kind != EntryUsageKind::Exact && kind != EntryUsageKind::Legacy) return false;
			return words.size() == count / 32 + (count % 32 != 0) &&
				(count % 32 == 0 || (words.back() >> (count % 32)) == 0);
		}

		castl::string Describe() const
		{
			if (kind == EntryUsageKind::Unbound) return "unbound";
			if (kind == EntryUsageKind::Conservative) return "conservative:all/" + std::to_string(count);
			castl::string result = kind == EntryUsageKind::Exact ? "exact:" : "legacy:";
			for (size_t i = 0; i < count; ++i)
				if (Contains(i)) result += std::to_string(i) + ",";
			return result + "/" + std::to_string(count);
		}
	};

	// Parallel to the target's canonical descriptor plan, including nested
	// arrays. Old libraries do not have this table.
	CA_REFLECT(serializable)
	struct ShaderRangeUsage
	{
		castl::vector<ShaderEntryUsage> ranges;
	};

	//对应到实际的Resource，比如Buffer，Texture，Sampler
	CA_REFLECT(serializable)
	struct ShaderResourceBinding
	{
		uint32_t m_BindingSpace;
		uint32_t m_BindingID;
		cacore::NameHash m_Name;
		cacore::NameHash m_TypeName;
		EShaderResourceAccess m_Access;
		EShaderResourceType m_ResourceType;
		uint32_t m_ElementCount;
		ShaderEntryUsage m_Usage;
	};

	//对应到某个Struct,Struct本身可能是数组，所以也有ElementCount
	CA_REFLECT(serializable)
	struct ShaderBindingHierarchy
	{
		cacore::NameHash m_Name;
		cacore::NameHash m_TypeName;
		uint32_t m_ElementCount;
		int32_t m_ParentID;
		int32_t m_SelfUniformBufferID;
		int32_t m_SelfUniformSpaceID;
		ShaderEntryUsage m_SelfUniformUsage;
		//该Struct中的Resource
		castl::vector<ShaderResourceBinding> m_Bindings;
		castl::vector<int32_t> m_SubBindingHierarchies;
	};


	CA_REFLECT(serializable)
	struct ShaderSpaceResourceStats
	{
		CA_REFLECT(serializable)
		struct BindingDesc
		{
			int32_t bindingID;
			uint32_t elementCount;
		};

		CA_REFLECT(serializable)
		struct BufferBindingDesc
		{
			int32_t bindingID;
			uint32_t elementCount;
			uint32_t memoryStride;
		};
		castl::vector<BufferBindingDesc> m_CBufferBindings;
		castl::vector<BindingDesc> m_SamplerBindings;
		castl::vector<BindingDesc> m_TextureBindings;
		castl::vector<BindingDesc> m_RWTextureBindings;
		castl::vector<BindingDesc> m_StorageBufferBindings;
		castl::vector<BindingDesc> m_RWBufferBindings;
		uint32_t m_TotalBindingCount;
		uint32_t m_CBufferCount;
		uint32_t m_SamplerCount;
		uint32_t m_TextureCount;
		uint32_t m_RWTextureCount;
		uint32_t m_StorageBufferCount;
		uint32_t m_RWBufferCount;

	};

	CA_REFLECT(serializable)
	struct ShaderSpaceInfo
	{
		uint32_t m_SpaceID;
		uint32_t m_RootHierarchyID;
		ShaderSpaceResourceStats m_ResourceStats;
	};

	CA_REFLECT(serializable)
	struct ShaderBindingInfo
	{
		castl::vector<ShaderBindingHierarchy> m_BindingDataHierarchies;
		castl::vector<ShaderSpaceInfo> m_SpaceInfos;
		int32_t m_RootHierarchyID;
		ShaderRangeUsage m_NativeUsage;

		ShaderSpaceInfo& EnsureSpaceInfo(uint32_t spaceID, int32_t hierarchyID)
		{
			assert(hierarchyID >= 0);
			if (m_SpaceInfos.size() <= spaceID)
			{
				m_SpaceInfos.resize(spaceID + 1);
				m_SpaceInfos[spaceID] = {};
				m_SpaceInfos[spaceID].m_SpaceID = spaceID;
				m_SpaceInfos[spaceID].m_RootHierarchyID = hierarchyID;
			}
			return m_SpaceInfos[spaceID];
		}

		//ShaderSpaceInfo& TryInitSpaceInfo(uint32_t spaceID, int32_t hierarchyID)
		//{
		//	if (m_SpaceInfos.size() <= spaceID)
		//	{
		//		m_SpaceInfos.resize(spaceID + 1);
		//		m_SpaceInfos[spaceID] = {};
		//		m_SpaceInfos[spaceID].m_SpaceID = spaceID;
		//		m_SpaceInfos[spaceID].m_RootHierarchyID = hierarchyID;
		//	}
		//	return m_SpaceInfos[spaceID];
		//}

		int32_t NewHierarchy(int32_t parentID
			, cacore::NameHash const& name
			, cacore::NameHash const& typeName
			, uint32_t elementCount)
		{

			ShaderBindingHierarchy newHierarchy{};
			newHierarchy.m_Name = name;
			newHierarchy.m_TypeName = typeName;
			newHierarchy.m_ElementCount = elementCount;
			newHierarchy.m_ParentID = parentID;
			newHierarchy.m_SelfUniformBufferID = -1;
			newHierarchy.m_SelfUniformSpaceID = -1;
			if (parentID >= 0)
			{
				assert(parentID < m_BindingDataHierarchies.size());
			}
			m_BindingDataHierarchies.push_back(newHierarchy);
			int32_t newBindingHierarchyID = m_BindingDataHierarchies.size() - 1;
			if (parentID >= 0)
			{
				m_BindingDataHierarchies[parentID].m_SubBindingHierarchies.push_back(newBindingHierarchyID);
			}
			else
			{
				m_RootHierarchyID = newBindingHierarchyID;
			}
			return newBindingHierarchyID;
		}

		ShaderBindingHierarchy& GetHierarchy(int32_t hierarchyID)
		{
			assert(hierarchyID >= 0 && hierarchyID < m_BindingDataHierarchies.size());
			return m_BindingDataHierarchies[hierarchyID];
		}
	};

	CA_REFLECT(serializable)
	struct UniformGroup
	{
		castl::string m_Name;
		uint32_t m_MemoryOffset;
		uint32_t m_MemorySize;
		uint32_t m_Stride;
		uint32_t m_ElementCount;
		castl::vector<UniformElement> m_Elements;
		castl::vector<uint32_t> m_SubGroups;

		bool isArray() const
		{
			return m_ElementCount > 1;
		}

		void Init(castl::string const& name, uint32_t memoryOffset, uint32_t memorySize, uint32_t stride, uint32_t elementCount)
		{
			m_Name = name;
			m_MemoryOffset = memoryOffset;
			m_MemorySize = memorySize;
			m_Stride = stride;
			m_ElementCount = elementCount;
		};
	};

	CA_REFLECT(serializable)
	struct UniformBufferData
	{
		uint32_t m_BindingIndex;
		//UniformGroup
		castl::vector<UniformGroup> m_Groups;

		void Init(uint32_t bindingIndex)
		{
			m_BindingIndex = bindingIndex;
			m_Groups.clear();
		}

		void AddSubGroupToGroup(uint32_t groupID, uint32_t subGroupID)
		{
			m_Groups[groupID].m_SubGroups.push_back(subGroupID);
		}

		void AddElementToGroup(uint32_t groupID, UniformElement const& element)
		{
			m_Groups[groupID].m_Elements.push_back(element);
		};

		int32_t NewGroup()
		{
			m_Groups.push_back(UniformGroup{});
			return m_Groups.size() - 1;
		}

		UniformGroup& GetGroup(uint32_t groupID)
		{
			return m_Groups[groupID];
		}
	};

	CA_REFLECT(serializable)
	struct ShaderResourceGroups
	{
		castl::string m_Name;
		castl::vector<uint32_t> m_SubGroups;
		castl::vector<uint32_t> m_Buffers;
		castl::vector<uint32_t> m_Textures;
		castl::vector<uint32_t> m_Samplers;

		void InitResourceGroup(castl::string name)
		{
			m_Name = name;
		}
	};



	CA_REFLECT(serializable)
	struct TextureData
	{
		uint32_t m_BindingIndex;
		uint32_t m_Count;
		EShaderResourceAccess m_Access;
		castl::string m_Name;
	};

	CA_REFLECT(serializable)
	struct SamplerData
	{
		uint32_t m_BindingIndex;
		uint32_t m_Count;
		castl::string m_Name;
	};

	CA_REFLECT(serializable)
	struct ShaderBufferData
	{
		uint32_t m_BindingIndex;
		uint32_t m_Count;
		EShaderResourceAccess m_Access;
		castl::string m_Name;
	};

	CA_REFLECT(serializable)
	struct ShaderBindingSpaceData
	{
	public:

		UniformBufferData& GetUniformBuffer(uint32_t bindingIndex)
		{
			UniformBufferData* pResult = nullptr;
			for (int i = 0; i < m_UniformBuffers.size(); ++i)
			{
				if (m_UniformBuffers[i].m_BindingIndex == bindingIndex)
				{
					pResult = &m_UniformBuffers[i];
				}
			}
			if (pResult == nullptr)
			{
				m_UniformBuffers.push_back(UniformBufferData{});
				pResult = &m_UniformBuffers.back();
				pResult->Init(bindingIndex);
			}
			return *pResult;
		}

		int32_t InitUniformGroup(uint32_t bindingIndex, int32_t parentGroupID
			, castl::string const& name
			, uint32_t memoryOffset
			, uint32_t memorySize
			, uint32_t memoryStride
			, uint32_t elementCount = 1)
		{
			if(memorySize == 0 || memoryStride == 0 || elementCount == 0)
			{
				return parentGroupID;
			}
			UniformBufferData& buffer = GetUniformBuffer(bindingIndex);
			int32_t newGroupID = buffer.NewGroup();
			buffer.GetGroup(newGroupID).Init(name, memoryOffset, memorySize, memoryStride, elementCount);
			if (parentGroupID >= 0)
			{
				buffer.AddSubGroupToGroup(parentGroupID, newGroupID);
			}
			return newGroupID;
		}

		void AddElementToGroup(uint32_t bindingIndex, int32_t groupID, UniformElement const& element)
		{
			UniformBufferData& buffer = GetUniformBuffer(bindingIndex);
			buffer.AddElementToGroup(groupID, element);
		}

		int32_t InitResourceGroup(castl::string const& name, int32_t parentGroupID)
		{
			m_ResourceGroups.push_back(ShaderResourceGroups{});
			m_ResourceGroups.back().InitResourceGroup(name);
			int32_t newGroupID = m_ResourceGroups.size() - 1;
			if (parentGroupID >= 0)
			{
				m_ResourceGroups[parentGroupID].m_SubGroups.push_back(newGroupID);
			}
			return newGroupID;
		}

		void EnsureDefaultResourceGroup(int32_t& groupID)
		{
			if (groupID == -1)
			{
				InitResourceGroup("__Global", groupID);
				groupID = 0;
			}
		}

		void AddBufferToResourceGroup(int32_t groupID, ShaderBufferData const& bufferData)
		{
			EnsureDefaultResourceGroup(groupID);
			CA_ASSERT(groupID >= 0, "{}", "groupID must be valid");
			m_Buffers.push_back(bufferData);
			m_ResourceGroups[groupID].m_Buffers.push_back(m_Buffers.size() - 1);
		}

		void AddTextureToResourceGroup(int32_t groupID, TextureData const& textureData)
		{
			EnsureDefaultResourceGroup(groupID);
			CA_ASSERT(groupID >= 0, "{}", "groupID must be valid");
			m_Textures.push_back(textureData);
			m_ResourceGroups[groupID].m_Textures.push_back(m_Textures.size() - 1);
		}

		void AddSamplerToResourceGroup(int32_t groupID, SamplerData const& samplerData)
		{
			EnsureDefaultResourceGroup(groupID);
			CA_ASSERT(groupID >= 0, "{}", "groupID must be valid");
			m_Samplers.push_back(samplerData);
			m_ResourceGroups[groupID].m_Samplers.push_back(m_Samplers.size() - 1);
		}

		//Binding Space Of This Data
		uint32_t m_BindingSpace;

		//UniformBuffer
		castl::vector<UniformBufferData> m_UniformBuffers;

		//Buffers
		castl::vector<ShaderBufferData> m_Buffers;
		//Textures
		castl::vector<TextureData> m_Textures;
		//Samplers
		castl::vector<SamplerData> m_Samplers;
		//ResourceGroups
		castl::vector<ShaderResourceGroups> m_ResourceGroups;


		uint32_t GetBindingCount() const
		{
			return m_UniformBuffers.size() + m_Buffers.size() + m_Textures.size() + m_Samplers.size();
		}
	};

	CA_REFLECT(serializable)
	struct ShaderVertexAttributeData
	{
		castl::string m_Name;
		castl::string m_SematicName;
		uint32_t m_SematicIndex;
		uint32_t m_Location;
	};

	CA_REFLECT(serializable)
	struct ShaderReflectionData
	{
	public:
		castl::vector<ShaderBindingSpaceData> m_BindingData;
		castl::vector<ShaderVertexAttributeData> m_VertexAttributes;
		castl::unordered_map<cacore::NameHash, ShaderStructData> m_ShaderStructs;
		ShaderBindingInfo m_BindingInfo;

		ShaderStructData& EnsureStruct(cacore::NameHash structTypeName)
		{
			auto found = m_ShaderStructs.find(structTypeName);
			if (found == m_ShaderStructs.end())
			{
				m_ShaderStructs.insert(castl::make_pair(structTypeName, ShaderStructData{}));
				found = m_ShaderStructs.find(structTypeName);
				found->second.Init(structTypeName);
			}
			return found->second;
		}

		ShaderBindingSpaceData& EnsureBindingSpace(uint32_t bindingSpace)
		{
			if(m_BindingData.size() < bindingSpace + 1)
			{
				size_t beginID = m_BindingData.size();
				m_BindingData.resize(bindingSpace + 1);
				for(size_t i = beginID; i < m_BindingData.size(); ++i)
				{
					m_BindingData[i].m_BindingSpace = i;
				}
			}
			return m_BindingData[bindingSpace];
		}
	};

	CA_REFLECT(serializable)
	struct ShaderProgramData
	{
		ECompileShaderType shaderType;
		castl::vector<uint8_t> data;
		castl::string entryPointName;
	};

	CA_REFLECT(serializable)
	struct ShaderCompileTargetResult
	{
		EShaderTargetType targetType;
		EShaderTypeFlags shaderTypeFlags;
		castl::vector<ShaderProgramData> programs;
		ShaderReflectionData m_ReflectionData;
	};

	// This envelope is a build artifact, not part of the shLib wire format.
	enum class ShaderCompileMode { Runtime, Parameters, Combined };

	struct ShaderCompileArtifact
	{
		ShaderCompileTargetResult result{};
		target_layout::Layout layout;
		std::string parameterLayout;
		std::vector<std::string> modules;
		std::map<std::string, std::string> macros;
	};

	struct ShaderTargetTrace
	{
		EShaderTargetType target;
		uint32_t layoutCalls = 0;
		std::vector<std::string> entryCalls;
	};
	struct ShaderCompileTrace
	{
		uint32_t links = 0;
		std::vector<ShaderTargetTrace> targets;
		// Absolute search paths mapped to lowercase SHA-256, or "" for missing candidates.
		std::map<std::string, std::string> files;
		std::string uncacheable;
	};

	class IShaderCompiler
	{
	public:
		virtual void AddInlcudePath(const char* path) = 0;
		virtual void SetTarget(EShaderTargetType targetType) = 0;
		virtual void SetMacro(const char* macro_name, const char* macro_value) = 0;
		virtual void BeginCompileTask() = 0;
		virtual void EndCompileTask() = 0;
		virtual void AddSourceFile(const char* path) = 0;
		virtual int AddEntryPoint(const char* name, ECompileShaderType shader_type) = 0;
		virtual void EnableDebugInfo() = 0;
		virtual void Compile() = 0;
		virtual bool HasError() const = 0;
		virtual castl::string GetDiagnostics() const = 0;
		virtual void const* GetOutputData(int entryPointID, uint64_t& dataSize) const = 0;
		virtual castl::vector<ShaderCompileTargetResult> GetResults() const = 0;
		// Owned by this compile task. The layout is independent of the legacy
		// reflection tables and remains valid until EndCompileTask.
		virtual target_layout::Layout const& GetTargetLayout(EShaderTargetType target) const = 0;
		virtual std::string CompileLayout() = 0;
		// All requested targets or none. Returned values outlive the compiler task.
		virtual std::vector<ShaderCompileArtifact> CompileArtifacts(ShaderCompileMode mode) = 0;
		virtual ShaderCompileTrace const& GetCompileTrace() const = 0;
	};

	class IShaderCompilerManager
	{
	public:
		virtual IShaderCompiler* AquireShaderCompiler() = 0;
		virtual void ReturnShaderCompiler(IShaderCompiler* compiler) = 0;
		virtual void InitializePoolSize(uint32_t compiler_count) = 0;
		// An empty identity disables reuse across compile tasks.
		virtual std::string CompilerIdentity(EShaderTargetType) { return {}; }

		inline castl::shared_ptr<IShaderCompiler> AquireShaderCompilerShared()
		{
			return castl::shared_ptr<IShaderCompiler>(AquireShaderCompiler(), [this](IShaderCompiler* compiler) {ReturnShaderCompiler(compiler); });
		}
	};

}
// CodeGen 生成物：上面这些类型各自的 `<类型>.codegen.h`（一个类型一份，反射 / 序列化 / 哈希三节都在
// 里面）。接在这里（类型定义之后），
// 这样任何 include 了这个头的编译单元都能看到这些类型的全部特化（包括它们成员用到的类型）——
// 生成的相等比较要按类型逐层调用下一层的生成代码，少一个就退回 `operator==`，而没有 `operator==` 的类型会直接编不过。
#include "UniformElement.codegen.h"
#include "ShaderStructUniforms.codegen.h"
#include "BufferData.codegen.h"
#include "ShaderTextureData.codegen.h"
#include "SubStructReference.codegen.h"
#include "ShaderStructData.codegen.h"
#include "ShaderEntryUsage.codegen.h"
#include "ShaderRangeUsage.codegen.h"
#include "ShaderResourceBinding.codegen.h"
#include "ShaderBindingHierarchy.codegen.h"
#include "ShaderSpaceResourceStats.codegen.h"
#include "BindingDesc.codegen.h"
#include "BufferBindingDesc.codegen.h"
#include "ShaderSpaceInfo.codegen.h"
#include "ShaderBindingInfo.codegen.h"
#include "UniformGroup.codegen.h"
#include "UniformBufferData.codegen.h"
#include "ShaderResourceGroups.codegen.h"
#include "TextureData.codegen.h"
#include "SamplerData.codegen.h"
#include "ShaderBufferData.codegen.h"
#include "ShaderBindingSpaceData.codegen.h"
#include "ShaderVertexAttributeData.codegen.h"
#include "ShaderReflectionData.codegen.h"
#include "ShaderProgramData.codegen.h"
#include "ShaderCompileTargetResult.codegen.h"
