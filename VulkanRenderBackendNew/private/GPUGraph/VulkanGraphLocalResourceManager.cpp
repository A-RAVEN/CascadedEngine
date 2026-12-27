#include <ResourceManagement/VulkanPoolRules.h>
#include <ResourceManagement/VulkanPlanAudit.h>
#include <ResourceManagement/VulkanPlacementRules.h>
#include <ResourceManagement/VulkanPlacementProbe.h>
#include <Utils/BackendProbes.h>
#include <Utils/VulkanDebug.h>
#include <algorithm>
#include <stdexcept>
#include <GPUGraph/VulkanGraphLocalResourceManager.h>
#include <RenderBackend_Vulkan.h>
#include <VulkanObjects/VulkanBuffer.h>
#include <VulkanObjects/VulkanTexture.h>
#include <VulkanObjects/VulkanWindowHandle.h>

namespace
{
	using namespace graphics_backend;

	static vk::ImageUsageFlags GetTextureImageUsage(ETextureAccessTypeFlags access)
	{
		vk::ImageUsageFlags usage{};
		if (access & ETextureAccessType::eSampled)
			usage |= vk::ImageUsageFlagBits::eSampled;
		if (access & ETextureAccessType::eRT)
			usage |= vk::ImageUsageFlagBits::eColorAttachment;
		if (access & ETextureAccessType::eDepthStencil)
			usage |= vk::ImageUsageFlagBits::eDepthStencilAttachment;
		if (access & ETextureAccessType::eTransferSrc)
			usage |= vk::ImageUsageFlagBits::eTransferSrc;
		if (access & ETextureAccessType::eTransferDst)
			usage |= vk::ImageUsageFlagBits::eTransferDst;
		if (access & ETextureAccessType::eUnorderedAccess)
			usage |= vk::ImageUsageFlagBits::eStorage;
		if (usage == vk::ImageUsageFlags{})
			usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eColorAttachment;
		return usage;
	}

	static vk::BufferUsageFlags GetBufferUsageFlags(EBufferUsageFlags usage)
	{
		vk::BufferUsageFlags flags = vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eTransferSrc;
		if (usage & EBufferUsage::eVertexBuffer)
			flags |= vk::BufferUsageFlagBits::eVertexBuffer;
		if (usage & EBufferUsage::eIndexBuffer)
			flags |= vk::BufferUsageFlagBits::eIndexBuffer;
		if (usage & EBufferUsage::eStructuredBuffer)
			flags |= vk::BufferUsageFlagBits::eStorageBuffer;
		if (usage & EBufferUsage::eConstantBuffer)
			flags |= vk::BufferUsageFlagBits::eUniformBuffer;
		if (usage & EBufferUsage::eDataSrc)
			flags |= vk::BufferUsageFlagBits::eTransferSrc;
		if (usage & EBufferUsage::eDataDst)
			flags |= vk::BufferUsageFlagBits::eTransferDst;
		if (usage & EBufferUsage::eUnorderedAccess)
			flags |= vk::BufferUsageFlagBits::eStorageBuffer;
		return flags;
	}

	static uint64_t CalculateTextureSize(GPUTextureDescriptor const& desc)
	{
		uint32_t blockSize = GetFormatBlockSize(desc.format);
		uint64_t totalSize = 0;
		uint32_t w = desc.width;
		uint32_t h = desc.height;
		bool const is3D = (desc.textureType == ETextureType::e3D);
		for (uint32_t mip = 0; mip < desc.mipLevels; ++mip)
		{
			uint32_t mipW = mip < 32u ? castl::max(1u, w >> mip) : 1u;
			uint32_t mipH = mip < 32u ? castl::max(1u, h >> mip) : 1u;
			uint32_t mipD = is3D ? (mip < 32u ? castl::max(1u, desc.layers >> mip) : 1u) : 1u;
			if (IsCompressedFormat(desc.format))
			{
				mipW = (mipW + 3) / 4;
				mipH = (mipH + 3) / 4;
			}
			totalSize += static_cast<uint64_t>(mipW) * mipH * mipD * blockSize;
		}
		if (!is3D)
			totalSize *= desc.layers;
		return totalSize;
	}

	struct NativeRequirement
	{
		vk::MemoryRequirements memory;
		bool dedicated;
	};

	template<class Resource, class Info>
	NativeRequirement QueryRequirement(vk::Device device, Resource resource, Info const& info, uint64_t id, unsigned phase)
	{
		vk::MemoryDedicatedRequirements dedicated{};
		vk::MemoryRequirements2 result{};
		result.pNext = &dedicated;
		if constexpr (std::is_same_v<Resource, vk::Buffer>)
		{
			vk::BufferMemoryRequirementsInfo2 query(resource);
			device.getBufferMemoryRequirements2(&query, &result);
		}
		else
		{
			vk::ImageMemoryRequirementsInfo2 query(resource);
			device.getImageMemoryRequirements2(&query, &result);
		}
		auto const& req = result.memoryRequirements;
#if defined(CA_SHADER_LIFETIME_PROBES)
		GS_EVENT("req obj=%llu res=%llu phase=%u size=%llu align=%llu types=%u dedicated=%u preferred=%u flags=%u usage=%u",
			gs_trace::id(id), gs_trace::id(static_cast<typename Resource::CType>(resource)), phase, gs_trace::id(req.size),
			gs_trace::id(req.alignment), req.memoryTypeBits, dedicated.requiresDedicatedAllocation, dedicated.prefersDedicatedAllocation,
			unsigned(info.flags), unsigned(info.usage));
#endif
		return {req, bool(dedicated.requiresDedicatedAllocation)};
	}

	static char const* StandaloneReason(bool buffer, bool dedicated)
	{
		if (dedicated) return "required dedicated allocation";
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (placement_probe::Isolate(buffer)) return "controlled isolation";
#endif
		return "pool memory type incompatible";
	}

	static bool UseSinglePool(bool buffer, uint32_t types, uint32_t poolBit, bool dedicated)
	{
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (placement_probe::Isolate(buffer)) return false;
#endif
		return pool_rules::SharedTypes(types, poolBit, dedicated) != 0;
	}

	// ---- Shared CreateInfo fillers (used by Phase A, Phase B, and AddBuffer) ----

	static void FillBufferCreateInfo(GraphLocalResource const& resource, vk::BufferCreateInfo& bufferInfo)
	{
		bufferInfo.size = resource.bufferDesc.SizeInByte();
		bufferInfo.usage = GetBufferUsageFlags(resource.bufferUsage);
		if (resource.concurrentBuffer)
		{
			bufferInfo.sharingMode = vk::SharingMode::eConcurrent;
			bufferInfo.queueFamilyIndexCount = 2;
			bufferInfo.pQueueFamilyIndices = resource.concurrentFamilies;
		}
	}

