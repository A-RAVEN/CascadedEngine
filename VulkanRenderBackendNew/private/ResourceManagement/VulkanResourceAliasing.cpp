#include <ResourceManagement/VulkanPlacementProbe.h>
#include <ResourceManagement/VulkanPlanAudit.h>
#include <ResourceManagement/VulkanPoolRules.h>
#include <ResourceManagement/VulkanResourceAliasing.h>
#include <RenderBackend_Vulkan.h>
#include <ResourceManagement/VulkanMemoryManager.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <utility>
#include "../../../Tools/TransientIntervalTrace.h"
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

	static uint64_t NextPlanEpoch()
	{
		static std::atomic<uint64_t> epoch{0};
		return epoch.fetch_add(1, std::memory_order_relaxed) + 1;
	}

	bool VulkanResourceAliasing::PrepareRequirements(castl::unordered_map<uint64_t, VkMemoryRequirements> const& requirements)
	{
		m_ResourceGroups.clear();
		m_Groups.clear();
		m_Epoch = NextPlanEpoch();
		if (requirements.size() != m_ResourceLifetimes.size() || requirements.size() >= UINT32_MAX - 2)
			return false;
		if (requirements.empty())
			return true;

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
			if (!req.memoryTypeBits || !pool_rules::BlockCapacity(DefaultBlockSize, req.size, req.alignment,
				GetApp()->MaxMemoryAllocationSize()) || lifetime.startBatch > lifetime.endBatch ||
				lifetime.endBatch == UINT32_MAX)
			{
				CA_LOG_ERR("Vulkan invalid graph requirement id={} size={} alignment={} types={} maxAllocation={}",
					id, req.size, req.alignment, req.memoryTypeBits, GetApp()->MaxMemoryAllocationSize());
				return false;
			}
			lifetime.size = req.size;
			lifetime.alignment = req.alignment;
			lifetime.memoryTypeBits = req.memoryTypeBits;
			uint32_t const role = lifetime.isBuffer ? 0 : 1;
			uint32_t const types = pool_rules::SharedTypes(req.memoryTypeBits, roleTypes[role], lifetime.dedicated);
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
		return true;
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
		if (req.size > GetApp()->MaxMemoryAllocationSize()) return false;
		VmaAllocation allocation{};
		auto const result = memoryManager.AllocateMemory(allocation, req, create, &info, nullptr, gpu_memory::Purpose::Graph);
		if (result == VK_ERROR_DEVICE_LOST) throw vk::DeviceLostError("Vulkan single graph pool");
		if (result != VK_SUCCESS || !allocation)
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
		m_Groups.clear();
		m_ResourceGroups.clear();
		m_Epoch = NextPlanEpoch();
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
			shared = pool_rules::SharedTypes(req.memoryTypeBits, shared, req.dedicated);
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

	VkResult VulkanResourceAliasing::CreateVirtualBlocks(castl::vector<castl::vector<uint64_t>> const& arrivals)
	{
		for (auto const& pool : m_BlockPools)
			if (!pool.retired || pool.peak) return VK_ERROR_INITIALIZATION_FAILED;
		// Keep the first block of every group at its old slot, including the
		// reserved buffer and image slots. Remaining slots belong to this plan
		// only, even when the retired physical cache is larger.
		m_BlockCount = static_cast<uint32_t>(m_Groups.size());
		if (m_BlockPools.size() < m_BlockCount)
			m_BlockPools.resize(m_BlockCount);
		castl::vector<uint64_t> first(m_BlockCount, 0);
		for (auto const& batch : arrivals)
			for (auto id : batch)
			{
				auto const group = m_ResourceGroups.at(id);
				if (!first[group]) first[group] = id;
			}

		for (uint32_t index = 0; index < m_Groups.size(); ++index)
		{
			if (!m_Groups[index].types) continue;
			if (!first[index]) return VK_ERROR_INITIALIZATION_FAILED;
#if defined(CA_SHADER_LIFETIME_PROBES)
			auto const mode = placement_probe::Current();
			if (index == 1 && (mode == placement_probe::Create || mode == placement_probe::Standalone))
			{
				GS_EVENT("fault stage=%u", unsigned(mode));
				return VK_ERROR_OUT_OF_HOST_MEMORY;
			}
#endif
			auto const& req = m_ResourceLifetimes.at(first[index]);
			auto const result = AddBlock(index, req.size, req.alignment);
			if (result != VK_SUCCESS) return result;
		}
		return VK_SUCCESS;
	}

	VkResult VulkanResourceAliasing::AddBlock(uint32_t groupIndex, uint64_t need, uint64_t alignment)
	{
		auto& group = m_Groups[groupIndex];
		auto const capacity = pool_rules::BlockCapacity(DefaultBlockSize, need, alignment, GetApp()->MaxMemoryAllocationSize());
		if (!capacity || m_BlockCount == UINT32_MAX) return VK_ERROR_INITIALIZATION_FAILED;
		auto const index = group.blocks.empty() ? groupIndex : m_BlockCount++;
		if (index >= m_BlockPools.size()) m_BlockPools.resize(index + 1);
		auto& pool = m_BlockPools[index];
		if (!pool.retired || pool.peak) return VK_ERROR_INITIALIZATION_FAILED;
		if (pool.virtualBlock && pool.capacity != capacity)
		{
			vmaDestroyVirtualBlock(pool.virtualBlock);
			GS_EVENT("block index=%u action=0", index);
			pool.virtualBlock = VK_NULL_HANDLE;
		}
		if (!pool.virtualBlock)
		{
			VmaVirtualBlockCreateInfo info{};
			info.size = capacity;
			auto const result = vmaCreateVirtualBlock(&info, &pool.virtualBlock);
			if (result != VK_SUCCESS) return result;
			GS_EVENT("block index=%u action=1", index);
		}
		pool.capacity = capacity;
		pool.group = groupIndex;
		pool.epoch = m_Epoch;
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (placement_probe::traceBlocks)
		{
			uint64_t free = 0, largest = 0;
			for (auto previous : group.blocks)
			{
				castl::vector<std::pair<uint64_t, uint64_t>> live;
				for (auto const& [id, entry] : m_ActiveVirtualAllocs)
					if (entry.blockIndex == previous) live.emplace_back(entry.offset, entry.size);
				std::sort(live.begin(), live.end());
				uint64_t end = 0;
				auto gap = [&](uint64_t next) {
					if (next < end || !gpu_memory::Add(free, next - end)) return false;
					uint64_t offset;
					if (pool_rules::Append(end, next, 0, 1, alignment, offset))
						largest = castl::max(largest, next - offset);
					return true;
				};
				for (auto const& [offset, size] : live)
				{
					if (!gap(offset)) return VK_ERROR_INITIALIZATION_FAILED;
					end = offset + size;
				}
				if (!gap(m_BlockPools[previous].capacity)) return VK_ERROR_INITIALIZATION_FAILED;
			}
			std::printf("[block] grow group=%u block=%u capacity=%llu need=%llu free=%llu largest=%llu\n",
				groupIndex, index, gs_trace::id(capacity), gs_trace::id(need), gs_trace::id(free), gs_trace::id(largest));
		}
#endif
		group.blocks.push_back(index);
		IV_EVENT("iv_open epoch=%llu group=%u block=%u capacity=%llu", gs_trace::id(m_Epoch),
			groupIndex, index, gs_trace::id(capacity));
		return VK_SUCCESS;
	}

	void VulkanResourceAliasing::FreePhysicalBlock(uint32_t index)
	{
		auto& pool = m_BlockPools[index];
		if (!pool.physicalAllocation) return;
		GetApp()->GetMemoryManager().FreeMemory(pool.physicalAllocation);
#if defined(CA_SHADER_LIFETIME_PROBES)
		if (pool.allocationEpoch)
			std::printf("[block] release epoch=%llu block=%u memory=%llu base=%llu bytes=%llu\n",
				gs_trace::id(pool.allocationEpoch), index, gs_trace::id(pool.deviceMemory),
				gs_trace::id(pool.blockOffset), gs_trace::id(pool.physicalSize));
		pool.allocationEpoch = 0;
#endif
		pool.physicalAllocation = VK_NULL_HANDLE;
		pool.deviceMemory = VK_NULL_HANDLE;
		pool.mappedPtr = nullptr;
		pool.physicalSize = 0;
		pool.blockOffset = 0;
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
			FreePhysicalBlock(index);
		}
		m_BlockPools.clear();
		m_BlockCount = 0;
	}

	bool VulkanResourceAliasing::AllocResource(uint64_t resourceId, uint64_t size, uint64_t alignment,
		uint32_t startBatch, uint32_t endBatch, bool isBuffer,
		uint64_t& outOffset, uint32_t& outBlockIndex)
	{
		auto const group = m_ResourceGroups.find(resourceId);
		if (group == m_ResourceGroups.end() || group->second >= m_Groups.size() ||
			m_PersistentVirtualAllocs.find(resourceId) != m_PersistentVirtualAllocs.end())
			return false;

		auto const& lifetime = m_ResourceLifetimes.at(resourceId);
		if (size != lifetime.size || alignment != lifetime.alignment || isBuffer != lifetime.isBuffer ||
			startBatch != lifetime.startBatch || endBatch != lifetime.endBatch)
			return false;

		auto const groupIndex = group->second;
		IV_EVENT("iv_request epoch=%llu group=%u size=%llu align=%llu first=%u last=%u",
			gs_trace::id(m_Epoch), groupIndex, gs_trace::id(size), gs_trace::id(alignment), startBatch, endBatch);
		auto const& blocks = m_Groups[groupIndex].blocks;
		VmaVirtualAllocationCreateInfo info{};
		info.size = size;
		info.alignment = alignment;
		VmaVirtualAllocation handle = VK_NULL_HANDLE;
		uint32_t index = UINT32_MAX;
		for (size_t slot = 0; ; ++slot)
		{
			bool const grow = slot == blocks.size();
			if (grow)
			{
				auto const result = AddBlock(groupIndex, size, alignment);
				if (result != VK_SUCCESS)
				{
					CA_LOG_ERR("Vulkan virtual block expansion failed: {}", int(result));
					return false;
				}
			}
			index = blocks[slot];
			auto const& candidate = m_BlockPools[index];
			if (!candidate.virtualBlock || candidate.group != groupIndex || candidate.epoch != m_Epoch)
				return false;
			auto const result = vmaVirtualAllocate(candidate.virtualBlock, &info, &handle, &outOffset);
			if (result == VK_SUCCESS) break;
			if (grow || result != VK_ERROR_OUT_OF_DEVICE_MEMORY)
			{
				CA_LOG_ERR("Vulkan virtual allocation failed for resource {}: {}", resourceId, int(result));
				return false;
			}
		}

		auto& pool = m_BlockPools[index];
		if (outOffset > pool.capacity || size > pool.capacity - outOffset || outOffset % alignment)
			return false;
		VirtualResourceAllocation const alloc{handle, outOffset, size, endBatch, index, groupIndex, m_Epoch};
		m_ActiveVirtualAllocs.emplace(resourceId, alloc);
		m_PersistentVirtualAllocs.emplace(resourceId, alloc);
		IV_EVENT("iv_reserve epoch=%llu block=%u slot=%llu offset=%llu size=%llu align=%llu",
			gs_trace::id(m_Epoch), index, gs_trace::id(resourceId), gs_trace::id(outOffset),
			gs_trace::id(size), gs_trace::id(alignment));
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
				m_ResourceLifetimes.at(id).endBatch, index, pool.group, m_Epoch};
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
			IV_EVENT("iv_free epoch=%llu block=%u slot=%llu", gs_trace::id(alloc.epoch),
				alloc.blockIndex, gs_trace::id(it->first));
			it = m_ActiveVirtualAllocs.erase(it);
		}
	}

	uint64_t VulkanResourceAliasing::GetPeakVirtualUsage(uint32_t blockIndex) const
	{
		return blockIndex < m_BlockPools.size() ? m_BlockPools[blockIndex].peak : 0;
	}

	VkResult VulkanResourceAliasing::CommitVirtualAllocations()
	{
		auto& memoryManager = GetApp()->GetMemoryManager();
		auto const properties = GetPhysicalDevice().getMemoryProperties();
		auto const granularity = GetApp()->GetDeviceLimits().bufferImageGranularity;
		for (uint32_t index = 0; index < m_BlockCount; ++index)
		{
			auto& pool = m_BlockPools[index];
			if (!pool.peak) continue;
			if (pool.group >= m_Groups.size() || !pool.retired || pool.epoch != m_Epoch ||
				pool.peak > pool.capacity || pool.peak > GetApp()->MaxMemoryAllocationSize())
				return VK_ERROR_INITIALIZATION_FAILED;

			auto& group = m_Groups[pool.group];
			VkMemoryRequirements const req{pool.peak, pool.alignment, group.types};
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (index == 1 && m_BlockPools[0].physicalAllocation && placement_probe::Current() == placement_probe::Commit)
			{
				GS_EVENT("fault stage=%u", unsigned(placement_probe::Commit));
				return VK_ERROR_OUT_OF_DEVICE_MEMORY;
			}
#endif
			if (pool.physicalAllocation)
			{
				if (pool.deviceMemory && pool.memoryTypeIndex < properties.memoryTypeCount &&
					pool.isBufferPool == group.isBuffer && pool.granularity == granularity &&
					pool_rules::Reusable(req, pool.memoryTypeIndex,
						static_cast<VkMemoryPropertyFlags>(properties.memoryTypes[pool.memoryTypeIndex].propertyFlags),
						pool.blockOffset, pool.physicalSize, group.isBuffer, pool.mappedPtr != nullptr, pool.retired))
				{
					pool.retired = false;
					IV_EVENT("iv_backing epoch=%llu block=%u heap=%llu base=%llu bytes=%llu",
						gs_trace::id(m_Epoch), index, gs_trace::id(pool.deviceMemory),
						gs_trace::id(pool.blockOffset), gs_trace::id(pool.physicalSize));
					continue;
				}
				FreePhysicalBlock(index);
			}

			VmaAllocationCreateInfo create{};
			create.usage = VMA_MEMORY_USAGE_UNKNOWN;
			create.requiredFlags = pool_rules::RequiredProperties(group.isBuffer);
			if (group.isBuffer) create.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

			auto const type = static_cast<uint32_t>(std::countr_zero(group.types));
			VkMemoryRequirements const chosen{req.size, req.alignment, uint32_t{1} << type};
			VmaAllocationInfo info{};
			VmaAllocation allocation{};
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (placement_probe::blockFault == 1 && group.allocated == 1)
			{
				std::printf("[block] fault mode=1\n");
				return VK_ERROR_INITIALIZATION_FAILED;
			}
#endif
			auto const result = memoryManager.AllocateMemory(allocation, chosen, create, &info, nullptr, gpu_memory::Purpose::Graph);
			if (result == VK_ERROR_DEVICE_LOST) throw vk::DeviceLostError("Vulkan virtual graph pool");
			if (result != VK_SUCCESS) return result;
			auto const flags = static_cast<VkMemoryPropertyFlags>(properties.memoryTypes[type].propertyFlags);
			if (!allocation || !info.deviceMemory || info.memoryType != type || !pool_rules::Reusable(chosen, type, flags,
				info.offset, info.size, group.isBuffer, info.pMappedData != nullptr, true))
			{
				if (allocation) memoryManager.FreeMemory(allocation);
				return VK_ERROR_INITIALIZATION_FAILED;
			}

			pool.physicalAllocation = allocation;
			pool.deviceMemory = info.deviceMemory;
			pool.mappedPtr = info.pMappedData;
			pool.blockOffset = info.offset;
			pool.physicalSize = info.size;
			IV_EVENT("iv_backing epoch=%llu block=%u heap=%llu base=%llu bytes=%llu",
				gs_trace::id(m_Epoch), index, gs_trace::id(info.deviceMemory),
				gs_trace::id(info.offset), gs_trace::id(info.size));
			pool.memoryTypeIndex = info.memoryType;
			pool.isBufferPool = group.isBuffer;
			pool.granularity = granularity;
			pool.retired = false;
#if defined(CA_SHADER_LIFETIME_PROBES)
			if (placement_probe::traceBlocks)
			{
				++group.allocated;
				pool.allocationEpoch = m_Epoch;
				std::printf("[block] pool epoch=%llu group=%u block=%u capacity=%llu peak=%llu align=%llu memory=%llu base=%llu bytes=%llu\n",
					gs_trace::id(m_Epoch), pool.group, index, gs_trace::id(pool.capacity), gs_trace::id(pool.peak),
					gs_trace::id(pool.alignment), gs_trace::id(pool.deviceMemory), gs_trace::id(pool.blockOffset), gs_trace::id(pool.physicalSize));
			}
#endif
		}
		return VK_SUCCESS;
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
		if (blockIndex >= m_BlockCount) return nullptr;
		auto const& pool = m_BlockPools[blockIndex];
		return pool.epoch == m_Epoch && pool.virtualBlock && !pool.retired ? &pool : nullptr;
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
			if (pool.retired || !pool.peak || pool.epoch != m_Epoch) continue;
			recordPhysical(pool.physicalAllocation);
			if (pool.virtualBlock && !gpu_memory::Add(cycle.aliasVirtualBytes, pool.capacity))
				stats.Fail();
		}
	}
}
