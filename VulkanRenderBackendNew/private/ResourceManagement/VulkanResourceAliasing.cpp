#include <ResourceManagement/VulkanPlacementProbe.h>
#include <ResourceManagement/VulkanPlanAudit.h>
#include <ResourceManagement/VulkanPoolRules.h>
#include <ResourceManagement/VulkanResourceAliasing.h>
#include <RenderBackend_Vulkan.h>
#include <ResourceManagement/VulkanMemoryManager.h>
#include <algorithm>
#include <bit>
#include <utility>
#if defined(CA_SHADER_LIFETIME_PROBES)
#include "../../../Tools/GpuSyncPlacement.h"
#endif

namespace graphics_backend
{
	void VulkanResourceAliasing::Init()
	{
		m_ResourceLifetimes.clear();
		m_Groups.clear();
		m_ResourceGroups.clear();
	}

	void VulkanResourceAliasing::Release()
	{
		FreeAliasedPool();
		DestroyVirtualBlocks();
		Init();
	}

	void VulkanResourceAliasing::RegisterResource(uint64_t resourceId, ResourceLifetime const& lifetime)
	{
		m_ResourceLifetimes[resourceId] = lifetime;
	}

	void VulkanResourceAliasing::UnregisterResource(uint64_t resourceId)
	{
		m_ResourceLifetimes.erase(resourceId);
		m_ResourceGroups.erase(resourceId);
	}

	void VulkanResourceAliasing::ExtendResourceLifetime(uint64_t resourceId, uint32_t startBatch, uint32_t endBatch)
	{
		auto it = m_ResourceLifetimes.find(resourceId);
		if (it != m_ResourceLifetimes.end())
		{
			it->second.startBatch = castl::min(it->second.startBatch, startBatch);
			it->second.endBatch = castl::max(it->second.endBatch, endBatch);
		}
	}

	void VulkanResourceAliasing::PrepareRequirements(castl::unordered_map<uint64_t, VkMemoryRequirements> const& requirements)
	{
		m_ResourceGroups.clear();
		m_Groups.clear();
		if (requirements.empty())
			return;

		auto const properties = GetPhysicalDevice().getMemoryProperties();
		uint32_t roleTypes[2]{};
		for (uint32_t type = 0; type < properties.memoryTypeCount; ++type)
		{
			auto const flags = static_cast<VkMemoryPropertyFlags>(properties.memoryTypes[type].propertyFlags);
			if (flags & pool_rules::RequiredProperties(true))
				roleTypes[0] |= uint32_t{1} << type;
			if (flags & pool_rules::RequiredProperties(false))
				roleTypes[1] |= uint32_t{1} << type;
		}

		castl::vector<uint64_t> ids;
		ids.reserve(requirements.size());
		for (auto const& [id, req] : requirements)
			ids.push_back(id);
		std::sort(ids.begin(), ids.end());

		// Reserve slots 0 and 1 for the first group of each role.
		m_Groups.push_back({0, true});
		m_Groups.push_back({0, false});
		for (auto id : ids)
		{
			auto& lifetime = m_ResourceLifetimes.at(id);
			auto const& req = requirements.at(id);
			lifetime.size = req.size;
			lifetime.alignment = req.alignment;
			lifetime.memoryTypeBits = req.memoryTypeBits;
			uint32_t const role = lifetime.isBuffer ? 0 : 1;
			uint32_t const types = pool_rules::SharedTypes(req.memoryTypeBits, roleTypes[role], false);
			if (!types)
				continue;

			uint32_t index = role;
			if (!m_Groups[index].types)
				m_Groups[index].types = types;
			else
			{
				for (; index < m_Groups.size(); ++index)
				{
					auto& group = m_Groups[index];
					auto const common = pool_rules::GroupTypes(group.types, types, group.isBuffer == lifetime.isBuffer);
					if (!common)
						continue;
					group.types = common;
					break;
				}
				if (index == m_Groups.size())
					m_Groups.push_back({types, lifetime.isBuffer});
			}
			m_ResourceGroups.emplace(id, index);
		}
	}

