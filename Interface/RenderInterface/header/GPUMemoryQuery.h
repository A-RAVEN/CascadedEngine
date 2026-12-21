#pragma once

#include "CRenderBackend.h"
#include "GPUMemoryStatistics.h"

namespace graphics_backend
{
	inline gpu_memory::Snapshot QueryGPUMemory(CRenderBackend& backend, gpu_memory::Mode mode,
		std::string_view phase) noexcept
	{
		if (auto* provider = dynamic_cast<gpu_memory::Provider*>(&backend))
			return provider->CaptureMemory(mode, phase);
		return {};
	}
}