	static void FillImageCreateInfo(GraphLocalResource const& resource, vk::ImageCreateInfo& imageInfo)
	{
		imageInfo.flags = vulkan_texture_view::ToCreateFlags(resource.textureDesc, true);
		imageInfo.imageType = vulkan_texture_view::ToImageType(resource.textureDesc.textureType);
		imageInfo.format = VulkanTexture::ConvertFormat(resource.textureDesc.format);
		imageInfo.extent = vulkan_texture_view::ToExtent3D(resource.textureDesc);
		imageInfo.mipLevels = resource.textureDesc.mipLevels;
		imageInfo.arrayLayers = vulkan_texture_view::ToArrayLayers(resource.textureDesc);
		imageInfo.samples = VulkanTexture::ConvertSampleCount(resource.textureDesc.samples);
		imageInfo.tiling = vk::ImageTiling::eOptimal;
		imageInfo.usage = GetTextureImageUsage(resource.textureAccess);
		imageInfo.initialLayout = vk::ImageLayout::eUndefined;
	}
}

namespace graphics_backend
{
#if defined(CA_SHADER_LIFETIME_PROBES)
	namespace
	{
		void TracePlacement(ManagedGPUResource const& managed, VmaAllocation alloc, unsigned path, unsigned reason)
		{
			GS_EVENT("placement obj=%llu res=%llu path=%u alloc=%llu offset=%llu ptr=%llu reason=%u",
				gs_trace::id(managed.localResource->resourceId), managed.buffer ? gs_trace::id(static_cast<VkBuffer>(managed.buffer))
					: gs_trace::id(static_cast<VkImage>(managed.image)), path, gs_trace::id(alloc),
				gs_trace::id(managed.aliasedOffset), gs_trace::id(managed.mappedPtr), reason);
		}
		void TraceBinding(ManagedGPUResource const& managed, VkDeviceMemory memory,
			uint64_t offset, uint64_t size, bool aliased)
		{
			auto const& resource = *managed.localResource;
			auto const native = managed.buffer ? gs_trace::id(static_cast<VkBuffer>(managed.buffer))
				: gs_trace::id(static_cast<VkImage>(managed.image));
			GS_EVENT("bind res=%llu obj=%llu kind=%u external=0 heap=%llu start=%llu end=%llu alias=%u first=%u last=%u",
				native, gs_trace::id(resource.resourceId), managed.buffer ? 1u : 2u,
				gs_trace::id(memory), gs_trace::id(offset), gs_trace::id(offset + size), unsigned(aliased),
				resource.firstUseBatch, resource.lastUseBatch);
		}
	}
#endif

	void VulkanGraphLocalResourceManager::Init()
	{
		m_LocalResources.clear();
		m_Resources.clear();
		m_AliasingManager.Init();
		m_NextResourceId = 1;
		m_Ready = false;
		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanGraphLocalResourceManager initialized");
	}

	void VulkanGraphLocalResourceManager::Release()
	{
		ReleaseAllResources();
		m_AliasingManager.Release();
		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanGraphLocalResourceManager released");
	}

	uint64_t VulkanGraphLocalResourceManager::RegisterTemporaryBuffer(GPUBufferDescriptor const& desc,
		EBufferUsageFlags usage, uint32_t batchIndex, bool logicalResource)
	{
		uint64_t id = m_NextResourceId++;
		GraphLocalResource& resource = m_LocalResources[id];
		resource.type = GraphLocalResource::Type::Buffer;
		resource.bufferDesc = desc;
		resource.bufferUsage = usage;
		GS_EVENT("candidate obj=%llu kind=1 first=%u", gs_trace::id(id), batchIndex);
		resource.firstUseBatch = batchIndex;
		resource.lastUseBatch = batchIndex;
		resource.resourceId = id;
		resource.logicalResource = logicalResource;
#if defined(CA_SHADER_LIFETIME_PROBES)
		resource.graphOwner = gs_trace::execution.load();
#endif

		m_AliasingManager.RegisterResource(id, {
			batchIndex, batchIndex, desc.SizeInByte(), 256, true
		});

		return id;
	}

	uint64_t VulkanGraphLocalResourceManager::AddBuffer(GPUBufferDescriptor const& desc, EBufferUsageFlags usage, uint32_t batchIndex)
	{
		uint64_t id = RegisterTemporaryBuffer(desc, usage, batchIndex);

		try
		{
			if (m_AliasingManager.IsPoolAllocated() && !BindLateBuffer(id))
				throw std::runtime_error("Late buffer does not fit Vulkan graph pool");
		}
		catch (...)
		{
			m_AliasingManager.UnregisterResource(id);
			m_LocalResources.erase(id);
			throw;
		}
		return id;
	}

	uint64_t VulkanGraphLocalResourceManager::RegisterTemporaryTexture(GPUTextureDescriptor const& desc,
		ETextureAccessTypeFlags access, uint32_t batchIndex, bool logicalResource)
	{
		std::string descError;
		if (!vulkan_texture_view::ValidateTextureDescriptor(desc, access, &descError))
			throw std::invalid_argument("Invalid Vulkan graph texture descriptor: " + descError);
		uint64_t id = m_NextResourceId++;
		GraphLocalResource& resource = m_LocalResources[id];
		resource.type = GraphLocalResource::Type::Texture;
		resource.textureDesc = desc;
		resource.textureAccess = access;
		GS_EVENT("candidate obj=%llu kind=2 first=%u", gs_trace::id(id), batchIndex);
		resource.firstUseBatch = batchIndex;
		resource.lastUseBatch = batchIndex;
		resource.resourceId = id;
		resource.logicalResource = logicalResource;
#if defined(CA_SHADER_LIFETIME_PROBES)
		resource.graphOwner = gs_trace::execution.load();
#endif

		// Calculate texture size based on format and mip chain
		uint64_t texSize = CalculateTextureSize(desc);

		m_AliasingManager.RegisterResource(id, {
			batchIndex, batchIndex, texSize, 256, false
		});

		return id;
	}

	void VulkanGraphLocalResourceManager::ShareBufferBetweenQueues(
		uint64_t resourceId, uint32_t graphicsFamily, uint32_t computeFamily)
	{
		auto resource = m_LocalResources.find(resourceId);
		if (resource == m_LocalResources.end()) return;
		resource->second.concurrentBuffer = true;
		resource->second.concurrentFamilies[0] = graphicsFamily;
		resource->second.concurrentFamilies[1] = computeFamily;
	}