	AliasedAllocation VulkanResourceAliasing::GetAliasedAllocation(uint64_t resourceId) const
	{
		auto const it = m_AliasedAllocations.find(resourceId);
		return it == m_AliasedAllocations.end() ? AliasedAllocation{} : it->second;
	}

	void VulkanResourceAliasing::UpdateAliasedAllocationForLateResource(
		uint64_t resourceId, AliasedAllocation const& alloc, uint64_t alignedSize)
	{
		m_AliasedAllocations[resourceId] = {
			m_AliasedPoolAllocation, m_AliasedPoolMappedPtr, alloc.offset, alloc.size, m_AliasedPoolDeviceMemory
		};
		m_TotalAliasedSize = alloc.offset + alignedSize;
	}

	bool VulkanResourceAliasing::AllocateAliasedPoolMemory(VkMemoryRequirements const& req)
	{
		if (IsPoolAllocated())
			return false;

		VmaAllocationCreateInfo create{};
		create.usage = VMA_MEMORY_USAGE_UNKNOWN;
		create.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
		create.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
		create.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

		auto& memoryManager = GetApp()->GetMemoryManager();
		VmaAllocationInfo info{};
		auto const properties = GetPhysicalDevice().getMemoryProperties();
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (gs_trace::enabled())
		{
			for (uint32_t index = 0; index < properties.memoryTypeCount; ++index)
				GS_EVENT("pool_property index=%u props=%u", index, unsigned(properties.memoryTypes[index].propertyFlags));
			GS_EVENT("pool_request types=%u count=%u required=%u preferred=%u size=%llu align=%llu filter=%u mapped=%u",
				req.memoryTypeBits, properties.memoryTypeCount, create.requiredFlags, create.preferredFlags,
				gs_trace::id(req.size), gs_trace::id(req.alignment), create.memoryTypeBits,
				unsigned(bool(create.flags & VMA_ALLOCATION_CREATE_MAPPED_BIT)));
		}
#endif
		auto const allocation = memoryManager.AllocateMemory(req, create, &info, nullptr, gpu_memory::Purpose::Graph);
		if (!allocation)
			return false;

		if (!info.deviceMemory || info.memoryType >= properties.memoryTypeCount ||
			!pool_rules::Reusable(req, info.memoryType,
				static_cast<VkMemoryPropertyFlags>(properties.memoryTypes[info.memoryType].propertyFlags),
				info.offset, info.size, true, info.pMappedData != nullptr, true))
		{
			memoryManager.FreeMemory(allocation);
			return false;
		}

		m_AliasedPoolAllocation = allocation;
		m_AliasedPoolDeviceMemory = info.deviceMemory;
		m_AliasedPoolMemoryType = info.memoryType;
		m_AliasedPoolMappedPtr = info.pMappedData;
		m_AliasedPoolBlockOffset = info.offset;
		m_AliasedPoolCapacity = info.size;
		return true;
	}

	bool VulkanResourceAliasing::AllocateAliasedPool(uint64_t totalSize, uint32_t memoryTypeBits)
	{
		if (!totalSize)
			return true;

		uint64_t alignment = 1;
		for (auto const& [id, lifetime] : m_ResourceLifetimes)
			alignment = castl::max(alignment, lifetime.alignment);
		return AllocateAliasedPoolMemory({totalSize, alignment, memoryTypeBits});
	}

