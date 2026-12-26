#include <GraphSubmissionProbe.h>
#include <ResourceManagement/VulkanFrameManager.h>
#include <RenderBackend_Vulkan.h>
#include <Utils/VulkanDebug.h>
#include <Utils/BackendProbes.h>
#ifdef CA_SHADER_LIFETIME_PROBES
#include <GraphCacheBudgetProbe.inl>
#endif
#include <string>

namespace graphics_backend
{
	// --- VulkanFrameBoundResourceManager ---

	void VulkanFrameBoundResourceManager::Init()
	{
		auto pApp = GetApp();

		pApp->InitSubObj(&m_CommandListManager);
		m_CommandListManager.Init();

		pApp->InitSubObj(&m_StagingMemoryManager);
		m_StagingMemoryManager.Init();

		m_DescriptorPool = nullptr;
		m_DirectFence = nullptr;
		m_ComputeFence = nullptr;
		m_CurrentMaxSets = 0;
		m_CurrentPoolSizes.clear();
	}

	void VulkanFrameBoundResourceManager::Release()
	{
		auto device = GetDevice();

		if (m_DescriptorPool)
		{
			device.destroyDescriptorPool(m_DescriptorPool);
			m_DescriptorPool = nullptr;
		}
		if (m_DirectFence)
		{
			device.destroyFence(m_DirectFence);
			m_DirectFence = nullptr;
		}
		if (m_ComputeFence)
		{
			device.destroyFence(m_ComputeFence);
			m_ComputeFence = nullptr;
		}
		m_StagingMemoryManager.Release();
		m_CommandListManager.Release();
	}

	void VulkanFrameBoundResourceManager::Reset()
	{
		m_CommandListManager.Reset();
		m_StagingMemoryManager.Reset();
	}

	void VulkanFrameBoundResourceManager::CreateFences()
	{
		auto device = GetDevice();
		vk::FenceCreateInfo fenceInfo{};
		if (!m_DirectFence) m_DirectFence = device.createFence(fenceInfo);
		SetVKObjectDebugName(GetDevice(), m_DirectFence, "Fence:direct");
		if (!m_ComputeFence) m_ComputeFence = device.createFence(fenceInfo);
		SetVKObjectDebugName(GetDevice(), m_ComputeFence, "Fence:compute");
	}

	void VulkanFrameBoundResourceManager::ResetDescriptorPool()
	{
		// vkResetDescriptorPool (Vulkan Spec §12.2.2):
		//   "Resetting a descriptor pool destroys all descriptor sets allocated from
		//    the pool and returns all pool resources to the available state."
		// All previously allocated vkDescriptorSet handles become invalid, and any
		// newly allocated sets from this pool start with blank (undefined) contents.
		// This is why BuildDescriptors() must fully rewrite every descriptor set
		// every frame — descriptor write caching is structurally infeasible under
		// the current per-frame pool reset architecture.
		if (m_DescriptorPool)
		{
			GetDevice().resetDescriptorPool(m_DescriptorPool);
		}
	}

	void VulkanFrameBoundResourceManager::EnsurePoolCapacity(
		uint32_t maxSets, castl::vector<vk::DescriptorPoolSize> const& poolSizes)
	{
		auto device = GetDevice();

		if (m_DescriptorPool)
		{
			bool sufficient = (m_CurrentMaxSets >= maxSets);
			if (sufficient)
			{
				for (auto const& needed : poolSizes)
				{
					bool found = false;
					for (auto const& existing : m_CurrentPoolSizes)
					{
						if (existing.type == needed.type && existing.descriptorCount >= needed.descriptorCount)
						{
							found = true;
							break;
						}
					}
					if (!found)
					{
						sufficient = false;
						break;
					}
				}
			}

			if (sufficient)
				return;

			device.destroyDescriptorPool(m_DescriptorPool);
			m_DescriptorPool = nullptr;
		}

		if (maxSets == 0 || poolSizes.empty())
			return;

		vk::DescriptorPoolCreateInfo poolInfo{};
		poolInfo.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
		poolInfo.maxSets = maxSets;
		poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
		poolInfo.pPoolSizes = poolSizes.data();

		try
		{
			m_DescriptorPool = device.createDescriptorPool(poolInfo);
			m_CurrentMaxSets = maxSets;
			m_CurrentPoolSizes = poolSizes;
		}
		catch (vk::SystemError const& e)
		{
			CA_LOG_ERR("VulkanFrameBoundResourceManager: Failed to create descriptor pool: {}", e.what());
		}
	}

	// --- VulkanFrameContext ---

	void VulkanFrameContext::Init()
	{
		auto pApp = GetApp();
		pApp->InitSubObj(&m_FrameBoundResourceManager);
		m_FrameBoundResourceManager.Init();
		m_FirstFrame = true;
	}