	void VulkanGraphLocalResourceManager::MarkResourceUse(uint64_t resourceId, uint32_t batchIndex)
	{
		auto it = m_LocalResources.find(resourceId);
		if (it != m_LocalResources.end())
		{
			it->second.firstUseBatch = castl::min(it->second.firstUseBatch, batchIndex);
			it->second.lastUseBatch = castl::max(it->second.lastUseBatch, batchIndex);
			m_AliasingManager.ExtendResourceLifetime(resourceId, it->second.firstUseBatch, it->second.lastUseBatch);
		}
	}

#if defined(CA_SHADER_LIFETIME_PROBES)
	void VulkanGraphLocalResourceManager::SelectControlledPlacement(uint64_t resourceId, uint32_t firstBatch, uint32_t lastBatch)
	{
		auto& resource = m_LocalResources.at(resourceId);
		GS_EVENT("alias_lifetime obj=%llu original_first=%u original_last=%u first=%u last=%u",
			gs_trace::id(resourceId), resource.firstUseBatch, resource.lastUseBatch,
			firstBatch, lastBatch);
		if (resource.firstUseBatch != firstBatch || resource.lastUseBatch != lastBatch)
			throw std::logic_error("Controlled placement cannot change a Vulkan resource lifetime");
		resource.controlledPlacement = true;
	}
#endif

	bool VulkanGraphLocalResourceManager::PhaseA_CreateTempResourcesAndGetReqs(castl::unordered_map<uint64_t, VkMemoryRequirements>& outMemReqs)
	{
		auto device = GetDevice();
#if defined(CA_SHADER_LIFETIME_PROBES)
		bool isolateImage = placement_probe::blockFault == 3;
#endif

		for (auto& [id, localResource] : m_LocalResources)
		{
			VkMemoryRequirements memReqs{};

			if (localResource.type == GraphLocalResource::Type::Buffer)
			{
				vk::BufferCreateInfo bufferInfo{};
				FillBufferCreateInfo(localResource, bufferInfo);

				vk::Buffer tempBuffer;
				try
				{
					tempBuffer = device.createBuffer(bufferInfo, nullptr);
					GS_EVENT("temp_create obj=%llu kind=1 res=%llu phase=1", gs_trace::id(id), gs_trace::id(static_cast<VkBuffer>(tempBuffer)));
				}
				catch (vk::DeviceLostError const&) { throw; }
				catch (vk::SystemError const& e)
				{
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Phase A failed to create temp buffer: {}", e.what());
					return false;
				}

				auto const query = QueryRequirement(device, tempBuffer, bufferInfo, id, 1);
				auto const& vkMemReqs = query.memory;
				localResource.driverDedicated = query.dedicated;
				memReqs.alignment = vkMemReqs.alignment;
				memReqs.size = vkMemReqs.size;
				memReqs.memoryTypeBits = vkMemReqs.memoryTypeBits;

				device.destroyBuffer(tempBuffer);
				GS_EVENT("temp_destroy obj=%llu kind=1 res=%llu", gs_trace::id(id), gs_trace::id(static_cast<VkBuffer>(tempBuffer)));
			}
			else
			{
				vk::ImageCreateInfo imageInfo{};
				FillImageCreateInfo(localResource, imageInfo);

				vk::Image tempImage;
				try
				{
					tempImage = device.createImage(imageInfo, nullptr);
					GS_EVENT("temp_create obj=%llu kind=2 res=%llu phase=1", gs_trace::id(id), gs_trace::id(static_cast<VkImage>(tempImage)));
				}
				catch (vk::DeviceLostError const&) { throw; }
				catch (vk::SystemError const& e)
				{
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Phase A failed to create temp image: {}", e.what());
					return false;
				}

				auto const query = QueryRequirement(device, tempImage, imageInfo, id, 1);
				auto const& vkMemReqs = query.memory;
				localResource.driverDedicated = query.dedicated;
				memReqs.alignment = vkMemReqs.alignment;
				memReqs.size = vkMemReqs.size;
				memReqs.memoryTypeBits = vkMemReqs.memoryTypeBits;

				device.destroyImage(tempImage);
				GS_EVENT("temp_destroy obj=%llu kind=2 res=%llu", gs_trace::id(id), gs_trace::id(static_cast<VkImage>(tempImage)));
			}

			localResource.dedicated = localResource.driverDedicated;
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (isolateImage && localResource.type == GraphLocalResource::Type::Texture)
			{
				localResource.dedicated = true;
				isolateImage = false;
			}
#endif
			if (localResource.dedicated) m_AliasingManager.RequireDedicated(id);
			GS_EVENT("requirements obj=%llu size=%llu align=%llu types=%u", gs_trace::id(id),
				gs_trace::id(memReqs.size), gs_trace::id(memReqs.alignment), memReqs.memoryTypeBits);
			outMemReqs[id] = memReqs;
		}

		return true;
	}

	bool VulkanGraphLocalResourceManager::BindLateBuffer(uint64_t id)
	{
		auto const& local = m_LocalResources.at(id);
		ManagedGPUResource bound{};
		bound.localResource = &local;
		bound.storage = Storage::Single;
		bound.epoch = m_AliasingManager.Epoch();
		bound.memory = m_AliasingManager.GetPoolDeviceMemory();
		bound.allocation = m_AliasingManager.GetPoolAllocation();
		bound.memoryType = m_AliasingManager.GetPoolMemoryType();
		bound.base = m_AliasingManager.GetPoolBlockOffset();
		auto const capacity = m_AliasingManager.GetPoolCapacity();
		// This object has no Phase A entry. Query the object we will bind.
		try
		{
			if (!CreateAndBind(bound, capacity, m_AliasingManager.GetMappedPtr(), GetPhysicalDevice().getMemoryProperties()) ||
				!m_Resources.emplace(id, bound).second)
			{
				DestroyResource(bound, false);
				return false;
			}
			AliasedAllocation const appended{bound.allocation, m_AliasingManager.GetMappedPtr(),
				bound.aliasedOffset, bound.requirements.size, bound.memory};
			m_AliasingManager.UpdateAliasedAllocationForLateResource(id, appended, appended.size);
		}
		catch (...)
		{
			m_Resources.erase(id);
			DestroyResource(bound, false);
			throw;
		}
		RecordPlacement(bound);
		return true;
	}

	bool VulkanGraphLocalResourceManager::AllocateAliasedResources()
	{
		// Never reset or destroy pools that still back a previous execution.
		if (m_Ready || !m_Resources.empty() || m_AliasingManager.IsPoolAllocated()) return false;
		GetApp()->InitSubObj(&m_AliasingManager);

		try
		{
			if (PlanAndBind()) return true;
		}
		catch (...)
		{
			Release();
			throw;
		}
		Release();
		return false;
	}