	bool VulkanResourceAliasing::PlanSinglePool(castl::vector<uint64_t> const& ids, uint32_t type)
	{
		// A live pool can still own bound Vulkan objects.
		if (IsPoolAllocated())
			return false;
		m_AliasedAllocations.clear();
		m_TotalAliasedSize = 0;
		if (ids.empty())
			return true;

		VK_PLAN_COUNT(replan);
		if (type >= VK_MAX_MEMORY_TYPES)
			return false;
		// The selected type determines membership only. VMA can retry a
		// different compatible heap if the preferred device-local one is full.
		auto const props = GetPhysicalDevice().getMemoryProperties();
		uint32_t shared = 0;
		for (uint32_t index = 0; index < props.memoryTypeCount; ++index)
			if (props.memoryTypes[index].propertyFlags & vk::MemoryPropertyFlagBits::eHostVisible)
				shared |= uint32_t{1} << index;

		auto sorted = ids;
		for (auto id : sorted)
			if (m_ResourceLifetimes.find(id) == m_ResourceLifetimes.end())
				return false;
		std::sort(sorted.begin(), sorted.end(), [&](auto first, auto second)
		{
			bool const firstBuffer = m_ResourceLifetimes.at(first).isBuffer;
			bool const secondBuffer = m_ResourceLifetimes.at(second).isBuffer;
			return firstBuffer == secondBuffer ? first < second : firstBuffer;
		});

		uint64_t used = 0;
		uint64_t poolAlignment = 1;
		bool previousBuffer = m_ResourceLifetimes.at(sorted.front()).isBuffer;
		castl::unordered_map<uint64_t, AliasedAllocation> plan;
		for (auto id : sorted)
		{
			auto const& req = m_ResourceLifetimes.at(id);
			auto const buffer = req.isBuffer;
			uint64_t const alignment = previousBuffer == buffer ? req.alignment :
				castl::max(uint64_t(GetApp()->GetDeviceLimits().bufferImageGranularity), uint64_t(req.alignment));
			shared = pool_rules::SharedTypes(req.memoryTypeBits, shared, false);
			if (!(shared & (uint32_t{1} << type)))
				return false;
			uint64_t offset = 0;
			if (!pool_rules::Append(used, UINT64_MAX, 0, req.size, alignment, offset) ||
				!plan.emplace(id, AliasedAllocation{VK_NULL_HANDLE, nullptr, offset, req.size}).second)
				return false;
			used = offset + req.size;
			poolAlignment = castl::max(poolAlignment, alignment);
			previousBuffer = buffer;
		}

		if (!AllocateAliasedPoolMemory({used, poolAlignment, shared}))
			return false;
		for (auto& [id, alloc] : plan)
		{
			alloc.allocation = m_AliasedPoolAllocation;
			alloc.mappedPtr = m_AliasedPoolMappedPtr;
			alloc.deviceMemory = m_AliasedPoolDeviceMemory;
		}
		m_AliasedAllocations = std::move(plan);
		m_TotalAliasedSize = used;
		return true;
	}

	void VulkanResourceAliasing::FreeAliasedPool()
	{
		if (m_AliasedPoolAllocation)
			GetApp()->GetMemoryManager().FreeMemory(m_AliasedPoolAllocation);
		m_AliasedPoolAllocation = VK_NULL_HANDLE;
		m_AliasedPoolDeviceMemory = VK_NULL_HANDLE;
		m_AliasedPoolMemoryType = 0;
		m_AliasedPoolMappedPtr = nullptr;
		m_AliasedPoolBlockOffset = 0;
		m_AliasedPoolCapacity = 0;
		m_TotalAliasedSize = 0;
		m_AliasedAllocations.clear();
	}

