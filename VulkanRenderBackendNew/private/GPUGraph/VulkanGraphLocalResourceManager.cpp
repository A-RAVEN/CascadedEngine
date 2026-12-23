#include <ResourceManagement/VulkanPlacementRules.h>
#include <ResourceManagement/VulkanPlacementProbe.h>
#include "../../../Tools/GpuSyncTrace.h"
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

	static vk::ImageAspectFlags GetImageAspectMask(ETextureFormat format)
	{
		// F41: SINGLE aspect bit — the created view is the only view for the resource and
		// is bound directly by sampled descriptors; a DEPTH|STENCIL combined view violates
		// VUID-VkDescriptorImageInfo-imageView-01976 (depth/stencil image views used in
		// descriptors must have a single aspect). Consequence: stencil access via this
		// view is unavailable (a dedicated stencil view would be needed for that).
		if (FormatHasStencil(format))
			return vk::ImageAspectFlagBits::eDepth;
		if (FormatHasDepth(format))
			return vk::ImageAspectFlagBits::eDepth;
		return vk::ImageAspectFlagBits::eColor;
	}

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
		for (uint32_t mip = 0; mip < desc.mipLevels; ++mip)
		{
			uint32_t mipW = castl::max(1u, w >> mip);
			uint32_t mipH = castl::max(1u, h >> mip);
			if (IsCompressedFormat(desc.format))
			{
				mipW = (mipW + 3) / 4;
				mipH = (mipH + 3) / 4;
			}
			totalSize += mipW * mipH * blockSize;
		}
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
		return !dedicated && (types & poolBit) != 0;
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
		imageInfo.flags = vk::ImageCreateFlagBits::eAlias;
		imageInfo.imageType = vk::ImageType::e2D;
		imageInfo.format = VulkanTexture::ConvertFormat(resource.textureDesc.format);
		imageInfo.extent.width = resource.textureDesc.width;
		imageInfo.extent.height = resource.textureDesc.height;
		imageInfo.extent.depth = 1;
		imageInfo.mipLevels = resource.textureDesc.mipLevels;
		imageInfo.arrayLayers = resource.textureDesc.layers;
		imageInfo.samples = vk::SampleCountFlagBits::e1;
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
		m_TotalMemoryUsed = 0;
		CA_LOG_INFO("VulkanGraphLocalResourceManager initialized");
	}

	void VulkanGraphLocalResourceManager::Release()
	{
		ReleaseAllResources();
		m_AliasingManager.Release();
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

		// If aliased pool is already allocated, bind immediately
		if (m_AliasingManager.IsPoolAllocated())
		{
			if (!BindBufferToAliasedPool(id, m_AliasingManager.GetPoolDeviceMemory(), m_AliasingManager.GetMappedPtr()))
			{
				CA_LOG_WARN("VulkanGraphLocalResourceManager: AddBuffer failed to bind to aliased pool, resource {} may be unbound", id);
			}
		}
		// Otherwise: AllocateAliasedResources() will handle binding in Phase B

		return id;
	}

	uint64_t VulkanGraphLocalResourceManager::RegisterTemporaryTexture(GPUTextureDescriptor const& desc,
		ETextureAccessTypeFlags access, uint32_t batchIndex, bool logicalResource)
	{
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
				catch (vk::SystemError const& e)
				{
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Phase A failed to create temp buffer: {}", e.what());
					return false;
				}

				auto const query = QueryRequirement(device, tempBuffer, bufferInfo, id, 1);
				auto const& vkMemReqs = query.memory;
				localResource.dedicated = query.dedicated;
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
				catch (vk::SystemError const& e)
				{
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Phase A failed to create temp image: {}", e.what());
					return false;
				}

				auto const query = QueryRequirement(device, tempImage, imageInfo, id, 1);
				auto const& vkMemReqs = query.memory;
				localResource.dedicated = query.dedicated;
				memReqs.alignment = vkMemReqs.alignment;
				memReqs.size = vkMemReqs.size;
				memReqs.memoryTypeBits = vkMemReqs.memoryTypeBits;

				device.destroyImage(tempImage);
				GS_EVENT("temp_destroy obj=%llu kind=2 res=%llu", gs_trace::id(id), gs_trace::id(static_cast<VkImage>(tempImage)));
			}

			GS_EVENT("requirements obj=%llu size=%llu align=%llu types=%u", gs_trace::id(id),
				gs_trace::id(memReqs.size), gs_trace::id(memReqs.alignment), memReqs.memoryTypeBits);
			outMemReqs[id] = memReqs;
		}

		return true;
	}

	bool VulkanGraphLocalResourceManager::BindBufferToAliasedPool(uint64_t id, VkDeviceMemory deviceMemory, void* poolMappedPtr)
	{
		auto it = m_LocalResources.find(id);
		if (it == m_LocalResources.end())
			return false;

		auto const& localResource = it->second;
		auto aliasedAlloc = m_AliasingManager.GetAliasedAllocation(id);
		auto device = GetDevice();

		ManagedGPUResource managed{};
		managed.localResource = &localResource;

		vk::BufferCreateInfo bufferInfo{};
		FillBufferCreateInfo(localResource, bufferInfo);

		vk::Buffer rawBuffer;
		try
		{
			rawBuffer = device.createBuffer(bufferInfo, nullptr);
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to create buffer for aliased binding: {}", e.what());
			return false;
		}

		// Get real alignment and compute aligned offset
		auto const lateQuery = QueryRequirement(device, rawBuffer, bufferInfo, id, 2);
		auto const& vkMemReqs = lateQuery.memory;

		// Fix F1: if resource was added after pool allocation (size==0 → not in plan),
		// append to end of pool rather than silently binding at offset 0.
		uint64_t alignedOffset;
		if (aliasedAlloc.size == 0)
		{
			// New resource — place after all planned resources
			uint64_t totalAliasedSize = m_AliasingManager.GetTotalAliasedSize();
			alignedOffset = (totalAliasedSize + vkMemReqs.alignment - 1) & ~(vkMemReqs.alignment - 1);

			// F39: reject out-of-range bindings BEFORE growing the plan. The pool was
			// allocated for totalAliasedSize bytes; binding past it writes to an invalid
			// GPU address (crash candidate). Check against the PRE-growth size —
			// UpdateAliasedAllocationForLateResource below grows the tracked size to
			// exactly alignedOffset+size, which would make this check always pass.
			if (alignedOffset > totalAliasedSize || vkMemReqs.size > totalAliasedSize - alignedOffset || alignedOffset < totalAliasedSize)
			{
				CA_LOG_ERR("VulkanGraphLocalResourceManager: Buffer offset {} + size {} exceeds aliased pool size {}; refusing to bind",
					alignedOffset, vkMemReqs.size, totalAliasedSize);
				device.destroyBuffer(rawBuffer);
				return false;
			}

			// Update the aliasing plan so this resource's offset is tracked
			AliasedAllocation newAlloc{};
			newAlloc.offset = alignedOffset;
			newAlloc.size = vkMemReqs.size;
			newAlloc.allocation = m_AliasingManager.IsPoolAllocated() ? m_AliasingManager.GetAliasedAllocation(id).allocation : VK_NULL_HANDLE;
			newAlloc.mappedPtr = poolMappedPtr ? static_cast<uint8_t*>(poolMappedPtr) + alignedOffset : nullptr;
			// Update via the internal map — RegisterLateResource exposes the offset tracking
			m_AliasingManager.UpdateAliasedAllocationForLateResource(id, newAlloc, vkMemReqs.size);
		}
		else
		{
			// Planned resources: offset comes from the aliasing plan (≤ pool size by
			// construction; VMA guarantees the block covers blockOffset+poolSize).
			alignedOffset = (aliasedAlloc.offset + vkMemReqs.alignment - 1) & ~(vkMemReqs.alignment - 1);
		}

		// R5-6: VUID-vkBindBufferMemory-memory-01035 — the pool's memory type must be in
		// the buffer's memoryTypeBits (mirrors the Phase B / Route A checks).
		auto const type = m_AliasingManager.GetPoolMemoryType();
		auto const properties = GetPhysicalDevice().getMemoryProperties();
		if (type >= properties.memoryTypeCount || !placement::Fits(vkMemReqs, lateQuery.dedicated, type,
			static_cast<VkMemoryPropertyFlags>(properties.memoryTypes[type].propertyFlags),
			m_AliasingManager.GetPoolBlockOffset(), m_AliasingManager.GetTotalAliasedSize(),
			alignedOffset, true, poolMappedPtr != nullptr))
		{
			CA_LOG_ERR("VulkanGraphLocalResourceManager: Late buffer memory type {} incompatible "
				"(memoryTypeBits={:#x}); refusing to bind", m_AliasingManager.GetPoolMemoryType(), vkMemReqs.memoryTypeBits);
			device.destroyBuffer(rawBuffer);
			return false;
		}

		vk::DeviceMemory dm{ deviceMemory };
		// F16a: GPU-side binding must include the pool's block offset (the pool allocation
		// may start mid-block); CPU-side mappedPtr = poolMappedPtr + alignedOffset already
		// includes it, keeping CPU/GPU views consistent.
		uint64_t gpuBindOffset = alignedOffset + m_AliasingManager.GetPoolBlockOffset();
		try { device.bindBufferMemory(rawBuffer, dm, gpuBindOffset); }
		catch (vk::SystemError const& e) {
			CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to bind late buffer memory: {}", e.what());
			device.destroyBuffer(rawBuffer);
			return false;
		}

		managed.buffer = rawBuffer;
		managed.aliasedOffset = alignedOffset;
		managed.mappedPtr = poolMappedPtr
			? static_cast<uint8_t*>(poolMappedPtr) + alignedOffset
			: nullptr;

		m_Resources[id] = managed;
#if defined(CA_SHADER_LIFETIME_PROBES)
		TraceBinding(managed, static_cast<VkDeviceMemory>(dm), gpuBindOffset, vkMemReqs.size, true);
#endif
		RecordAliasBinding(localResource, m_AliasingManager.GetPoolAllocation(), m_AliasingManager.GetPoolMemoryType(),
			alignedOffset, vkMemReqs);
		m_TotalMemoryUsed += bufferInfo.size;
		return true;
	}

	bool VulkanGraphLocalResourceManager::AllocateAliasedResources()
	{
		// Propagate App pointer to aliasing manager child
		GetApp()->InitSubObj(&m_AliasingManager);

		GS_EVENT("place_begin mode=%u gran=%llu", unsigned(placement_probe::Current()), gs_trace::id(GetApp()->GetDeviceLimits().bufferImageGranularity));
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (gs_trace::enabled() && gs_trace::execution == 1 && std::getenv("CASCADED_VK_PLACEMENT"))
			placement::CheckValues();
#endif
		// Step 1: Initial analysis with estimated sizes
		m_AliasingManager.AnalyzeAndPlanAliasing();

		// Phase A: Create temp resources to get real memory requirements
		castl::unordered_map<uint64_t, VkMemoryRequirements> realMemReqs;
		if (!PhaseA_CreateTempResourcesAndGetReqs(realMemReqs))
		{
			CA_LOG_ERR("VulkanGraphLocalResourceManager: Phase A failed");
			return false;
		}

		// Replan with real alignment and size from hardware
		m_AliasingManager.ReplanWithRealAlignment(realMemReqs);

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

		// Required dedicated objects must reach VMA's resource-aware API.
		for (auto const& [id, local] : m_LocalResources)
			if (local.dedicated)
			{
#if defined(CA_SHADER_LIFETIME_PROBES)
				if (!placements.empty()) return false;
#endif
				m_AliasingManager.DestroyVirtualBlocks();
				goto FALLBACK_SINGLE_POOL;
			}

		// === Try VirtualBlock two-phase path first (D3D12-equivalent aliasing) ===
		// Create VirtualBlocks on first frame; subsequent frames reuse via ResetVirtualBlocks
		if (!m_AliasingManager.GetBlockPool(0))
		{
			if (!m_AliasingManager.CreateVirtualBlocks())
				{
					m_AliasingManager.DestroyVirtualBlocks();
#if defined(CA_SHADER_LIFETIME_PROBES)
					if (!placements.empty()) return false;
#endif
					goto FALLBACK_SINGLE_POOL;
				}
		}
		else
		{
			m_AliasingManager.ResetVirtualBlocks();
		}
		{
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (!placements.empty() && !m_AliasingManager.ReserveBufferPlacements(placements, realMemReqs))
			{
				CA_LOG_ERR("VulkanGraphLocalResourceManager: Controlled buffer placement rejected");
				return false;
			}
#endif
			// Phase 1: Per-batch virtual allocation — aliasing core
			uint32_t maxBatch = 0;
			for (auto const& [id, resource] : m_LocalResources)
			{
				if (resource.lastUseBatch > maxBatch) maxBatch = resource.lastUseBatch;
			}

			// Build per-batch registry from lifetime data
			castl::vector<castl::vector<uint64_t>> newOnBatch(maxBatch + 1);
			castl::vector<castl::vector<uint64_t>> dyingAfterBatch(maxBatch + 1);

			for (auto const& [id, resource] : m_LocalResources)
			{
#if defined(CA_SHADER_LIFETIME_PROBES)
				if (resource.controlledPlacement) continue;
#endif
				newOnBatch[resource.firstUseBatch].push_back(id);
				dyingAfterBatch[resource.lastUseBatch].push_back(id);
			}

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

			// Phase 2: Commit physical memory
			if (!m_AliasingManager.CommitVirtualAllocations())
			{
				CA_LOG_ERR("VulkanGraphLocalResourceManager: VirtualBlock commit failed, falling back to single-pool path");
				m_AliasingManager.DestroyVirtualBlocks();
#if defined(CA_SHADER_LIFETIME_PROBES)
				if (!placements.empty()) return false;
#endif
				goto FALLBACK_SINGLE_POOL;
			}

			GS_EVENT("route path=1 persistent=%u", unsigned(m_AliasingManager.GetPersistentVirtualAllocs().size()));
			// Phase B: Bind resources to committed physical memory using virtual offsets
			if (!BindResourcesToPhysicalMemory())
			{
				CA_LOG_ERR("VulkanGraphLocalResourceManager: Physical binding failed");
				return false;
			}

			CA_LOG_INFO("VulkanGraphLocalResourceManager: Allocated {} resources via VirtualBlock aliasing"
				, m_Resources.size());
			return true;
		}

	FALLBACK_SINGLE_POOL:

		// === Existing single-pool path (fallback / incremental adoption) ===

		// Step 2: Allocate pool with corrected total size
		if (!m_AliasingManager.AllocateAliasedPool(m_AliasingManager.GetTotalAliasedSize()))
		{
			CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to allocate aliased pool");
			return false;
		}

		GS_EVENT("route path=2 persistent=%u", unsigned(m_AliasingManager.GetPersistentVirtualAllocs().size()));
		// Fixup allocations after pool allocation
		m_AliasingManager.UpdateAliasedAllocationsMap();

		// Get shared pool resources
		VkDeviceMemory deviceMemory = m_AliasingManager.GetPoolDeviceMemory();
		void* poolMappedPtr = m_AliasingManager.GetMappedPtr();
		auto device = GetDevice();

		// Phase B: Create real resources bound to aliased pool
		vk::DeviceMemory dm{ deviceMemory };
		uint32_t poolMemTypeBit = 1u << m_AliasingManager.GetPoolMemoryType();

		// The legacy path has no virtual handoff table. Never submit overlapping
		// placements here, including granularity conflicts between buffers and images.
		struct Range { uint64_t begin, end; GraphLocalResource::Type type; };
		castl::vector<Range> ranges;
		auto const base = m_AliasingManager.GetPoolBlockOffset();
		auto const capacity = m_AliasingManager.GetTotalAliasedSize();
		auto const memoryType = m_AliasingManager.GetPoolMemoryType();
		auto const poolProps = GetPhysicalDevice().getMemoryProperties().memoryTypes[memoryType].propertyFlags;
		if (capacity > UINT64_MAX - base) return false;
		for (auto const& [id, local] : m_LocalResources)
		{
			auto const alloc = m_AliasingManager.GetAliasedAllocation(id);
			auto const& req = realMemReqs.at(id);
			if (!UseSinglePool(local.type == GraphLocalResource::Type::Buffer, req.memoryTypeBits, poolMemTypeBit, local.dedicated)) continue;
			if (!placement::Fits(req, local.dedicated, memoryType, static_cast<VkMemoryPropertyFlags>(poolProps),
				base, capacity, alloc.offset, true, poolMappedPtr != nullptr) || alloc.offset % req.alignment)
				return false;
			ranges.push_back({base + alloc.offset, base + alloc.offset + req.size, local.type});
		}
		std::sort(ranges.begin(), ranges.end(), [](Range a, Range b) { return a.begin < b.begin; });
		auto const granularity = GetApp()->GetDeviceLimits().bufferImageGranularity;
		for (size_t i = 1; i < ranges.size(); ++i)
		{
			auto const& a = ranges[i - 1];
			auto const& b = ranges[i];
			if (!placement::Separated(a.begin, a.end, a.type == GraphLocalResource::Type::Buffer,
				b.begin, b.end, b.type == GraphLocalResource::Type::Buffer, granularity))
			{
				CA_LOG_ERR("Unsafe Vulkan single-pool placement");
				return false;
			}
		}

		for (auto const& [id, localResource] : m_LocalResources)
		{
			ManagedGPUResource managed{};
			managed.localResource = &localResource;
			vk::MemoryRequirements aliasRequirements{};

			auto aliasedAlloc = m_AliasingManager.GetAliasedAllocation(id);

			if (localResource.type == GraphLocalResource::Type::Buffer)
			{
				vk::BufferCreateInfo bufferInfo{};
				FillBufferCreateInfo(localResource, bufferInfo);

				vk::Buffer rawBuffer;
				try
				{
					rawBuffer = device.createBuffer(bufferInfo, nullptr);
					GS_EVENT("temp_create obj=%llu kind=1 res=%llu phase=2", gs_trace::id(id), gs_trace::id(static_cast<VkBuffer>(rawBuffer)));
				}
				catch (vk::SystemError const& e) {
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to create buffer: {}", e.what());
					return false;
				}

				auto const query = QueryRequirement(device, rawBuffer, bufferInfo, id, 2);
				auto const& vkMemReqs = query.memory;
				if (query.dedicated != localResource.dedicated || !(vkMemReqs == vk::MemoryRequirements(realMemReqs.at(id))))
				{
					device.destroyBuffer(rawBuffer);
					CA_LOG_ERR("Vulkan fallback requirements changed for object {}", id);
					return false;
				}
				uint64_t const alignedOffset = aliasedAlloc.offset;

				// --- Route A: Aliased pool binding (if memory type compatible) ---
				if (UseSinglePool(true, vkMemReqs.memoryTypeBits, poolMemTypeBit, query.dedicated))
				{
					// F16a (unified): aliasedAlloc.offset is the IN-POOL offset; the GPU
					// binding adds the pool's block offset (CPU mappedPtr below does NOT —
					// poolMappedPtr already includes it).
					uint64_t gpuBindOffset = alignedOffset + m_AliasingManager.GetPoolBlockOffset();
					try { device.bindBufferMemory(rawBuffer, dm, gpuBindOffset); }
					catch (vk::SystemError const& e) {
						CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to bind buffer memory: {}", e.what());
						device.destroyBuffer(rawBuffer);
						return false;
					}
					managed.buffer = rawBuffer;
					managed.aliasedOffset = alignedOffset;
					managed.mappedPtr = poolMappedPtr
						? static_cast<uint8_t*>(poolMappedPtr) + alignedOffset : nullptr;
					aliasRequirements = vkMemReqs;
				}
				else
				{
					// --- Route B: VMA standalone allocation (memory type incompatible with pool) ---
					CA_LOG_INFO("VulkanGraphLocalResourceManager: Buffer standalone allocation ({})",
						StandaloneReason(true, query.dedicated));
					device.destroyBuffer(rawBuffer);
					GS_EVENT("discard obj=%llu res=%llu", gs_trace::id(id), gs_trace::id(static_cast<VkBuffer>(rawBuffer)));

					auto& memManager = GetApp()->GetMemoryManager();
					VmaAllocationCreateInfo vmaAllocInfo{};
					vmaAllocInfo.usage = VMA_MEMORY_USAGE_UNKNOWN;
					vmaAllocInfo.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
					vmaAllocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

					if (query.dedicated) vmaAllocInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
					VmaAllocationInfo allocInfoOut{};
					auto const& desc = localResource.bufferDesc;
					bool const overflow = GetApp()->MemoryStatistics().Enabled() && !gpu_memory::Product(desc.count, desc.stride);
					managed.allocation = memManager.AllocateBuffer(bufferInfo, vmaAllocInfo, managed.buffer, &allocInfoOut,
						nullptr, gpu_memory::Purpose::Graph, overflow, localResource.logicalResource);
					// F43: vmaCreateBuffer failure leaves allocation null and buffer null —
					// do not store the invalid resource or proceed to bind/update it.
					if (managed.allocation == VK_NULL_HANDLE || !managed.buffer)
					{
						CA_LOG_ERR("VulkanGraphLocalResourceManager: Standalone buffer allocation failed (VMA)");
						managed.allocation = VK_NULL_HANDLE;
						managed.buffer = vk::Buffer{};
						return false;
					}
					if (!allocInfoOut.pMappedData)
					{
						memManager.FreeBuffer(managed.buffer, managed.allocation);
						return false;
					}
					managed.mappedPtr = allocInfoOut.pMappedData;
				}
			}
			else
			{
				vk::ImageCreateInfo imageInfo{};
				FillImageCreateInfo(localResource, imageInfo);

				vk::Image rawImage;
				try
				{
					rawImage = device.createImage(imageInfo, nullptr);
					GS_EVENT("temp_create obj=%llu kind=2 res=%llu phase=2", gs_trace::id(id), gs_trace::id(static_cast<VkImage>(rawImage)));
				}
				catch (vk::SystemError const& e) {
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to create image: {}", e.what());
					return false;
				}

				auto const query = QueryRequirement(device, rawImage, imageInfo, id, 2);
				auto const& vkMemReqs = query.memory;
				if (query.dedicated != localResource.dedicated || !(vkMemReqs == vk::MemoryRequirements(realMemReqs.at(id))))
				{
					device.destroyImage(rawImage);
					CA_LOG_ERR("Vulkan fallback requirements changed for object {}", id);
					return false;
				}
				uint64_t const alignedOffset = aliasedAlloc.offset;

				// --- Route A: Aliased pool binding ---
				if (UseSinglePool(false, vkMemReqs.memoryTypeBits, poolMemTypeBit, query.dedicated))
				{
					// F16a (unified): in-pool offset + block offset on the GPU side only.
					uint64_t gpuBindOffset = alignedOffset + m_AliasingManager.GetPoolBlockOffset();
					try { device.bindImageMemory(rawImage, dm, gpuBindOffset); }
					catch (vk::SystemError const& e) {
						CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to bind image memory: {}", e.what());
						device.destroyImage(rawImage);
						return false;
					}
					managed.image = rawImage;
					managed.aliasedOffset = alignedOffset;
					managed.mappedPtr = poolMappedPtr
						? static_cast<uint8_t*>(poolMappedPtr) + alignedOffset : nullptr;
					aliasRequirements = vkMemReqs;
				}
				else
				{
					// --- Route B: VMA standalone allocation ---
					CA_LOG_INFO("VulkanGraphLocalResourceManager: Image standalone allocation ({})",
						StandaloneReason(false, query.dedicated));
					device.destroyImage(rawImage);
					GS_EVENT("discard obj=%llu res=%llu", gs_trace::id(id), gs_trace::id(static_cast<VkImage>(rawImage)));

					auto& memManager = GetApp()->GetMemoryManager();
					VmaAllocationCreateInfo vmaAllocInfo{};
					vmaAllocInfo.usage = VMA_MEMORY_USAGE_AUTO;

					if (query.dedicated) vmaAllocInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
					VmaAllocationInfo allocInfoOut{};
					managed.allocation = memManager.AllocateImage(imageInfo, vmaAllocInfo, managed.image, &allocInfoOut,
						nullptr, gpu_memory::Purpose::Graph, localResource.logicalResource);
					// F43: allocation failure must abort before the image-view creation below.
					if (managed.allocation == VK_NULL_HANDLE || !managed.image)
					{
						CA_LOG_ERR("VulkanGraphLocalResourceManager: Standalone image allocation failed (VMA)");
						managed.allocation = VK_NULL_HANDLE;
						managed.image = vk::Image{};
						return false;
					}
					managed.mappedPtr = nullptr;
				}

				// Create image view (common to both routes)
				vk::ImageViewCreateInfo viewInfo{};
				viewInfo.image = managed.image;
				// F40: VUID-VkImageViewCreateInfo-imageViewType-04973 — a 2D view with
				// layerCount > 1 is illegal unless the image is a 2D-array layout; use
				// 2D_ARRAY for multi-layer images.
				viewInfo.viewType = (imageInfo.arrayLayers > 1) ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D;
				viewInfo.format = imageInfo.format;
				viewInfo.subresourceRange.aspectMask = GetImageAspectMask(localResource.textureDesc.format);
				viewInfo.subresourceRange.levelCount = imageInfo.mipLevels;
				viewInfo.subresourceRange.layerCount = imageInfo.arrayLayers;

				try { managed.imageView = device.createImageView(viewInfo); }
				catch (vk::SystemError const& e) {
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to create image view: {}", e.what());
					if (managed.allocation)
						GetApp()->GetMemoryManager().FreeImage(managed.image, managed.allocation);
					else
						device.destroyImage(managed.image);
					return false;
				}
			}

			m_Resources[id] = managed;
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (gs_trace::enabled())
			{
				TracePlacement(managed, managed.allocation ? managed.allocation : m_AliasingManager.GetPoolAllocation(),
					managed.allocation ? 3u : 2u, managed.allocation ? (localResource.dedicated ? 3u : placement_probe::Isolate(bool(managed.buffer)) ? 1u : 2u) : 0u);
				if (aliasRequirements.size)
					TraceBinding(managed, static_cast<VkDeviceMemory>(dm),
						m_AliasingManager.GetPoolBlockOffset() + managed.aliasedOffset, aliasRequirements.size, true);
				else if (managed.allocation)
				{
					VmaAllocationInfo info{};
					GetApp()->GetMemoryManager().GetAllocationInfo(managed.allocation, &info);
					vk::MemoryRequirements req{};
					if (managed.buffer)
					{
						vk::BufferCreateInfo ci{};
						FillBufferCreateInfo(localResource, ci);
						req = QueryRequirement(device, managed.buffer, ci, id, 3).memory;
					}
					else
					{
						vk::ImageCreateInfo ci{};
						FillImageCreateInfo(localResource, ci);
						req = QueryRequirement(device, managed.image, ci, id, 3).memory;
					}
					TraceBinding(managed, info.deviceMemory, info.offset, req.size, false);
				}
			}
#endif
			if (aliasRequirements.size)
				RecordAliasBinding(localResource, m_AliasingManager.GetPoolAllocation(), m_AliasingManager.GetPoolMemoryType(),
					managed.aliasedOffset, aliasRequirements);
		}

		m_TotalMemoryUsed = m_AliasingManager.GetTotalAliasedSize();

		CA_LOG_INFO("VulkanGraphLocalResourceManager: Allocated {} resources, total memory: {}"
			, m_Resources.size(), m_TotalMemoryUsed);
		return true;
	}

	bool VulkanGraphLocalResourceManager::BindResourcesToPhysicalMemory()
	{
		auto device = GetDevice();
		// D-C: iterate the PERSISTENT virtual allocs (every resource that ever got a
		// vmaVirtualAllocate), NOT m_ActiveVirtualAllocs. FreeResourcesUpToBatch prunes early-batch
		// resources out of the active map, so binding only the active ones skips them entirely —
		// that is the root cause of the shader-only-resource never getting a VkBuffer / 08114.
		// The persistent set retains all of them so bind-all (aligned with D3D12
		// CommitAliasedResources) creates a VkBuffer for every registered resource.
		auto const& persistentAllocs = m_AliasingManager.GetPersistentVirtualAllocs();
		auto const properties = GetPhysicalDevice().getMemoryProperties();
		if (persistentAllocs.size() != m_LocalResources.size()) return false;

		for (auto const& [id, localResource] : m_LocalResources)
		{
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (placement_probe::Current() == placement_probe::Bind && m_Resources.size() == 1)
			{
				GS_EVENT("fault stage=%u", unsigned(placement_probe::Bind));
				return false;
			}
#endif
			auto allocIt = persistentAllocs.find(id);
			if (allocIt == persistentAllocs.end()) return false;

			auto const& virtAlloc = allocIt->second;
			auto const* blockPool = m_AliasingManager.GetBlockPool(virtAlloc.blockIndex);
			if (!blockPool || !blockPool->deviceMemory || virtAlloc.offset > blockPool->physicalSize) return false;

			ManagedGPUResource managed{};
			managed.localResource = &localResource;
			managed.aliasedOffset = virtAlloc.offset;
			auto const valid = [&](NativeRequirement const& query) {
				auto const type = blockPool->memoryTypeIndex;
				return type < properties.memoryTypeCount && query.memory.size == virtAlloc.size &&
					placement::Fits(query.memory, query.dedicated, type,
						static_cast<VkMemoryPropertyFlags>(properties.memoryTypes[type].propertyFlags),
						blockPool->blockOffset, blockPool->physicalSize, virtAlloc.offset,
						blockPool->isBufferPool, blockPool->mappedPtr != nullptr);
			};
			managed.mappedPtr = blockPool->mappedPtr
				? static_cast<uint8_t*>(blockPool->mappedPtr) + virtAlloc.offset : nullptr;
			vk::MemoryRequirements requirements{};

			if (localResource.type == GraphLocalResource::Type::Buffer)
			{
				vk::BufferCreateInfo bufferInfo{};
				FillBufferCreateInfo(localResource, bufferInfo);

				try
				{
					managed.buffer = device.createBuffer(bufferInfo, nullptr);
					GS_EVENT("temp_create obj=%llu kind=1 res=%llu phase=2", gs_trace::id(id), gs_trace::id(static_cast<VkBuffer>(managed.buffer)));
				}
				catch (vk::SystemError const& e) {
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to create buffer in Phase 2: {}", e.what());
					return false;
				}

				// R4-8: VUID-vkBindBufferMemory-memory-01035 — the bound memory type must be
				// in the buffer's memoryTypeBits; mirror the fallback path's Route A check.
				{
					auto const query = QueryRequirement(device, managed.buffer, bufferInfo, id, 2);
					requirements = query.memory;
					if (!valid(query))
					{
						CA_LOG_ERR("VulkanGraphLocalResourceManager: Buffer binding incompatible with memory type {}, block {} "
							"(memoryTypeBits={:#x}); aborting frame", blockPool->memoryTypeIndex,
							virtAlloc.blockIndex, requirements.memoryTypeBits);
						device.destroyBuffer(managed.buffer);
						return false;
					}
				}

				vk::DeviceMemory dm{ blockPool->deviceMemory };
				// F16a: physical block allocation may start mid-block — add its offset.
				try { device.bindBufferMemory(managed.buffer, dm, blockPool->blockOffset + virtAlloc.offset); }
				catch (vk::SystemError const& e) {
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to bind buffer to virtual offset {}: {}",
						virtAlloc.offset, e.what());
					device.destroyBuffer(managed.buffer);
					return false;
				}
			}
			else
			{
				vk::ImageCreateInfo imageInfo{};
				FillImageCreateInfo(localResource, imageInfo);

				try
				{
					managed.image = device.createImage(imageInfo, nullptr);
					GS_EVENT("temp_create obj=%llu kind=2 res=%llu phase=2", gs_trace::id(id), gs_trace::id(static_cast<VkImage>(managed.image)));
				}
				catch (vk::SystemError const& e) {
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to create image in Phase 2: {}", e.what());
					return false;
				}

				// R4-8: VUID-vkBindImageMemory-memory-01047 — the bound memory type must be
				// in the image's memoryTypeBits; mirror the fallback path's Route A check.
				{
					auto const query = QueryRequirement(device, managed.image, imageInfo, id, 2);
					requirements = query.memory;
					if (!valid(query))
					{
						CA_LOG_ERR("VulkanGraphLocalResourceManager: Image binding incompatible with memory type {}, block {} "
							"(memoryTypeBits={:#x}); aborting frame", blockPool->memoryTypeIndex,
							virtAlloc.blockIndex, requirements.memoryTypeBits);
						device.destroyImage(managed.image);
						return false;
					}
				}

				vk::DeviceMemory dm{ blockPool->deviceMemory };
				// F16a: physical block allocation may start mid-block — add its offset.
				try { device.bindImageMemory(managed.image, dm, blockPool->blockOffset + virtAlloc.offset); }
				catch (vk::SystemError const& e) {
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to bind image to virtual offset {}: {}",
						virtAlloc.offset, e.what());
					device.destroyImage(managed.image);
					return false;
				}

				// Create image view
				vk::ImageViewCreateInfo viewInfo{};
				viewInfo.image = managed.image;
				// F40: VUID-VkImageViewCreateInfo-imageViewType-04973 — 2D view with
				// layerCount>1 is illegal; use 2D_ARRAY for multi-layer images.
				viewInfo.viewType = (imageInfo.arrayLayers > 1) ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D;
				viewInfo.format = imageInfo.format;
				viewInfo.subresourceRange.aspectMask = GetImageAspectMask(localResource.textureDesc.format);
				viewInfo.subresourceRange.levelCount = imageInfo.mipLevels;
				viewInfo.subresourceRange.layerCount = imageInfo.arrayLayers;

				try { managed.imageView = device.createImageView(viewInfo); }
				catch (vk::SystemError const& e) {
					CA_LOG_ERR("VulkanGraphLocalResourceManager: Failed to create image view in Phase 2: {}", e.what());
					device.destroyImage(managed.image);
					return false;
				}
			}

			m_Resources[id] = managed;