	bool VulkanGraphLocalResourceManager::PlanAndBind()
	{
		GS_EVENT("place_begin mode=%u gran=%llu", unsigned(placement_probe::Current()), gs_trace::id(GetApp()->GetDeviceLimits().bufferImageGranularity));
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (placement_probe::traceBlocks)
		{
			if (!pool_rules::CheckBlockValues()) return false;
			std::printf("[block] values ok=1\n");
		}
		if (gs_trace::enabled() && gs_trace::execution == 1 && std::getenv("CASCADED_VK_PLACEMENT"))
		{
			placement::CheckValues();
			pool_rules::CheckValues();
		}
#endif
		VK_PLAN_AUDIT;
		// Phase A: Create temp resources to get real memory requirements
		castl::unordered_map<uint64_t, VkMemoryRequirements> realMemReqs;
		if (!PhaseA_CreateTempResourcesAndGetReqs(realMemReqs))
		{
			CA_LOG_ERR("VulkanGraphLocalResourceManager: Phase A failed");
			return false;
		}

		VK_PLAN_STAGE(3);
		if (!m_AliasingManager.PrepareRequirements(realMemReqs)) return false;
#if defined(CA_SHADER_LIFETIME_PROBES)
		castl::vector<uint64_t> placements;
		for (auto const& [id, resource] : m_LocalResources)
			if (resource.controlledPlacement)
				placements.push_back(id);
		std::sort(placements.begin(), placements.end(), [&](auto const a, auto const b)
		{
			auto const firstA = m_LocalResources.at(a).firstUseBatch;
			auto const firstB = m_LocalResources.at(b).firstUseBatch;
			return firstA == firstB ? a < b : firstA < firstB;
		});
		GS_EVENT("place_mode version=2 reserved=%u", unsigned(placements.size()));
#endif

		// The first request per group seeds its block. Unshareable objects
		// remain in the binding set but never enter the virtual history.
		uint32_t maxBatch = 0;
		for (auto const& [id, resource] : m_LocalResources)
			maxBatch = castl::max(maxBatch, resource.lastUseBatch);
		castl::vector<castl::vector<uint64_t>> newOnBatch(maxBatch + 1);
		for (auto const& [id, resource] : m_LocalResources)
			if (m_AliasingManager.Grouped(id))
				newOnBatch[resource.firstUseBatch].push_back(id);

		auto const created = m_AliasingManager.CreateVirtualBlocks(newOnBatch);
		if (created != VK_SUCCESS)
		{
			CA_LOG_ERR("Vulkan graph virtual block creation failed: {}", int(created));
			if (!pool_rules::Recoverable(created)) return false;
			m_AliasingManager.DestroyVirtualBlocks();
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (!placements.empty()) return false;
#endif
			goto FALLBACK_SINGLE_POOL;
		}
		{
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (!placements.empty() && !m_AliasingManager.ReserveBufferPlacements(placements, realMemReqs))
			{
				CA_LOG_ERR("VulkanGraphLocalResourceManager: Controlled buffer placement rejected");
				return false;
			}
#endif
			VK_PLAN_COUNT(virtualCalls);
			for (uint32_t batch = 0; batch <= maxBatch; ++batch)
			{
				// Recycle only after last use. Keep the other slots disjoint in
				// controlled layouts so constant reuse cannot serialize the control.
#if defined(CA_SHADER_LIFETIME_PROBES)
				if (placements.empty())
#endif
					m_AliasingManager.FreeResourcesUpToBatch(batch);

				// Allocate new resources for this batch
				for (uint64_t resourceId : newOnBatch[batch])
				{
					auto rit = realMemReqs.find(resourceId);
					if (rit == realMemReqs.end()) return false;

					auto lit = m_LocalResources.find(resourceId);
					if (lit == m_LocalResources.end()) return false;

					bool isBuffer = (lit->second.type == GraphLocalResource::Type::Buffer);
					uint64_t offset;
					uint32_t blockIdx;
#if defined(CA_SHADER_LIFETIME_PROBES)
					if (lit->second.controlledPlacement) continue;
					if (placement_probe::Current() == placement_probe::Virtual && m_AliasingManager.GetPersistentVirtualAllocs().size() == 1)
					{
						GS_EVENT("fault stage=%u", unsigned(placement_probe::Virtual));
						return false;
					}
#endif
					if (!m_AliasingManager.AllocResource(resourceId, rit->second.size, rit->second.alignment,
						lit->second.firstUseBatch, lit->second.lastUseBatch, isBuffer,
						offset, blockIdx))
					{
						// R4-9: abort the frame like the fallback path does — continuing leaves
						// the resource unbound (Phase B skips it), and downstream draws would
						// reference a null buffer/image (validation error / crash).
						CA_LOG_ERR("VulkanGraphLocalResourceManager: Virtual alloc failed for resource {}; aborting frame",
							resourceId);
						return false;
					}
				}
			}

			VK_PLAN_STAGE(4);
			// Phase 2: Commit physical memory
			auto const committed = m_AliasingManager.CommitVirtualAllocations();
			if (committed != VK_SUCCESS)
			{
				CA_LOG_ERR("Vulkan graph virtual block commit failed: {}", int(committed));
				if (!pool_rules::Recoverable(committed)) return false;
				m_AliasingManager.DestroyVirtualBlocks();
#if defined(CA_SHADER_LIFETIME_PROBES)
				if (!placements.empty()) return false;
#endif
				goto FALLBACK_SINGLE_POOL;
			}

			GS_EVENT("route path=1 persistent=%u", unsigned(m_AliasingManager.GetPersistentVirtualAllocs().size()));
			VK_PLAN_STAGE(5);
			return BindResourcesToPhysicalMemory(realMemReqs, true);
		}

	FALLBACK_SINGLE_POOL:
		VK_PLAN_STAGE(2);
		// Choose a host-visible pool covering the most eligible objects.
		// Unsupported and dedicated objects remain resource-aware VMA allocations.
		auto const props = GetPhysicalDevice().getMemoryProperties();
		castl::vector<uint64_t> accepted;
		uint32_t selected = UINT32_MAX;
		for (uint32_t type = 0; type < props.memoryTypeCount; ++type)
		{
			if (!(props.memoryTypes[type].propertyFlags & vk::MemoryPropertyFlagBits::eHostVisible)) continue;
			castl::vector<uint64_t> ids;
			for (auto const& [id, local] : m_LocalResources)
				if (m_AliasingManager.Grouped(id) && UseSinglePool(local.type == GraphLocalResource::Type::Buffer, realMemReqs.at(id).memoryTypeBits,
					1u << type, local.dedicated)) ids.push_back(id);
			bool const preferLocal = (props.memoryTypes[type].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal)
				&& selected != UINT32_MAX && !(props.memoryTypes[selected].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal);
			if (ids.size() > accepted.size() || (ids.size() == accepted.size() && preferLocal))
			{
				selected = type;
				accepted.swap(ids);
			}
		}
		if (!m_AliasingManager.PlanSinglePool(accepted, selected))
			return false;

		GS_EVENT("route path=2 persistent=%u", unsigned(m_AliasingManager.GetPersistentVirtualAllocs().size()));
		VK_PLAN_STAGE(5);
		return BindResourcesToPhysicalMemory(realMemReqs, false);
	}