	bool VulkanResourceAliasing::CreateVirtualBlocks(uint64_t blockSize)
	{
		if (m_ResourceGroups.size() != m_ResourceLifetimes.size())
			return false;
		for (auto const& pool : m_BlockPools)
			if (!pool.retired)
				return false;
		if (blockSize != m_DefaultBlockSize)
			DestroyVirtualBlocks();
		m_DefaultBlockSize = blockSize;
		if (m_BlockPools.size() < m_Groups.size())
			m_BlockPools.resize(m_Groups.size());

		for (uint32_t index = 0; index < m_Groups.size(); ++index)
		{
			if (!m_Groups[index].types)
				continue;
			auto& pool = m_BlockPools[index];
#if defined(CA_SHADER_LIFETIME_PROBES)
			auto const mode = placement_probe::Current();
			if (index == 1 && (mode == placement_probe::Create || mode == placement_probe::Standalone))
			{
				GS_EVENT("fault stage=%u", unsigned(mode));
				return false;
			}
#endif
			if (pool.virtualBlock)
				continue;
			VmaVirtualBlockCreateInfo info{};
			info.size = blockSize;
			VkResult const result = vmaCreateVirtualBlock(&info, &pool.virtualBlock);
			if (result != VK_SUCCESS)
			{
				CA_LOG_ERR("VulkanResourceAliasing: Failed to create VirtualBlock {}: {}", index, static_cast<int>(result));
				return false;
			}
			GS_EVENT("block index=%u action=1", index);
		}
		return true;
	}

	void VulkanResourceAliasing::DestroyVirtualBlocks()
	{
		m_ActiveVirtualAllocs.clear();
		m_PersistentVirtualAllocs.clear();
		for (uint32_t index = 0; index < m_BlockPools.size(); ++index)
		{
			auto& pool = m_BlockPools[index];
			if (pool.virtualBlock)
			{
				vmaClearVirtualBlock(pool.virtualBlock);
				vmaDestroyVirtualBlock(pool.virtualBlock);
				GS_EVENT("block index=%u action=0", index);
			}
			if (pool.physicalAllocation)
				GetApp()->GetMemoryManager().FreeMemory(pool.physicalAllocation);
		}
		m_BlockPools.clear();
	}

	bool VulkanResourceAliasing::AllocResource(uint64_t resourceId, uint64_t size, uint64_t alignment,
		uint32_t startBatch, uint32_t endBatch, bool isBuffer,
		uint64_t& outOffset, uint32_t& outBlockIndex)
	{
		auto const group = m_ResourceGroups.find(resourceId);
		if (group == m_ResourceGroups.end() || group->second >= m_BlockPools.size() ||
			m_PersistentVirtualAllocs.find(resourceId) != m_PersistentVirtualAllocs.end())
			return false;

		auto const& lifetime = m_ResourceLifetimes.at(resourceId);
		if (size != lifetime.size || alignment != lifetime.alignment || isBuffer != lifetime.isBuffer ||
			startBatch != lifetime.startBatch || endBatch != lifetime.endBatch)
			return false;

		auto const index = group->second;
		auto& pool = m_BlockPools[index];
		if (!pool.virtualBlock)
			return false;
		VmaVirtualAllocationCreateInfo info{};
		info.size = size;
		info.alignment = alignment;
		VmaVirtualAllocation handle = VK_NULL_HANDLE;
		VkResult const result = vmaVirtualAllocate(pool.virtualBlock, &info, &handle, &outOffset);
		if (result != VK_SUCCESS)
		{
			CA_LOG_ERR("VulkanResourceAliasing: Virtual allocation failed for resource {}: {}",
				resourceId, static_cast<int>(result));
			return false;
		}

		VirtualResourceAllocation const alloc{handle, outOffset, size, endBatch, index};
		m_ActiveVirtualAllocs.emplace(resourceId, alloc);
		m_PersistentVirtualAllocs.emplace(resourceId, alloc);
		pool.peak = castl::max(pool.peak, outOffset + size);
		pool.alignment = castl::max(pool.alignment, alignment);
		GS_EVENT("planned obj=%llu block=%u offset=%llu size=%llu",
			gs_trace::id(resourceId), index, gs_trace::id(outOffset), gs_trace::id(size));
		outBlockIndex = index;
		return true;
	}

#if defined(CA_SHADER_LIFETIME_PROBES)
	bool VulkanResourceAliasing::ReserveBufferPlacements(castl::vector<uint64_t> const& resourceIds,
		castl::unordered_map<uint64_t, VkMemoryRequirements> const& requirements)
	{
		constexpr uint32_t index = 0;
		if (resourceIds.empty())
			return true;
		if (m_BlockPools.empty() || !m_BlockPools[index].virtualBlock)
			return false;

		auto& pool = m_BlockPools[index];
		castl::vector<uint64_t> offsets;
		gs_layout::Plan plan;
		uint64_t alignment = 1;
		for (auto id : resourceIds)
		{
			auto const group = m_ResourceGroups.find(id);
			if (group == m_ResourceGroups.end() || group->second != index)
				return false;
			auto const& lifetime = m_ResourceLifetimes.at(id);
			auto const& req = requirements.at(id);
			offsets.push_back(plan.place(req.size, req.alignment, lifetime.startBatch, lifetime.endBatch));
			alignment = castl::max(alignment, req.alignment);
		}
		auto const size = plan.finish();
		for (size_t i = 0; i < resourceIds.size(); ++i)
		{
			auto const& req = requirements.at(resourceIds[i]);
			auto const offset = offsets[i];
			if (offset % req.alignment != 0 || offset > size || req.size > size - offset)
				return false;
		}

		// Keep the reservation live so ordinary virtual allocations cannot enter it.
		VmaVirtualAllocationCreateInfo reservation{};
		reservation.size = size;
		reservation.alignment = alignment;
		VmaVirtualAllocation handle = VK_NULL_HANDLE;
		VkDeviceSize base = 0;
		if (vmaVirtualAllocate(pool.virtualBlock, &reservation, &handle, &base) != VK_SUCCESS)
			return false;

		for (size_t i = 0; i < resourceIds.size(); ++i)
		{
			auto const id = resourceIds[i];
			uint64_t const offset = base + offsets[i];
			uint64_t const resourceSize = requirements.at(id).size;
			m_PersistentVirtualAllocs[id] = {VK_NULL_HANDLE, offset, resourceSize,
				m_ResourceLifetimes.at(id).endBatch, index};
			pool.peak = castl::max(pool.peak, offset + resourceSize);
		}
		pool.alignment = castl::max(pool.alignment, alignment);
		return true;
	}
#endif

