#include <PipelineLibrary/PipelineLibraryCache.h>
#include <RenderBackend_Vulkan.h>
#include <Utils/VulkanDebug.h>
#include <CACore/CAHash.h>

namespace graphics_backend
{
	void PipelineLibraryCache::Init()
	{
		CA_LOG_INFO("PipelineLibraryCache initialized");
	}

	void PipelineLibraryCache::Release()
	{
		ClearCache();
		CA_LOG_INFO("PipelineLibraryCache released - final stats: hits={}, misses={}"
			, m_CacheHits, m_CacheMisses);
	}

	size_t PipelineLibraryCache::GenerateHashKey(RenderStateCombination const& state) const
	{
		// Combine all state into a single hash
		size_t hash = 0;

		// Hash vertex bindings
		for (auto const& binding : state.vertexBindings)
		{
			hash = cacore::hash_combine(hash, binding.binding);
			hash = cacore::hash_combine(hash, binding.stride);
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(binding.inputRate));
		}

		// Hash vertex attributes
		for (auto const& attr : state.vertexAttributes)
		{
			hash = cacore::hash_combine(hash, attr.location);
			hash = cacore::hash_combine(hash, attr.binding);
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(attr.format));
			hash = cacore::hash_combine(hash, attr.offset);
		}

		// Hash topology
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.topology));

		// Hash blend attachments (all 8 fields)
		for (auto const& blend : state.blendAttachments)
		{
			hash = cacore::hash_combine(hash, blend.blendEnable ? 1u : 0u);
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(blend.srcColorBlendFactor));
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(blend.dstColorBlendFactor));
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(blend.srcAlphaBlendFactor));
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(blend.dstAlphaBlendFactor));
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(blend.colorBlendOp));
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(blend.alphaBlendOp));
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(blend.colorWriteMask));
		}

		// Hash formats
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.depthFormat));
		for (auto const& fmt : state.colorFormats)
			hash = cacore::hash_combine(hash, static_cast<uint32_t>(fmt));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.sampleCount));

		// Hash depth/stencil state
		hash = cacore::hash_combine(hash, state.depthTestEnable ? 1u : 0u);
		hash = cacore::hash_combine(hash, state.depthWriteEnable ? 1u : 0u);
		hash = cacore::hash_combine(hash, state.stencilTestEnable ? 1u : 0u);
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.depthCompareOp));
		// Hash stencil front (7 fields)
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.stencilFront.failOp));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.stencilFront.passOp));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.stencilFront.depthFailOp));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.stencilFront.compareOp));
		hash = cacore::hash_combine(hash, state.stencilFront.compareMask);
		hash = cacore::hash_combine(hash, state.stencilFront.writeMask);
		hash = cacore::hash_combine(hash, state.stencilFront.reference);
		// Hash stencil back (7 fields)
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.stencilBack.failOp));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.stencilBack.passOp));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.stencilBack.depthFailOp));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.stencilBack.compareOp));
		hash = cacore::hash_combine(hash, state.stencilBack.compareMask);
		hash = cacore::hash_combine(hash, state.stencilBack.writeMask);
		hash = cacore::hash_combine(hash, state.stencilBack.reference);

		// Hash primitiveRestartEnable
		hash = cacore::hash_combine(hash, state.primitiveRestartEnable ? 1u : 0u);

		// Hash rasterization state. Without these, two passes that share a shader but differ in
		// cullMode/frontFace/polygonMode/depthClampEnable would collide on the same key and bind the
		// first-built VkPipeline (wrong culling/front-face/depth-clamp). lineWidth is omitted because
		// the backend hardcodes it to 1.0f and never reads a per-pass value.
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.polygonMode));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.cullMode));
		hash = cacore::hash_combine(hash, static_cast<uint32_t>(state.frontFace));
		hash = cacore::hash_combine(hash, state.depthClampEnable ? 1u : 0u);

		// Hash shader hashes
		for (uint32_t i = 0; i < 8; ++i)
		{
			hash = cacore::hash_combine(hash, state.vertexShaderHash.data[i]);
			hash = cacore::hash_combine(hash, state.fragmentShaderHash.data[i]);
		}

		return hash;
	}

	vk::Pipeline PipelineLibraryCache::TryGetCachedPipeline(size_t hashKey) const
	{
		auto it = m_PipelineCache.find(hashKey);
		if (it != m_PipelineCache.end())
		{
			++m_CacheHits;
			if (VerboseFrameLogsEnabled())
				CA_LOG_INFO("PipelineLibraryCache: Cache hit for key {}", hashKey);
			return it->second;
		}

		++m_CacheMisses;
		return nullptr;
	}

	void PipelineLibraryCache::CachePipeline(size_t hashKey, vk::Pipeline pipeline)
	{
		if (!pipeline)
		{
			CA_LOG_WARN("PipelineLibraryCache: Attempting to cache null pipeline");
			return;
		}

		m_PipelineCache[hashKey] = pipeline;
		CA_LOG_INFO("PipelineLibraryCache: Cached pipeline for key {} (total: {})"
			, hashKey, m_PipelineCache.size());
	}

	void PipelineLibraryCache::ClearCache()
	{
		// F24: this cache holds NON-OWNING references. Every pipeline stored here was
		// created by VulkanPipelineLibrary (LinkPipeline / CreateMonolithicPipeline) and
		// is already tracked in its m_CreatedPipelines for unified destruction at Release.
		// Destroying them here too would double-destroy the same handles (vkDestroyPipeline).
		m_PipelineCache.clear();
		CA_LOG_INFO("PipelineLibraryCache: Cache cleared (references only, pipelines owned by VulkanPipelineLibrary)");
	}
}