	bool VulkanGraphLocalResourceManager::BindResourcesToPhysicalMemory(Requirements const& requirements, bool useVirtual)
	{
		// Preserve objects whose active virtual ranges have already expired.
		auto const props = GetPhysicalDevice().getMemoryProperties();
		auto const& history = m_AliasingManager.GetPersistentVirtualAllocs();
		if (useVirtual && history.size() != m_AliasingManager.GroupedCount()) return false;
		if (!m_Resources.empty()) return false;

		for (auto const& [id, local] : m_LocalResources)
		{
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (placement_probe::Current() == placement_probe::Bind && m_Resources.size() == 1)
			{
				GS_EVENT("fault stage=%u", unsigned(placement_probe::Bind));
				return false;
			}
#endif
			ManagedGPUResource bound{};
			bound.localResource = &local;
			bound.requirements = vk::MemoryRequirements(requirements.at(id));
			bound.epoch = m_AliasingManager.Epoch();
			uint64_t capacity = 0;
			void* mappedBase = nullptr;
			if (useVirtual && m_AliasingManager.Grouped(id))
			{
				auto const it = history.find(id);
				if (it == history.end() || it->second.size != bound.requirements.size) return false;
				auto const* pool = m_AliasingManager.GetBlockPool(it->second.blockIndex);
				if (!pool || pool->isBufferPool != (local.type == GraphLocalResource::Type::Buffer) ||
					bound.epoch != it->second.epoch || pool->epoch != bound.epoch ||
					pool->group != it->second.group || !pool->physicalAllocation ||
					it->second.offset > pool->peak || it->second.size > pool->peak - it->second.offset) return false;
				bound.storage = Storage::Virtual;
				bound.group = pool->group;
				bound.block = it->second.blockIndex;
				bound.aliasedOffset = it->second.offset;
				bound.allocation = pool->physicalAllocation;
				bound.memory = pool->deviceMemory;
				bound.memoryType = pool->memoryTypeIndex;
				bound.base = pool->blockOffset;
				capacity = pool->physicalSize;
				mappedBase = pool->mappedPtr;
			}
			else if (useVirtual)
				bound.storage = Storage::Standalone;
			else
			{
				auto const entry = m_AliasingManager.GetAliasedAllocation(id);
				if (entry.allocation)
				{
					if (entry.deviceMemory != m_AliasingManager.GetPoolDeviceMemory() ||
						entry.mappedPtr != m_AliasingManager.GetMappedPtr() ||
						entry.allocation != m_AliasingManager.GetPoolAllocation() || entry.size != bound.requirements.size)
						return false;
					bound.storage = Storage::Single;
					bound.aliasedOffset = entry.offset;
					bound.memory = entry.deviceMemory;
					bound.allocation = entry.allocation;
					bound.memoryType = m_AliasingManager.GetPoolMemoryType();
					bound.base = m_AliasingManager.GetPoolBlockOffset();
					capacity = m_AliasingManager.GetPoolCapacity();
					mappedBase = entry.mappedPtr;
				}
				else bound.storage = Storage::Standalone;
			}

			try
			{
				if (!CreateAndBind(bound, capacity, mappedBase, props) || !m_Resources.emplace(id, bound).second)
				{
					DestroyResource(bound, false);
					return false;
				}
			}
			catch (...)
			{
				// The table owns only earlier entries. This native object might
				// already be bound when the view or table insertion failed.
				DestroyResource(bound, false);
				throw;
			}
			RecordPlacement(bound);
		}
		m_Ready = true;
		return true;
	}