	void VulkanResourceAliasing::FreeResourcesUpToBatch(uint32_t batchIndex)
	{
		for (auto it = m_ActiveVirtualAllocs.begin(); it != m_ActiveVirtualAllocs.end();)
		{
			auto const& alloc = it->second;
			if (alloc.endBatch >= batchIndex)
			{
				++it;
				continue;
			}
			vmaVirtualFree(m_BlockPools[alloc.blockIndex].virtualBlock, alloc.virtualAlloc);
			it = m_ActiveVirtualAllocs.erase(it);
		}
	}

	uint64_t VulkanResourceAliasing::GetPeakVirtualUsage(uint32_t blockIndex) const
	{
		return blockIndex < m_BlockPools.size() ? m_BlockPools[blockIndex].peak : 0;
	}

	bool VulkanResourceAliasing::CommitVirtualAllocations()
	{
		auto& memoryManager = GetApp()->GetMemoryManager();
		auto const properties = GetPhysicalDevice().getMemoryProperties();
		for (uint32_t index = 0; index < m_Groups.size(); ++index)
		{
			auto& pool = m_BlockPools[index];
			if (!pool.peak)
				continue;

			auto const& group = m_Groups[index];
			VkMemoryRequirements const req{pool.peak, pool.alignment, group.types};

#if defined(CA_SHADER_LIFETIME_PROBES)
			if (index == 1 && m_BlockPools[0].physicalAllocation && placement_probe::Current() == placement_probe::Commit)
			{
				GS_EVENT("fault stage=%u", unsigned(placement_probe::Commit));
				return false;
			}
#endif
			if (pool.physicalAllocation)
			{
				auto const flags = static_cast<VkMemoryPropertyFlags>(properties.memoryTypes[pool.memoryTypeIndex].propertyFlags);
				if (pool_rules::Reusable(req, pool.memoryTypeIndex, flags, pool.blockOffset, pool.physicalSize,
					group.isBuffer, pool.mappedPtr != nullptr, pool.retired))
				{
					pool.isBufferPool = group.isBuffer;
					pool.retired = false;
					continue;
				}
				if (!pool.retired)
					return false;

				memoryManager.FreeMemory(pool.physicalAllocation);
				pool.physicalAllocation = VK_NULL_HANDLE;
				pool.deviceMemory = VK_NULL_HANDLE;
				pool.mappedPtr = nullptr;
				pool.physicalSize = 0;
				pool.blockOffset = 0;
			}

			VmaAllocationCreateInfo create{};
			create.usage = VMA_MEMORY_USAGE_UNKNOWN;
			create.requiredFlags = pool_rules::RequiredProperties(group.isBuffer);
			if (group.isBuffer)
				create.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

			auto const type = static_cast<uint32_t>(std::countr_zero(group.types));
			VkMemoryRequirements const chosen{req.size, req.alignment, uint32_t{1} << type};
			VmaAllocationInfo info{};
			auto const allocation = memoryManager.AllocateMemory(chosen, create, &info, nullptr, gpu_memory::Purpose::Graph);
			if (!allocation)
				return false;
			auto const flags = static_cast<VkMemoryPropertyFlags>(properties.memoryTypes[type].propertyFlags);
			if (!info.deviceMemory || info.memoryType != type || !pool_rules::Reusable(chosen, type, flags,
				info.offset, info.size, group.isBuffer, info.pMappedData != nullptr, true))
			{
				memoryManager.FreeMemory(allocation);
				return false;
			}

			pool.physicalAllocation = allocation;
			pool.deviceMemory = info.deviceMemory;
			pool.mappedPtr = info.pMappedData;
			pool.blockOffset = info.offset;
			pool.physicalSize = info.size;
			pool.memoryTypeIndex = info.memoryType;
			pool.isBufferPool = group.isBuffer;
			pool.retired = false;
		}
		return true;
	}

