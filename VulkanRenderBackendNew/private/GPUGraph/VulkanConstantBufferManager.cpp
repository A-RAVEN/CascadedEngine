#include <GPUGraph/VulkanConstantBufferManager.h>
#include <GPUGraph/VulkanGraphLocalResourceManager.h>
#include <VulkanObjects/VulkanConstantSource.h>

namespace graphics_backend
{
	uint64_t VulkanConstantBufferManager::GetOrCreateResourceId(
		VulkanConstantSource const* source,
		VulkanGraphLocalResourceManager& resourceManager,
		GPUBufferDescriptor const& desc, uint32_t firstBatch)
	{
		return m_CBufferResources.get_or_create(source, [&](VulkanConstantSource const* inKey) -> uint64_t
		{
			return resourceManager.RegisterTemporaryBuffer(desc, EBufferUsage::eConstantBuffer, firstBatch);
		})->second;
	}

	uint64_t VulkanConstantBufferManager::GetResourceId(VulkanConstantSource const* source) const
	{
		auto const* pValue = m_CBufferResources.try_get(source);
		return pValue ? *pValue : 0;
	}

	void VulkanConstantBufferManager::Clear()
	{
		m_CBufferResources.clear();
	}

	void VulkanConstantBufferManager::Release()
	{
		Clear();
	}
}
