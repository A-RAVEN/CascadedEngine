#pragma once
#include <ResourceManagment/MemoryManager.h>
#include <algorithm>
#include <vector>

namespace graphics_backend::graph_alias
{
	enum class Kind { Buffer, Constant, Texture };

	struct Use
	{
		GraphPlacement placement;
		ID3D12Resource* resource;
		Kind kind;
		uint32_t first;
		EGPUQueueType acquire;
		uint32_t direct = 0, compute = 0;
		bool supported = true;
		uint64_t identity = 0;
		bool sharedBuffer = false;

		void Touch(uint32_t batch, EGPUQueueTypeFlags queues)
		{
			if (queues & EGPUQueueType::eDirect) direct = (std::max)(batch, direct);
			if (queues & EGPUQueueType::eCompute) compute = (std::max)(batch, compute);
		}
	};

	using Edge = GraphOverlap;
	inline bool Build(std::vector<Use>& uses, std::vector<Edge>& edges)
	{
		std::sort(uses.begin(), uses.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
		std::vector<GraphPlacement> placements;
		placements.reserve(uses.size());
		for (auto const& use : uses)
		{
			if (!use.resource || !use.first || (!use.direct && !use.compute)) return false;
			placements.push_back(use.placement);
		}
		if (!AliasedMemoryAllocator::FindPredecessors(placements, edges)) return false;
		for (auto const& edge : edges)
		{
			auto const& old = uses[edge.before];
			auto const& next = uses[edge.after];
			if (old.direct >= next.first || old.compute >= next.first || !old.supported ||
				!next.supported || old.resource == next.resource) return false;
		}
		return true;
	}
}