	bool VulkanGraphLocalResourceManager::CreateAndBind(ManagedGPUResource& bound, uint64_t capacity,
		void* mappedBase, vk::PhysicalDeviceMemoryProperties const& props)
	{
		auto const& local = *bound.localResource;
		auto const id = local.resourceId;
		bool const buffer = local.type == GraphLocalResource::Type::Buffer;
		auto device = GetDevice();
		auto& memory = GetApp()->GetMemoryManager();
		vk::BufferCreateInfo bi{};
		vk::ImageCreateInfo ii{};
		try
		{
			if (buffer)
			{
				FillBufferCreateInfo(local, bi);
				bound.buffer = device.createBuffer(bi);
				GS_EVENT("temp_create obj=%llu kind=1 res=%llu phase=2", gs_trace::id(id), gs_trace::id(static_cast<VkBuffer>(bound.buffer)));
			}
			else
			{
				FillImageCreateInfo(local, ii);
				bound.image = device.createImage(ii);
				GS_EVENT("temp_create obj=%llu kind=2 res=%llu phase=2", gs_trace::id(id), gs_trace::id(static_cast<VkImage>(bound.image)));
			}

			auto query = [&](unsigned phase) {
				return buffer ? QueryRequirement(device, bound.buffer, bi, id, phase)
				              : QueryRequirement(device, bound.image, ii, id, phase);
			};
			auto const raw = query(2);
			bool const late = !bound.requirements.size;
			if (late)
			{
				auto alignment = raw.memory.alignment;
				for (auto const& [otherId, other] : m_Resources)
					if (other.image && other.allocation == bound.allocation &&
						other.aliasedOffset + other.requirements.size == m_AliasingManager.GetTotalAliasedSize())
						alignment = std::max(alignment, GetApp()->GetDeviceLimits().bufferImageGranularity);
				if (!buffer || bound.storage != Storage::Single || raw.dedicated ||
					!pool_rules::Append(m_AliasingManager.GetTotalAliasedSize(), capacity, bound.base,
						raw.memory.size, alignment, bound.aliasedOffset)) return false;
				bound.requirements = raw.memory;
			}
			else if (raw.dedicated != local.driverDedicated || raw.memory != bound.requirements) return false;

#if defined(CA_SHADER_LIFETIME_PROBES)
			// Resource-aware VMA creation includes binding. Stop at the
			// corresponding boundary for either storage path.
			auto const injectBindFailure = [&] {
				if (placement_probe::blockFault != 2 || m_Resources.size() != 1) return false;
				std::printf("[block] fault mode=2\n");
				return true;
			};
#endif
			if (!bound.Pooled())
			{
#if defined(CA_SHADER_LIFETIME_PROBES)
				if (injectBindFailure()) return false;
#endif
				if (VerboseFrameLogsEnabled())
					CA_LOG_INFO("Vulkan graph standalone allocation ({})", StandaloneReason(buffer, local.dedicated));
				VmaAllocationCreateInfo create{};
				if (local.dedicated) create.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
				VmaAllocationInfo info{};
				if (buffer)
				{
					device.destroyBuffer(bound.buffer);
					GS_EVENT("discard obj=%llu res=%llu", gs_trace::id(id), gs_trace::id(static_cast<VkBuffer>(bound.buffer)));
					bound.buffer = nullptr;
					create.usage = VMA_MEMORY_USAGE_UNKNOWN;
					create.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
					create.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
					auto const& desc = local.bufferDesc;
					bool const overflow = GetApp()->MemoryStatistics().Enabled() && !gpu_memory::Product(desc.count, desc.stride);
					bound.allocation = memory.AllocateBuffer(bi, create, bound.buffer, &info, nullptr,
						gpu_memory::Purpose::Graph, overflow, local.logicalResource);
					if (!bound.allocation || !bound.buffer) return false;
					bound.mappedPtr = info.pMappedData;
				}
				else
				{
					device.destroyImage(bound.image);
					GS_EVENT("discard obj=%llu res=%llu", gs_trace::id(id), gs_trace::id(static_cast<VkImage>(bound.image)));
					bound.image = nullptr;
					create.usage = VMA_MEMORY_USAGE_AUTO;
					bound.allocation = memory.AllocateImage(ii, create, bound.image, &info, nullptr,
						gpu_memory::Purpose::Graph, local.logicalResource);
					if (!bound.allocation || !bound.image) return false;
				}
				auto const actual = query(3);
				if (actual.memory != raw.memory || actual.dedicated != raw.dedicated ||
					(local.dedicated && !memory.IsDedicated(bound.allocation))) return false;
				bound.base = info.offset;
				capacity = info.size;
				bound.memoryType = info.memoryType;
				bound.memory = info.deviceMemory;
			}

			bool const needsMapping = buffer || bound.storage == Storage::Single;
			if (!bound.allocation || !bound.memory || bound.memoryType >= props.memoryTypeCount ||
				!placement::Fits(bound.requirements, local.dedicated, bound.memoryType,
					static_cast<VkMemoryPropertyFlags>(props.memoryTypes[bound.memoryType].propertyFlags),
					bound.base, capacity, bound.aliasedOffset, needsMapping,
					bound.Pooled() ? mappedBase != nullptr : bound.mappedPtr != nullptr,
					!bound.Pooled() && local.dedicated)) return false;

			if (bound.storage == Storage::Single)
			{
				for (auto const& [otherId, other] : m_Resources)
				{
					if (other.memory == bound.memory &&
						!placement::Separated(other.BindOffset(), other.BindOffset() + other.requirements.size, bool(other.buffer),
							bound.BindOffset(), bound.BindOffset() + raw.memory.size, buffer, GetApp()->GetDeviceLimits().bufferImageGranularity))
						return false;
				}
			}
			if (bound.Pooled())
			{
				if (mappedBase) bound.mappedPtr = static_cast<uint8_t*>(mappedBase) + bound.aliasedOffset;
#if defined(CA_SHADER_LIFETIME_PROBES)
				if (injectBindFailure()) return false;
#endif
				if (buffer) device.bindBufferMemory(bound.buffer, bound.memory, bound.BindOffset());
				else device.bindImageMemory(bound.image, bound.memory, bound.BindOffset());
			}
			if (!buffer)
			{
				vk::ImageViewCreateInfo view{};
				view.image = bound.image;
				view.viewType = vulkan_texture_view::ToImageViewType(local.textureDesc.textureType, false);
				view.format = ii.format;
				view.subresourceRange.aspectMask = vulkan_texture_view::DefaultViewAspect(local.textureDesc.format);
				view.subresourceRange.levelCount = ii.mipLevels;
				view.subresourceRange.layerCount = ii.arrayLayers;
				bound.imageView = device.createImageView(view);
				IV_EVENT("native_image_view res=%llu view=%llu type=%u format=%u mip=%u mips=%u layer=%u layers=%u aspect=%u",
					gs_trace::id(static_cast<VkImage>(view.image)), gs_trace::id(static_cast<VkImageView>(bound.imageView)),
					unsigned(view.viewType), unsigned(view.format), view.subresourceRange.baseMipLevel, view.subresourceRange.levelCount,
					view.subresourceRange.baseArrayLayer, view.subresourceRange.layerCount, unsigned(VkImageAspectFlags(view.subresourceRange.aspectMask)));
			}
			return true;
		}
		catch (vk::DeviceLostError const&) { throw; }
		catch (vk::SystemError const& error)
		{
			CA_LOG_ERR("Vulkan graph binding failed for object {}: {}", id, error.what());
			return false;
		}
	}

	void VulkanGraphLocalResourceManager::RecordPlacement(ManagedGPUResource const& bound)
	{
		auto const& local = *bound.localResource;
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (bound.storage == Storage::Virtual)
			IV_EVENT("iv_bind epoch=%llu block=%u slot=%llu heap=%llu start=%llu size=%llu res=%llu",
				gs_trace::id(bound.epoch), bound.block, gs_trace::id(local.resourceId), gs_trace::id(bound.memory),
				gs_trace::id(bound.BindOffset()), gs_trace::id(bound.requirements.size),
				bound.buffer ? gs_trace::id(static_cast<VkBuffer>(bound.buffer)) : gs_trace::id(static_cast<VkImage>(bound.image)));
		if (placement_probe::traceBlocks)
		{
			auto const obj = bound.buffer ? gs_trace::id(static_cast<VkBuffer>(bound.buffer))
				: gs_trace::id(static_cast<VkImage>(bound.image));
			if (!bound.Pooled())
			{
				VmaAllocationInfo info{};
				GetApp()->GetMemoryManager().GetAllocationInfo(bound.allocation, &info);
				std::printf("[block] %s obj=%llu bytes=%llu buffer=%u\n",
					GetApp()->GetMemoryManager().IsDedicated(bound.allocation) ? "dedicated" : "standalone",
					obj, gs_trace::id(info.size), unsigned(bool(bound.buffer)));
			}
			else if (bound.storage == Storage::Virtual)
			{
				bool const sampled = bound.image && (GetTextureImageUsage(local.textureAccess) & vk::ImageUsageFlagBits::eSampled);
				std::printf("[block] bind epoch=%llu group=%u block=%u memory=%llu base=%llu offset=%llu size=%llu align=%llu obj=%llu buffer=%u first=%u last=%u sampled=%u\n",
					gs_trace::id(bound.epoch), bound.group, bound.block, gs_trace::id(bound.memory), gs_trace::id(bound.base),
					gs_trace::id(bound.aliasedOffset), gs_trace::id(bound.requirements.size), gs_trace::id(bound.requirements.alignment),
					obj, unsigned(bool(bound.buffer)), local.firstUseBatch, local.lastUseBatch, unsigned(sampled));
			}
		}
		if (gs_trace::enabled())
		{
			auto const reason = bound.Pooled() ? 0u : local.dedicated ? 3u : placement_probe::Isolate(bool(bound.buffer)) ? 1u : 2u;
			TracePlacement(bound, bound.allocation, unsigned(bound.storage), reason);
			GS_EVENT("effective obj=%llu res=%llu alloc=%llu heap=%llu base=%llu offset=%llu size=%llu path=%u first=%u last=%u",
				gs_trace::id(local.resourceId), bound.buffer ? gs_trace::id(static_cast<VkBuffer>(bound.buffer))
					: gs_trace::id(static_cast<VkImage>(bound.image)), gs_trace::id(bound.allocation),
				gs_trace::id(bound.memory), gs_trace::id(bound.base), gs_trace::id(bound.aliasedOffset),
				gs_trace::id(bound.requirements.size), unsigned(bound.storage), local.firstUseBatch, local.lastUseBatch);
			TraceBinding(bound, bound.memory, bound.BindOffset(), bound.requirements.size, bound.Pooled());
		}
#endif
		if (bound.Pooled())
			RecordAliasBinding(local, bound.allocation, bound.memoryType, bound.aliasedOffset, bound.requirements);
	}