	void VulkanResourceAliasing::ResetVirtualBlocks()
	{
		for (auto& pool : m_BlockPools)
		{
			if (pool.virtualBlock)
				vmaClearVirtualBlock(pool.virtualBlock);
			pool.peak = 0;
			pool.alignment = 1;
			pool.retired = true;
		}
		m_ActiveVirtualAllocs.clear();
		m_PersistentVirtualAllocs.clear();
		Init();
	}

	VirtualBlockPool const* VulkanResourceAliasing::GetBlockPool(uint32_t blockIndex) const
	{
		return blockIndex < m_BlockPools.size() && m_BlockPools[blockIndex].virtualBlock ? &m_BlockPools[blockIndex] : nullptr;
	}

	void VulkanResourceAliasing::CaptureMemoryTotals(gpu_memory::Cycle& cycle) const noexcept
	{
		auto& stats = GetApp()->MemoryStatistics();
		if (!stats.Enabled()) return;
		auto const& memoryManager = GetApp()->GetMemoryManager();
		auto recordPhysical = [&](VmaAllocation allocation)
		{
			if (!allocation) return;
			VmaAllocationInfo info{};
			memoryManager.GetAllocationInfo(allocation, &info);
			if (!gpu_memory::Add(cycle.aliasAllocations, 1) || !gpu_memory::Add(cycle.aliasBytes, info.size))
				stats.Fail();
		};

		recordPhysical(m_AliasedPoolAllocation);
		for (auto const& pool : m_BlockPools)
		{
			recordPhysical(pool.physicalAllocation);
			if (pool.virtualBlock && !gpu_memory::Add(cycle.aliasVirtualBytes, m_DefaultBlockSize))
				stats.Fail();
		}
	}
}