#if defined(CA_SHADER_LIFETIME_PROBES)
			TracePlacement(managed, blockPool->physicalAllocation, 1, 0);
			TraceBinding(managed, blockPool->deviceMemory,
				blockPool->blockOffset + virtAlloc.offset, requirements.size, true);
#endif
			RecordAliasBinding(localResource, blockPool->physicalAllocation, blockPool->memoryTypeIndex,
				virtAlloc.offset, requirements);
		}

		m_TotalMemoryUsed = m_AliasingManager.GetTotalAliasedSize();
		return true;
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

	ManagedGPUResource const* VulkanGraphLocalResourceManager::GetResource(uint64_t resourceId) const
	{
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

	void VulkanGraphLocalResourceManager::ReleaseAllResources()
	{
		auto mutation = GetApp()->MemoryStatistics().Mutate();
		auto device = GetDevice();
		auto& memManager = GetApp()->GetMemoryManager();

		for (auto& [id, resource] : m_Resources)
		{
			if (resource.buffer)
			{
				if (resource.allocation)
				{
					// Standalone VMA allocation (fallback path)
					memManager.FreeBuffer(resource.buffer, resource.allocation);
				}
				else
				{
					// Aliased pool binding — just destroy the handle
					device.destroyBuffer(resource.buffer);
				}
				GS_EVENT("free res=%llu obj=%llu kind=1 ownerg=%llu", gs_trace::id(static_cast<VkBuffer>(resource.buffer)), gs_trace::id(id), gs_trace::id(resource.localResource->graphOwner));
			}
			if (resource.imageView)
			{
				device.destroyImageView(resource.imageView);
			}
			if (resource.image)
			{
				if (resource.allocation)
				{
					memManager.FreeImage(resource.image, resource.allocation);
				}
				else
				{
					device.destroyImage(resource.image);
				}
				GS_EVENT("free res=%llu obj=%llu kind=2 ownerg=%llu", gs_trace::id(static_cast<VkImage>(resource.image)), gs_trace::id(id), gs_trace::id(resource.localResource->graphOwner));
			}
		}

		m_Resources.clear();
		m_AliasReceipts.clear();
		m_AliasRanges.reset();
		m_AliasStatistics = {};
		m_LocalResources.clear();
		m_BufferHandleToResource.clear();
		m_TextureHandleToResource.clear();
		m_AliasingManager.FreeAliasedPool();
		m_TotalMemoryUsed = 0;

		CA_LOG_INFO("VulkanGraphLocalResourceManager: Released all resources");
	}

	void VulkanGraphLocalResourceManager::RegisterBufferHandle(BufferHandle const& handle, uint64_t resourceId)
	{
		if (!handle.IsIntternal() || !m_BufferHandleToResource.emplace(handle, resourceId).second)
			throw std::logic_error("Invalid or duplicate Vulkan graph buffer");
	}

	void VulkanGraphLocalResourceManager::RegisterTextureHandle(ImageHandle const& handle, uint64_t resourceId)
	{
		if (!handle.IsIntternal() || !m_TextureHandleToResource.emplace(handle, resourceId).second)
			throw std::logic_error("Invalid or duplicate Vulkan graph image");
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

	vk::ImageView VulkanGraphLocalResourceManager::GetTextureView(ImageHandle const& handle, GPUTextureView const& view) const
	{
		if (!handle.IsValid())
			return nullptr;

		// First check if we have a registered local resource
		auto it = m_TextureHandleToResource.find(handle);
		if (it != m_TextureHandleToResource.end())
		{
			return GetTextureView(it->second);
		}

		// Fall back to external texture or backbuffer
		switch (handle.GetType())
		{
		case ImageHandle::ImageType::External:
		{
			VulkanTexture const* pTexture = handle.GetTexturePtr<VulkanTexture>();
			if (pTexture)
			{
				// D1: resolve a view honoring the bound GPUTextureView swizzle. The IMGUIContext font
				// binds SingleChannel(eR); without this an eR8Unorm identity view samples (R,0,0,1),
				// so .aaaa reads A=1 -> solid white.
				return pTexture->GetOrCreateSampledImageView(view);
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
