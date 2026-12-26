#include "../../../Tools/GpuSyncTrace.h"
#include <algorithm>
#include "../../../Tools/TransientIntervalTrace.h"
#include <map>
#include <RenderBackend_D3D12.h>
#include <Utils/InterfaceTranslation.h>
#include "GPUResourceBindingInstance.h"
#include <D3D12Debug.h>
#include <ShaderBindings.h>
namespace graphics_backend
{
	namespace
	{
		class ConstantSnapshot final : public D3D12ConstantSource
		{
			cacore::NameHash path;
			std::vector<unsigned char> bytes;
		public:
			ConstantSnapshot(ShaderBindingRange const& range, std::vector<unsigned char>&& value)
				: path(range.path.c_str()), bytes(std::move(value))
			{
				if (bytes.size() != range.byteSize)
					throw std::invalid_argument(range.path + " invalid DXIL constant size");
			}
			cacore::NameHash const& GetStructTypeName() const override { return path; }
			uint64_t GetCBufferSize() const override { return bytes.size(); }
			void Upload(std::span<unsigned char> destination) const override
			{
				CopyShaderBytes(path.string(), destination, bytes, 1, bytes.size(), bytes.size());
			}
		};
	}

	namespace
	{
		uint32_t ConstantViewBytes(D3D12ConstantSource const& source)
		{
			constexpr uint32_t maxView = D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16u;
			static_assert(maxView <= D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
			auto const size = source.GetCBufferSize();
			if (!size || size > maxView)
				throw std::invalid_argument(source.GetStructTypeName().string() + " invalid D3D12 constant buffer size");
			return castl::alignto<uint32_t>(static_cast<uint32_t>(size), D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
		}
	}

	void GPUConstantBufferManager::Plan(castl::unordered_map<D3D12ConstantSource const*, CBufferUsageData> const& lifetimes)
	{
		Clear();
		struct Request
		{
			D3D12ConstantSource const* source;
			uint32_t first, last;
			EGPUQueueType acquire;
			uint32_t viewBytes;
		};
		std::vector<Request> requests;
		requests.reserve(lifetimes.size());
		for (auto const& [source, life] : lifetimes)
		{
			if (!source || life.lifeTime.empty() || !life.lifeTime.head() || life.queueTypes == EGPUQueueType::eNone)
				throw std::invalid_argument("Missing D3D12 constant lifetime");
			requests.push_back({ source, life.lifeTime.head(), life.lifeTime.end(),
				graph_alias::AcquisitionQueue(life.queueTypes), ConstantViewBytes(*source) });
		}

		// Best fit decreasing within each initialization group. Only the occupied
		// prefix becomes the resource width. The heap still charges its aligned size.
		std::stable_sort(requests.begin(), requests.end(), [](auto const& a, auto const& b) {
			return a.viewBytes > b.viewBytes;
		});
		constexpr uint32_t capacity = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
		std::map<std::pair<uint32_t, EGPUQueueType>, std::multimap<uint32_t, size_t>> tails;
		m_Slices.reserve(requests.size());
		for (auto const& r : requests)
		{
			auto& group = tails[{r.first, r.acquire}];
			auto fit = group.lower_bound(r.viewBytes);
			size_t index;
			if (fit == group.end())
			{
				index = m_Pages.size();
				m_Pages.push_back({ BufferHandle(r.source->GetStructTypeName(), true), r.first, r.last, r.acquire });
			}
			else
			{
				index = fit->second;
				group.erase(fit);
			}
			auto& page = m_Pages[index];
			m_Slices.emplace(r.source, Slice{ index, {page.bytes, r.source->GetCBufferSize(), r.viewBytes} });
			page.last = (std::max)(page.last, r.last);
			page.bytes += r.viewBytes;
#ifdef CA_SHADER_LIFETIME_PROBES
			if (constant_probe::exclusive) continue;
#endif
			if (page.bytes < capacity) group.emplace(capacity - page.bytes, index);
		}
	}

	GPUConstantBufferManager::Slice const& GPUConstantBufferManager::GetSlice(D3D12ConstantSource const* source) const
	{
		auto const it = m_Slices.find(source);
		if (it == m_Slices.end()) throw std::invalid_argument("Missing D3D12 constant slice");
		return it->second;
	}

	void GPUConstantBufferManager::Clear()
	{
		m_Slices.clear();
		m_Pages.clear();
	}

	void ShaderResourceSet::Init(RenderBackend_D3D12* app
		, ShaderInfo const& shaderInfo
		, ShaderLibraryVersion const& version
		, castl::array_ref<ShaderStructDic const*> const& shaderStructs)
	{

		auto findShaderStructOfName = [&](cacore::NameHash const& inName)
		{
			for (auto pMap : shaderStructs)
			{
				auto& structMap = *pMap;
				auto found = structMap.find(inName);
				if (found != structMap.end())
				{
					return static_cast<D3D2ShaderStruct const*>(found->second.get());
				}
			}
			return static_cast<D3D2ShaderStruct const*>(nullptr);
		};

		generation = version;
		auto& reflectionData = app->GetShaderFileInfo(shaderInfo, generation)->reflectionData;
		this->shaderInfo = shaderInfo;
		resourceDic.clear();

		//No Need Do This
		auto& bindingInfo = reflectionData.m_BindingInfo;
		auto& rootHierarchy = bindingInfo.m_BindingDataHierarchies[bindingInfo.m_RootHierarchyID];

		for (uint32_t hierarchyID : rootHierarchy.m_SubBindingHierarchies)
		{
			auto& hierarchy = bindingInfo.m_BindingDataHierarchies[hierarchyID];
			auto sourceStruct = findShaderStructOfName(hierarchy.m_Name);
			CA_ASSERT_BREAK(sourceStruct != nullptr, "Root Struct [{}] Not Found", hierarchy.m_Name);
			resourceDic.insert(castl::make_pair(hierarchy.m_Name, sourceStruct));
		}
	}


	struct HierarchyBound
	{
		ShaderCompilerSlang::ShaderBindingHierarchy const* pHierarchy;
		D3D2ShaderStruct const* pStruct;
		uint32_t offset;
	};

	struct BindingPair
	{
		StructBindingInfos const* pBindingInfo;
		D3D2ShaderStruct const* pStruct;
		uint32_t bindingOffset;
	};

	void ReflectResourceBindings(ShaderResourceBindingInfo const& bindingData
		, castl::unordered_map<cacore::NameHash, D3D2ShaderStruct const*> const& resoureBindings
		, castl::function<void(BindingPair const&)> hierarchyBoundCallback)
	{
		using namespace ShaderCompilerSlang;
		castl::deque<BindingPair> hierarchies;

		{
			auto& rootBinding = bindingData.structBindingInfos[0];

			for (uint32_t id = 0; id < rootBinding.subStructCount; ++id)
			{
				auto findRootShaderStruct = [&](cacore::NameHash const& inName)->D3D2ShaderStruct const*
				{
					auto found = resoureBindings.find(inName);
					if (found != resoureBindings.end())
					{
						return found->second;
					}
					CA_LOG_ERR_BREAK("Root Shader Struct [{}] Not Found", inName);
					return nullptr;
				};
				uint32_t subBindingID = rootBinding.subStructOffset + id;
				auto& subBindingInfo = bindingData.structBindingInfos[subBindingID];

				hierarchies.push_back(BindingPair{ &subBindingInfo , findRootShaderStruct(subBindingInfo.structBindingName), 0 });
			}
		}

		while (!hierarchies.empty())
		{
			BindingPair bindingPair = hierarchies.front();
			hierarchyBoundCallback(bindingPair);
			hierarchies.pop_front();
			if (bindingPair.pBindingInfo != nullptr && bindingPair.pStruct != nullptr)
			{
				auto& itrHierarchy = *bindingPair.pBindingInfo;
				auto& itrStruct = *bindingPair.pStruct;
				uint32_t offset = bindingPair.bindingOffset;
				auto findShaderStructsFromParent = [&](cacore::NameHash const& inName)
					->castl::vector<castl::shared_ptr<D3D2ShaderStruct>> const*
				{
					auto found = itrStruct.GetSubStructs().find(inName);
					if (found != itrStruct.GetSubStructs().end())
					{
						return &found->second;
					}
					CA_LOG_ERR_BREAK("Shader Struct [{}] Not Found in Parent Struct [{}][type {}]"
						, inName
						, itrHierarchy.structBindingName
						, itrStruct.GetStructTypeName());
					return nullptr;
				};
				for (uint32_t id = 0; id < itrHierarchy.subStructCount; ++id)
				{
					uint32_t subBindingID = itrHierarchy.subStructOffset + id;
					auto& subHierarchy = bindingData.structBindingInfos[subBindingID];
					castl::vector<castl::shared_ptr<D3D2ShaderStruct>> const* pStructs = findShaderStructsFromParent(subHierarchy.structBindingName);
					auto tryGetpStruct = [&](uint32_t id) ->D3D2ShaderStruct const*
					{
						if (pStructs == nullptr)
							return nullptr;
						castl::vector<castl::shared_ptr<D3D2ShaderStruct>> const& structs = *pStructs;
						if (structs.size() <= id)
							return nullptr;
						return static_cast<D3D2ShaderStruct const*>(structs[id].get());
					};
					// Legacy artifacts stored cumulative counts at every level.
					if (!itrHierarchy.elementCount || subHierarchy.elementCount % itrHierarchy.elementCount)
						throw std::invalid_argument(subHierarchy.structBindingName.string() + " invalid struct array extent");
					auto width = subHierarchy.elementCount / itrHierarchy.elementCount;
					for (uint32_t id = 0; id < width; ++id)
					{
						uint32_t resolvedOffset = id + offset * width;
						D3D2ShaderStruct const* itrSubStruct = tryGetpStruct(id);
						hierarchies.push_back(BindingPair{ &subHierarchy , itrSubStruct, resolvedOffset });
					}
				}
			}
		}
	}

	static void BindNativeRanges(ShaderBindingPlan plan, ShaderFileInfo const& file,
		GPUResourceBindingInstance::GPUResourceBindingInfos& result)
	{
		using namespace ShaderCompilerSlang;
		auto const& info = file.shaderBindingInfo;
		for (auto& range : plan)
		{
			if (range.elements.size() != range.count)
				throw std::invalid_argument(range.path + " incomplete DXIL range");
			// The same register number can identify a CBV, SRV, UAV or sampler.
			// Match the typed table and space before obtaining its heap offset.
			auto bind = [&](auto& element, auto const& table, EShaderResourceType type) {
				for (auto const& entry : table)
				{
					if (entry.spaceID != range.space || entry.bindingID != range.slot) continue;
					using Entry = std::remove_cvref_t<decltype(entry)>;
					if constexpr (std::is_same_v<Entry, ImageBindingInfo> || std::is_same_v<Entry, BufferBindingInfo>)
						if (entry.resourceType != type) continue;
					if (entry.elementCount != range.count || entry.descTableID != range.tableOffset)
						throw std::invalid_argument(range.path + " invalid DXIL descriptor count");
					element.bindingInfo = entry;
					element.usingStages = file.GetSynchronizationStages(entry.usageMask);
					element.offset = 0;
					return;
				}
				throw std::invalid_argument(range.path + " missing DXIL descriptor range");
			};

			switch (range.kind)
			{
			case ShaderBindingKind::Constant:
				for (uint32_t i = 0; i < range.count; ++i)
				{
					auto& cb = result.cbufferBindings.emplace_back();
					bind(cb, info.cbufferInfos, EShaderResourceType::eCBuffer);
					cb.offset = i;
					cb.snapshot = std::make_unique<ConstantSnapshot>(range, std::move(range.elements[i].bytes));
					cb.pCBufferStruct = cb.snapshot.get();
				}
				break;
			case ShaderBindingKind::Image:
			{
				auto& images = result.imageBindings.emplace_back();
				bind(images, info.imageInfo, range.writable ? EShaderResourceType::eRWTexture : EShaderResourceType::eTexture);
				images.resourceUsages = range.writable ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource;
				if (images.usingStages == 0 || images.resourceUsages == 0)
					throw std::invalid_argument(range.path + " missing DXIL image usage");
				images.bindings.reserve(range.count);
				for (auto& e : range.elements) images.bindings.push_back({ std::move(e.image), e.view });
				break;
			}
			case ShaderBindingKind::Buffer:
			{
				auto& buffers = result.bufferBindings.emplace_back();
				bind(buffers, info.bufferInfos, range.writable ? EShaderResourceType::eRWStructuredBuffer : EShaderResourceType::eStructuredBuffer);
				buffers.resourceUsages = range.writable ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource;
				if (buffers.usingStages == 0 || buffers.resourceUsages == 0)
					throw std::invalid_argument(range.path + " missing DXIL buffer usage");
				buffers.bindings.reserve(range.count);
				for (auto& e : range.elements) buffers.bindings.push_back(std::move(e.buffer));
				break;
			}
			case ShaderBindingKind::Sampler:
			{
				auto& samplers = result.samplerBindings.emplace_back();
				bind(samplers, info.samplerInfos, EShaderResourceType::eSampler);
				samplers.samplerDescriptors.reserve(range.count);
				for (auto const& e : range.elements) samplers.samplerDescriptors.push_back(e.sampler);
				break;
			}
			}
		}
	}

	void GPUResourceBindingInstance::Init(ShaderResourceSet const& resourceSet)
	{
		pShaderFileInfo = GetApp()->GetShaderFileInfo(resourceSet.shaderInfo, resourceSet.generation);
		auto ref = ShaderReference::Parse(resourceSet.shaderInfo.path.Get());
		auto layout = GetApp()->FindTargetLayoutAt(resourceSet.generation, ref.entry + ".slang");
		if (layout && UsesShaderBindings(*layout))
		{
			auto plan = ResolveShaderBindings(*layout, [&](std::string const& block) -> ShaderParameters const* {
				auto found = resourceSet.resourceDic.find(block.c_str());
				return found == resourceSet.resourceDic.end() || !found->second ? nullptr : found->second->Parameters();
			});
			BindNativeRanges(std::move(plan), *pShaderFileInfo, m_GPUResourceBindingInfos);
			return;
		}
		auto& shaderBindingInfo = pShaderFileInfo->shaderBindingInfo;

		auto& outCBufferBindings = m_GPUResourceBindingInfos.cbufferBindings;
		auto& outImageBindings = m_GPUResourceBindingInfos.imageBindings;
		auto& outBufferBindings = m_GPUResourceBindingInfos.bufferBindings;
		auto& outSamplerBindings = m_GPUResourceBindingInfos.samplerBindings;

		ReflectResourceBindings(shaderBindingInfo, resourceSet.resourceDic, [&](BindingPair const& hierarchyBound)
		{
			CA_ASSERT_BREAK(hierarchyBound.pBindingInfo != nullptr, "Invalid Hierarchy");
			if (!hierarchyBound.pStruct)
				throw std::invalid_argument(hierarchyBound.pBindingInfo->structBindingName.string() + " missing shader struct");

			auto& structBindingInfo = *hierarchyBound.pBindingInfo;
			auto pStruct = hierarchyBound.pStruct;
			uint32_t offset = hierarchyBound.bindingOffset;
			auto leafOffset = [&](uint32_t count, size_t width, cacore::NameHash const& path) {
				if (!width || uint64_t(structBindingInfo.elementCount) * width != count)
					throw std::invalid_argument(path.string() + " invalid descriptor array extent");
				return offset * static_cast<uint32_t>(width);
			};

			for (auto cbufferID : structBindingInfo.cbufferRefs)
			{
				auto& bindingInfo = shaderBindingInfo.cbufferInfos[cbufferID];
				CBufferBindingElement cbufferElement{};
				cbufferElement.bindingInfo = bindingInfo;
				cbufferElement.offset = offset;
				cbufferElement.pCBufferStruct = pStruct;
				cbufferElement.usingStages = pShaderFileInfo->GetSynchronizationStages(bindingInfo.usageMask);
				outCBufferBindings.push_back(std::move(cbufferElement));
			}

			auto& bufferHandles = pStruct->GetBufferHandles();
			auto& imageHandles = pStruct->GetImageHandles();
			auto& samplerDescs = pStruct->GetSamplerDescriptors();

			for (auto imageID : structBindingInfo.imageRefs)
			{
				auto& bindingInfo = shaderBindingInfo.imageInfo[imageID];
				auto found = imageHandles.find(bindingInfo.imageBindingName);
				CA_ASSERT_BREAK(found != imageHandles.end(), "Texture Not Found:{}", bindingInfo.imageBindingName);
				auto& imageList = found->second;
				ImageBindingElement imageElement{};
				imageElement.bindingInfo = bindingInfo;
				imageElement.offset = leafOffset(bindingInfo.elementCount, imageList.size(), bindingInfo.imageBindingName);
				imageElement.usingStages = pShaderFileInfo->GetSynchronizationStages(bindingInfo.usageMask);
				imageElement.resourceUsages = bindingInfo.isUAV() ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource;
				for (uint32_t imgID = 0; imgID < imageList.size(); ++imgID)
				{
					ImageBindingElement::ImageBinding binding;
					binding.image = imageList[imgID].first;
					binding.textureView = imageList[imgID].second;
					imageElement.bindings.push_back(binding);
				}
				outImageBindings.push_back(imageElement);
			}

			for (auto bufferID : structBindingInfo.bufferRefs)
			{
				auto& bindingInfo = shaderBindingInfo.bufferInfos[bufferID];
				auto found = bufferHandles.find(bindingInfo.bufferBindingName);
				CA_ASSERT_BREAK(found != bufferHandles.end(), "Buffer Not Found:{}", bindingInfo.bufferBindingName);
				auto& bufferList = found->second;
				BufferBindingElement bufferElement{};
				bufferElement.bindingInfo = bindingInfo;
				bufferElement.offset = leafOffset(bindingInfo.elementCount, bufferList.size(), bindingInfo.bufferBindingName);
				bufferElement.usingStages = pShaderFileInfo->GetSynchronizationStages(bindingInfo.usageMask);
				bufferElement.resourceUsages = bindingInfo.isUAV() ? EResourceUsage::eShaderUnorderedAccess : EResourceUsage::eShaderResource;
				for (uint32_t bufID = 0; bufID < bufferList.size(); ++bufID)
				{
					bufferElement.bindings.push_back(bufferList[bufID]);
				}
				outBufferBindings.push_back(bufferElement);
			}

			for (auto samplerID : structBindingInfo.samplerRefs)
			{
				auto& bindingInfo = shaderBindingInfo.samplerInfos[samplerID];
				auto found = samplerDescs.find(bindingInfo.samplerBindingName);
				CA_ASSERT_BREAK(found != samplerDescs.end(), "Sampler Not Found:{}", bindingInfo.samplerBindingName);
				auto& samplerList = found->second;
				SamplerBindingElement samplerElement{};
				samplerElement.bindingInfo = bindingInfo;
				samplerElement.offset = leafOffset(bindingInfo.elementCount, samplerList.size(), bindingInfo.samplerBindingName);
				samplerElement.usingStages = pShaderFileInfo->GetSynchronizationStages(bindingInfo.usageMask);
				for (uint32_t smpID = 0; smpID < samplerList.size(); ++smpID)
				{
					samplerElement.samplerDescriptors.push_back(samplerList[smpID]);
				}
				outSamplerBindings.push_back(samplerElement);
			}
		});
	}

	void GPUResourceBindingInstance::Release()
	{
		m_GPUResourceBindingInfos.Release();
	}

	void GPUResourceBindingInstance::ActivateBindings(EShaderTypeFlags passStages)
	{
		// The descriptor table covers the whole module. Accumulate the stages
		// of every pass using this binding instance before writing its views.
		for (auto& binding : m_GPUResourceBindingInfos.bufferBindings)
			if (binding.usingStages & passStages) binding.active = true;
		for (auto& binding : m_GPUResourceBindingInfos.cbufferBindings)
		{
			ConstantViewBytes(*binding.pCBufferStruct);
			if (binding.usingStages & passStages) binding.active = true;
		}
	}

	void GPUResourceBindingInstance::IterateResourceUsages(
		castl::function<void(ImageBindingElement const&)>const& imageCallback
		, castl::function<void(BufferBindingElement const&)>const& bufferCallback
		, castl::function<void(CBufferBindingElement const&)>const& cbufferCallback) const
	{
		for (auto& imageBinding : m_GPUResourceBindingInfos.imageBindings)
		{
			imageCallback(imageBinding);
		}
		for (auto& bufferBinding : m_GPUResourceBindingInfos.bufferBindings)
		{
			bufferCallback(bufferBinding);
		}
		for (auto& cbufferBinding : m_GPUResourceBindingInfos.cbufferBindings)
		{
			cbufferCallback(cbufferBinding);
		}
	}

	void GPUResourceBindingInstance::BuildDescriptors(D3D12GraphLocalResourceManager& resourceManager
		, CPUDescriptorAllocatorSet& descriptorAllocatorsr
		, GPUDescriptorHeap& gpuDescriptorHeap
		, GPUDescriptorHeap& samplerDescriptorHeap
		, GPUConstantBufferManager& cbufferManager)
	{
		auto& shaderBindingInfo = pShaderFileInfo->shaderBindingInfo;
		m_GPUResourceBindingInfos.descriptorAllocation = gpuDescriptorHeap.AllocDescriptorChunk(shaderBindingInfo.resourceDescCount);
		m_GPUResourceBindingInfos.samplerAllocation = samplerDescriptorHeap.AllocDescriptorChunk(shaderBindingInfo.samplerDescCount);

		// Validate every write before copying the first descriptor. An allocation
		// can be empty on exhaustion even if the signature requested enough slots.
		auto validate = [](auto const& element, cacore::NameHash const& path, size_t count, DescriptorAllocation const& allocation) {
			ShaderBindingRange range;
			range.path = path.string();
			if (count > UINT32_MAX) throw std::invalid_argument(range.path + " oversized DXIL descriptor range");
			range.count = static_cast<uint32_t>(count);
			CheckShaderBindingCapacity(range, element.offset, element.bindingInfo.elementCount);
			CheckShaderBindingCapacity(range, uint64_t(element.bindingInfo.descTableID) + element.offset, allocation.Capacity());
		};
		auto const& bindings = m_GPUResourceBindingInfos;
		for (auto const& e : bindings.imageBindings)
			validate(e, e.bindingInfo.imageBindingName, e.bindings.size(), bindings.descriptorAllocation);
		for (auto const& e : bindings.bufferBindings)
			validate(e, e.bindingInfo.bufferBindingName, e.bindings.size(), bindings.descriptorAllocation);
		for (auto const& e : bindings.cbufferBindings)
			validate(e, e.bindingInfo.cbufferStructName, 1, bindings.descriptorAllocation);
		for (auto const& e : bindings.samplerBindings)
			validate(e, e.bindingInfo.samplerBindingName, e.samplerDescriptors.size(), bindings.samplerAllocation);

		for (auto& imageBinding : m_GPUResourceBindingInfos.imageBindings)
		{
			bool isUAV = imageBinding.bindingInfo.isUAV();
			uint32_t descriptorID = imageBinding.bindingInfo.descTableID + imageBinding.offset;

			for (auto& img : imageBinding.bindings)
			{
				auto writingView = resourceManager.EnsureResourceView(img.image
					, isUAV ? EResourceViewType::eUAV : EResourceViewType::eSRV
					, descriptorAllocatorsr
					, img.textureView);
				GetDevice()->CopyDescriptorsSimple(1, m_GPUResourceBindingInfos.descriptorAllocation.Slice(descriptorID).CPUHandle()
					, writingView.CPUHandle(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
				IV_EVENT("table_image_copy table=%llu slot=%u dest=%llu source=%llu uav=%u",
					gs_trace::id(bindings.descriptorAllocation.GPUHandle().ptr), descriptorID,
					gs_trace::id(m_GPUResourceBindingInfos.descriptorAllocation.Slice(descriptorID).CPUHandle().ptr),
					gs_trace::id(writingView.CPUHandle().ptr), unsigned(isUAV));
				++descriptorID;
			}
		}
		for (auto& bufferBinding : m_GPUResourceBindingInfos.bufferBindings)
		{
			//Copy CPU Descs To GPU DescHeap
			bool isUAV = bufferBinding.bindingInfo.isUAV();
			uint32_t descriptorID = bufferBinding.bindingInfo.descTableID + bufferBinding.offset;
			for (auto& buf : bufferBinding.bindings)
			{
				auto const destination = m_GPUResourceBindingInfos.descriptorAllocation.Slice(descriptorID++).CPUHandle();
				if (bufferBinding.active)
				{
					resourceManager.CopyBufferView(buf, isUAV ? EResourceViewType::eUAV : EResourceViewType::eSRV,
						descriptorAllocatorsr, destination);
					IV_EVENT("table_buffer_copy table=%llu slot=%u dest=%llu uav=%u",
						gs_trace::id(bindings.descriptorAllocation.GPUHandle().ptr), descriptorID - 1,
						gs_trace::id(destination.ptr), unsigned(isUAV));
					continue;
				}

				// An unused entry must not request UAV flags on an SRV-only page.
				// A null structured descriptor has no storage but still requires a
				// legal nonzero element count and DWORD-aligned structure stride.
				auto const empty = GPUBufferDescriptor::Create(1, sizeof(uint32_t));
				auto const range = BufferRange::Whole(empty.SizeInByte());
				if (isUAV)
				{
					auto const desc = GetUAVDescFromGPUBufferDescriptor(empty, range);
					GetDevice()->CreateUnorderedAccessView(nullptr, nullptr, &desc, destination);
				}
				else
				{
					auto const desc = GetSRVDescFromGPUBufferDescriptor(empty, range);
					GetDevice()->CreateShaderResourceView(nullptr, &desc, destination);
				}
			}
		}
		for (auto& cbufferBinding : m_GPUResourceBindingInfos.cbufferBindings)
		{
			auto& table = m_GPUResourceBindingInfos.descriptorAllocation;
			auto const descriptor = table.Slice(cbufferBinding.bindingInfo.descTableID + cbufferBinding.offset);
			if (!cbufferBinding.active)
			{
				GetDevice()->CreateConstantBufferView(nullptr, descriptor.CPUHandle());
				continue;
			}

			// CBVs name individual snapshots. A descriptor cached by page handle
			// alone would give every consumer the first snapshot's address.
			auto const* source = cbufferBinding.pCBufferStruct;
			auto const& slice = cbufferManager.GetSlice(source);
			auto const& range = slice.range;
			auto* resource = resourceManager.GetBufferD3D12Resource(cbufferManager.Pages()[slice.page].handle);
			if (!resource || !range.Resolve(resource->GetDesc().Width, 0, source->GetCBufferSize()) ||
				range.length != source->GetCBufferSize() || range.reserved != ConstantViewBytes(*source))
				throw std::invalid_argument("Invalid D3D12 constant slice extent");
			auto const base = resource->GetGPUVirtualAddress();
			if (!base || base > UINT64_MAX - range.base || (base + range.base) % D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT)
				throw std::invalid_argument("Invalid D3D12 constant view address");
			D3D12_CONSTANT_BUFFER_VIEW_DESC view{ base + range.base, static_cast<UINT>(range.reserved) };
			GetDevice()->CreateConstantBufferView(&view, descriptor.CPUHandle());
			GS_EVENT("cbview snap=%llu res=%llu base=%llu addr=%llu size=%llu table=%llu slot=%u",
				gs_trace::id(source), gs_trace::id(resource), gs_trace::id(base), gs_trace::id(view.BufferLocation),
				gs_trace::id(view.SizeInBytes), gs_trace::id(table.GPUHandle().ptr), descriptor.FirstSlot() - table.FirstSlot());
		}
		
		for (auto& samplerBinding : m_GPUResourceBindingInfos.samplerBindings)
		{
			uint32_t descriptorID = samplerBinding.bindingInfo.descTableID + samplerBinding.offset;
			for (auto& samplerDesc : samplerBinding.samplerDescriptors)
			{
				auto cpuHandle = GetApp()->GetSamplerManager().GetCPUHandle(samplerDesc);
				GetDevice()->CopyDescriptorsSimple(1, m_GPUResourceBindingInfos.samplerAllocation.Slice(descriptorID).CPUHandle()
					, cpuHandle, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
				descriptorID++;
			}
		}
	}
	ShaderResourceInstanceManager::ShaderResourceInstanceManager(RenderBackend_D3D12* app):
		D3D12SubobjectBase(app)
	{
	}
	castl::shared_ptr<GPUResourceBindingInstance> ShaderResourceInstanceManager::EnsureResourceBindingInstance(ShaderResourceSet const& resourecSet)
	{
		m_ResourceInstances.get_or_create(resourecSet, [&](ShaderResourceSet const& shaderResourceSet) -> castl::shared_ptr<GPUResourceBindingInstance>
		{
			return GetApp()->NewSubObject_Shared<GPUResourceBindingInstance>(shaderResourceSet);
		});
		return castl::shared_ptr<GPUResourceBindingInstance>();
	}
}