	void VulkanFrameContext::Release()
	{
		m_Semaphore.acquire();
		m_FrameBoundResourceManager.Release();
		m_Semaphore.release();

		auto device = GetDevice();
		for (auto& sem : m_AcquireSemaphores)
			if (sem) device.destroySemaphore(sem);
		m_AcquireSemaphores.clear();
	}

	void VulkanFrameContext::Reset()
	{
		m_Semaphore.release();
	}

	void VulkanFrameContext::Aquire()
	{
		{ graph_probe::Span wait(CA_GRAPH_STAGE("slotAcquire")); m_Semaphore.acquire(); }

		try
		{
			auto& resourceManager = m_FrameBoundResourceManager;

			if (!m_FirstFrame)
			{
				// Admission retired this slot's completed executor. Resetting the slot pool
				// discards its descriptor sets; the new graph writes each set anew.
				resourceManager.ResetDescriptorPool();
				resourceManager.Reset();
			}
			else
			{
				resourceManager.CreateFences();
				m_FirstFrame = false;
				// First frame: skip Reset() — all state (command buffers, fence, semaphore index)
				// is already default from Init(). Calling resetCommandPool on a never-used pool
				// may cause driver-specific issues on some GPU implementations.
			}
			resourceManager.GetStagingMemoryManager().BeginCycle();
		}
		catch (...)
		{
			m_Semaphore.release();
			throw;
		}
	}

	void VulkanFrameContext::EnsureWindowSync(uint32_t windowCount)
	{
		auto device = GetDevice();
		while (m_AcquireSemaphores.size() < windowCount)
		{
			vk::SemaphoreCreateInfo semaphoreInfo{};
			m_AcquireSemaphores.push_back(device.createSemaphore(semaphoreInfo));
		}
	}

	vk::Semaphore VulkanFrameContext::GetAcquireSync(uint32_t windowIdx) const
	{
		return m_AcquireSemaphores[windowIdx];
	}


	// --- VulkanGPUFrameManager ---

	void VulkanGPUFrameManager::Init(uint64_t maxFrameCount)
	{
		CA_ASSERT_BREAK(maxFrameCount > 0, "maxFrameCount must be > 0");
		m_MaxFrameContexts = maxFrameCount;
		m_NextContextIndex = 0;
		m_CachePressure = {};
		m_TrimCursor = {};

		auto pApp = GetApp();
		for (uint64_t i = 0; i < m_MaxFrameContexts; ++i)
		{
			auto pContext = castl::make_unique<VulkanFrameContext>();
			pApp->InitSubObj(pContext.get());
			pContext->Init();
			m_FrameContexts.push_back(castl::move(pContext));
		}
	}

	VulkanGPUFrameManager::PFrameContext VulkanGPUFrameManager::AquireFrameContext(uint64_t contextIndex)
	{
		VulkanFrameContext& context = *m_FrameContexts[contextIndex];
		context.Aquire();
		m_NextContextIndex = (contextIndex + 1) % m_MaxFrameContexts;

		return PFrameContext(&context, [](VulkanFrameContext* pContext)
		{
			if (pContext)
				pContext->Reset();
		});
	}

	void VulkanGPUFrameManager::TrimIdleUploadCache()
	{
		uint32_t heaps = 0;
		for (auto const& frame : m_FrameContexts)
			heaps |= frame->GetResourceManager().GetStagingMemoryManager().IdleHeapMask();
		if (!heaps) return;

		auto const native = GetApp()->GetMemoryManager().ReadDriverBudgets();
		for (uint32_t heap = 0; heap < VK_MAX_MEMORY_HEAPS; ++heap)
		{
			if (!(heaps & (uint32_t{1} << heap))) continue;
			auto const sample = CA_CACHE_BUDGET_OBSERVE(heap, (cache_budget::Reading{native.heapUsage[heap], native.heapBudget[heap]}));
			bool const active = m_CachePressure[heap].Update(sample);
			bool trimmed = false;
			if (active)
			{
				for (size_t i = 0; i < m_FrameContexts.size(); ++i)
				{
					auto const index = (m_TrimCursor[heap] + i) % m_FrameContexts.size();
					auto& staging = m_FrameContexts[index]->GetResourceManager().GetStagingMemoryManager();
					if (!staging.TrimIdlePage(heap)) continue;
					m_TrimCursor[heap] = (index + 1) % m_FrameContexts.size();
					trimmed = true;
					break;
				}
			}
			GS_EVENT("cachebudget domain=%u usage=%llu budget=%llu active=%u trimmed=%u",
				heap, sample.usage, sample.budget, unsigned(active), unsigned(trimmed));
		}
	}

	void VulkanGPUFrameManager::WaitIdle()
	{
		GetDevice().waitIdle();
	}

	void VulkanGPUFrameManager::Release()
	{
		for (auto& context : m_FrameContexts)
		{
			context->Release();
		}
		m_FrameContexts.clear();
	}
}