	void VulkanGraphLocalResourceManager::RecordAliasBinding(GraphLocalResource const& resource,
		VmaAllocation allocation, uint32_t memoryType, uint64_t offset, vk::MemoryRequirements const& requirements) noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return;
		bool const logical = resource.logicalResource;
		bool const buffer = logical && resource.type == GraphLocalResource::Type::Buffer;
		auto const requested = buffer ? gpu_memory::Product(resource.bufferDesc.count, resource.bufferDesc.stride)
			: std::nullopt;
		auto& count = logical ? m_AliasStatistics.aliasUnknown : m_AliasStatistics.aliasUnreferenced;
		if (!gpu_memory::Add(m_AliasStatistics.aliasBindings, 1) ||
			!(requested ? gpu_memory::Add(m_AliasStatistics.aliasRequested, *requested) : gpu_memory::Add(count, 1)))
		{
			stats.Fail();
			return;
		}

		try
		{
			m_AliasReceipts.push_back(GetApp()->GetMemoryManager().TrackAliasBinding(memoryType, requested,
				requirements.alignment, buffer && !requested, logical));
			if (!logical) return;

			uint64_t end = offset;
			if (!allocation || !gpu_memory::Add(end, requirements.size))
			{
				stats.Fail();
				return;
			}
			if (!m_AliasRanges) m_AliasRanges.emplace();
			auto& ranges = (*m_AliasRanges)[allocation];
			auto overlap = ranges.lower_bound(offset);
			if (overlap != ranges.begin())
			{
				auto const previous = std::prev(overlap);
				if (previous->second > offset) overlap = previous;
			}
			if (overlap != ranges.end() && overlap->first < end)
			{
				if (!gpu_memory::Add(m_AliasStatistics.aliasReusedBindings, 1))
					stats.Fail();
				offset = std::min(offset, overlap->first);
				do
				{
					end = std::max(end, overlap->second);
					overlap = ranges.erase(overlap);
				} while (overlap != ranges.end() && overlap->first < end);
			}
			ranges.emplace_hint(overlap, offset, end);
		}
		catch (...)
		{
			stats.Fail();
		}
	}

	gpu_memory::Cycle VulkanGraphLocalResourceManager::CaptureAliasStatistics() const noexcept
	{
		auto result = m_AliasStatistics;
		m_AliasingManager.CaptureMemoryTotals(result);
		return result;
	}

	castl::unordered_map<uint64_t, ManagedGPUResource> const& VulkanGraphLocalResourceManager::GetPlacements() const
	{
		if (!m_Ready) throw std::logic_error("Incomplete Vulkan graph placement");
		return m_Resources;
	}

	uint64_t VulkanGraphLocalResourceManager::GetTotalMemoryUsed() const
	{
		if (!m_Ready) return 0;
		// Charge each actual allocation once, regardless of virtual reuse.
		std::map<VmaAllocation, uint64_t> used;
		for (auto const& [id, resource] : m_Resources)
		{
			auto& end = used[resource.allocation];
			end = std::max(end, resource.aliasedOffset + resource.requirements.size);
		}
		uint64_t total = 0;
		for (auto const& [allocation, end] : used)
			if (!gpu_memory::Add(total, end)) throw std::overflow_error("Vulkan graph memory total");
		return total;
	}

	ManagedGPUResource const* VulkanGraphLocalResourceManager::GetResource(uint64_t resourceId) const
	{
		if (!m_Ready) return nullptr;
		auto it = m_Resources.find(resourceId);
		if (it != m_Resources.end())
		{
			return &it->second;
		}
		return nullptr;
	}

	vk::Buffer VulkanGraphLocalResourceManager::GetBuffer(uint64_t resourceId) const
	{
		auto* resource = GetResource(resourceId);
		return resource ? resource->buffer : nullptr;
	}

	vk::Image VulkanGraphLocalResourceManager::GetTexture(uint64_t resourceId) const
	{
		auto* resource = GetResource(resourceId);
		return resource ? resource->image : nullptr;
	}

	vk::ImageView VulkanGraphLocalResourceManager::GetTextureView(uint64_t resourceId) const
	{
		auto* resource = GetResource(resourceId);
		return resource ? resource->imageView : nullptr;
	}

	void VulkanGraphLocalResourceManager::DestroyResource(ManagedGPUResource& resource, bool completed)
	{
		auto device = GetDevice();
		auto& memory = GetApp()->GetMemoryManager();
		for (auto const& [viewKey, derivedView] : resource.derivedViews)
		{
			if (derivedView)
			{
				device.destroyImageView(derivedView);
				GS_EVENT("view_destroy view=%llu local=1", gs_trace::id(static_cast<VkImageView>(derivedView)));
			}
		}
		resource.derivedViews.clear();
		if (resource.imageView)
		{
			device.destroyImageView(resource.imageView);
			GS_EVENT("view_destroy view=%llu local=1", gs_trace::id(static_cast<VkImageView>(resource.imageView)));
		}
		if (resource.buffer)
		{
			if (resource.Pooled() || !resource.allocation) device.destroyBuffer(resource.buffer);
			else memory.FreeBuffer(resource.buffer, resource.allocation);
		}
		if (resource.image)
		{
			if (resource.Pooled() || !resource.allocation) device.destroyImage(resource.image);
			else memory.FreeImage(resource.image, resource.allocation);
		}
		if (completed)
			GS_EVENT("free res=%llu obj=%llu kind=%u ownerg=%llu",
				resource.buffer ? gs_trace::id(static_cast<VkBuffer>(resource.buffer)) : gs_trace::id(static_cast<VkImage>(resource.image)),
				gs_trace::id(resource.localResource->resourceId), resource.buffer ? 1u : 2u, gs_trace::id(resource.localResource->graphOwner));
	}

	void VulkanGraphLocalResourceManager::ReleaseAllResources()
	{
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		for (auto& [id, resource] : m_Resources)
			DestroyResource(resource, true);

		m_AliasingManager.ResetVirtualBlocks();
		m_Resources.clear();
		m_AliasReceipts.clear();
		m_AliasRanges.reset();
		m_AliasStatistics = {};
		m_LocalResources.clear();
		m_BufferHandleToResource.clear();
		m_TextureHandleToResource.clear();
		m_AliasingManager.FreeAliasedPool();
		m_Ready = false;

		if (VerboseFrameLogsEnabled())
			CA_LOG_INFO("VulkanGraphLocalResourceManager: Released all resources");
	}

	void VulkanGraphLocalResourceManager::RegisterBufferHandle(BufferHandle const& handle, uint64_t resourceId)
	{
		if (!handle.IsIntternal() || !m_BufferHandleToResource.emplace(handle, resourceId).second)
			throw std::logic_error("Invalid or duplicate Vulkan graph buffer");
		IV_EVENT("graph_handle kind=1 handle=%llu obj=%llu", gs_trace::id(handle.GetKey().GetHash()), gs_trace::id(resourceId));
	}

	void VulkanGraphLocalResourceManager::RegisterTextureHandle(ImageHandle const& handle, uint64_t resourceId)
	{
		if (!handle.IsIntternal() || !m_TextureHandleToResource.emplace(handle, resourceId).second)
			throw std::logic_error("Invalid or duplicate Vulkan graph image");
		IV_EVENT("graph_handle kind=2 handle=%llu obj=%llu", gs_trace::id(handle.GetKey().GetHash()), gs_trace::id(resourceId));
	}

	uint64_t VulkanGraphLocalResourceManager::GetBufferHandleToResource(BufferHandle const& handle) const
	{
		auto it = m_BufferHandleToResource.find(handle);
		return (it != m_BufferHandleToResource.end()) ? it->second : 0;
	}

	vk::DeviceSize VulkanGraphLocalResourceManager::GetBufferSize(BufferHandle const& handle) const
	{
		if (auto const id = GetBufferHandleToResource(handle))
		{
			auto const resource = m_LocalResources.find(id);
			return resource != m_LocalResources.end() && resource->second.type == GraphLocalResource::Type::Buffer
				? resource->second.bufferDesc.SizeInByte() : 0;
		}
		if (handle.GetType() == BufferHandle::BufferType::External)
		{
			auto const* buffer = handle.GetBufferPtr<VulkanBuffer>();
			return buffer ? buffer->GetDescriptor().SizeInByte() : 0;
		}
		return 0;
	}

	vk::Buffer VulkanGraphLocalResourceManager::GetBuffer(BufferHandle const& handle) const
	{
		if (!handle.IsValid())
			return nullptr;

		// First check if we have a registered local resource
		auto it = m_BufferHandleToResource.find(handle);
		if (it != m_BufferHandleToResource.end())
		{
			return GetBuffer(it->second);
		}

		// Fall back to external buffer
		switch (handle.GetType())
		{
		case BufferHandle::BufferType::External:
		{
			VulkanBuffer const* pBuffer = handle.GetBufferPtr<VulkanBuffer>();
			if (pBuffer)
			{
				return pBuffer->GetBuffer();
			}
			break;
		}
		case BufferHandle::BufferType::Internal:
			// Internal buffers should be registered
			CA_LOG_WARN("VulkanGraphLocalResourceManager: Internal buffer not registered");
			break;
		}

		return nullptr;
	}

	vk::Image VulkanGraphLocalResourceManager::GetTexture(ImageHandle const& handle) const
	{
		if (!handle.IsValid())
			return nullptr;

		// First check if we have a registered local resource
		auto it = m_TextureHandleToResource.find(handle);
		if (it != m_TextureHandleToResource.end())
		{
			return GetTexture(it->second);
		}

		// Fall back to external texture or backbuffer
		switch (handle.GetType())
		{
		case ImageHandle::ImageType::External:
		{
			VulkanTexture const* pTexture = handle.GetTexturePtr<VulkanTexture>();
			if (pTexture)
			{
				return pTexture->GetImage();
			}
			break;
		}
		case ImageHandle::ImageType::Backbuffer:
		{
			VulkanWindowHandle const* pWindow = handle.GetWindowPtr<VulkanWindowHandle>();
			if (pWindow)
			{
				return pWindow->GetCurrentImage();
			}
			break;
		}
		case ImageHandle::ImageType::Internal:
			// Internal textures should be registered
			CA_LOG_WARN("VulkanGraphLocalResourceManager: Internal texture not registered");
			break;
		}

		return nullptr;
	}

	vk::ImageView VulkanGraphLocalResourceManager::GetTextureView(ImageHandle const& handle) const
	{
		// fix-imgui-font-whitebox D1: handle-only callers (validation / deterministic checks) resolve
		// an identity view; the swizzle-carrying overload is what descriptor bind time actually uses.
		return GetTextureView(handle, GPUTextureView::Create());
	}

	vk::ImageView VulkanGraphLocalResourceManager::GetTextureView(ImageHandle const& handle, GPUTextureView const& view, bool isUAV) const
	{
		if (!handle.IsValid())
			return nullptr;

		// First check if we have a registered local resource
		auto it = m_TextureHandleToResource.find(handle);
		if (it != m_TextureHandleToResource.end())
		{
			auto const* resource = GetResource(it->second);
			if (!resource || !resource->image || !resource->imageView || !resource->localResource)
				return nullptr;
			auto const& desc = resource->localResource->textureDesc;
			vulkan_texture_view::NormalizedImageView norm{};
			std::string err;
			if (!vulkan_texture_view::NormalizeView(desc, view, isUAV,
				GetApp()->SupportsSlicedVolumeViews(), norm, &err))
			{
				CA_LOG_ERR("VulkanGraphLocalResourceManager: rejected local image view ({})", err);
				return nullptr;
			}
			if (norm.isDefaultFullRange)
				return resource->imageView;

			auto found = resource->derivedViews.find(norm.key);
			if (found != resource->derivedViews.end())
				return found->second;

			auto const vkFormat = VulkanTexture::ConvertFormat(desc.format);
			vk::ImageView derived = vulkan_texture_view::CreateImageView(
				GetDevice(), resource->image, vkFormat, norm.key);
			resource->derivedViews.emplace(norm.key, derived);
			IV_EVENT("native_image_view res=%llu view=%llu type=%u format=%u mip=%u mips=%u layer=%u layers=%u aspect=%u",
				gs_trace::id(static_cast<VkImage>(resource->image)), gs_trace::id(static_cast<VkImageView>(derived)),
				unsigned(norm.key.viewType), unsigned(vkFormat), norm.key.baseMip, norm.key.levelCount,
				norm.key.baseLayer, norm.key.layerCount, unsigned(VkImageAspectFlags(norm.key.aspect)));
			return derived;
		}

		// Fall back to external texture or backbuffer
		switch (handle.GetType())
		{
		case ImageHandle::ImageType::External:
		{
			VulkanTexture const* pTexture = handle.GetTexturePtr<VulkanTexture>();
			if (pTexture)
			{
				return pTexture->GetOrCreateImageView(view, isUAV);
			}
			break;
		}
		case ImageHandle::ImageType::Backbuffer:
		{
			VulkanWindowHandle const* pWindow = handle.GetWindowPtr<VulkanWindowHandle>();
			if (pWindow)
			{
				return pWindow->GetCurrentImageView();
			}
			break;
		}
		case ImageHandle::ImageType::Internal:
			// Internal textures should be registered
			CA_LOG_WARN("VulkanGraphLocalResourceManager: Internal texture view not registered");
			break;
		}

		return nullptr;
	}
}
