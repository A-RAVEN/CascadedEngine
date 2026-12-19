#pragma once
#include "GPUGraph.h"

namespace graphics_backend
{
	// The backend owns one of these per in-flight submission. Reserve before
	// submitting anything. After a successful enqueue only noexcept reference
	// copies are allowed, even when no fence signal could be issued afterwards.
	class ShaderSubmission
	{
		struct Range
		{
			size_t begin = 0, end = 0;
			bool accepted = false;
		};
		std::vector<RecordedParameters> records_;
		std::vector<Range> raster_, compute_;
	public:
		void Prepare(GPUGraph const& graph)
		{
			Clear();
			size_t n = graph.GetRenderPasses().size() + graph.GetComputePasses().size();
			for (auto const& pass : graph.GetRenderPasses()) n += pass.GetDrawCallBatches().size();
			for (auto const& pass : graph.GetComputePasses()) n += pass.dispatchs.size();
			records_.reserve(n);
			raster_.reserve(graph.GetRenderPasses().size());
			compute_.reserve(graph.GetComputePasses().size());
			auto remember = [&](RecordedParameters const& call, ShaderInfo const& shader)
			{
				auto& lease = records_.emplace_back(call);
				if (!lease.program_) lease.program_ = graph.ShaderVersion(shader, call);
			};
			for (auto const& pass : graph.GetRenderPasses())
			{
				auto begin = records_.size();
				records_.push_back(pass);
				for (auto const& call : pass.GetDrawCallBatches())
				{
					auto const& shader = call.pipelineStateDesc.m_ShaderInfo;
					remember(call, shader.isValid() ? shader : pass.GetPipelineStates().m_ShaderInfo);
				}
				raster_.push_back({begin, records_.size()});
			}
			for (auto const& pass : graph.GetComputePasses())
			{
				auto begin = records_.size();
				records_.push_back(pass);
				for (auto const& call : pass.dispatchs) remember(call, call.m_ShaderInfo);
				compute_.push_back({begin, records_.size()});
			}
		}

		void Clear()
		{
			records_.clear();
			raster_.clear();
			compute_.clear();
		}

		void DropUnsubmitted() noexcept
		{
			for (auto* table : { &raster_, &compute_ })
				for (auto const& range : *table)
					if (!range.accepted)
						for (auto i = range.begin; i != range.end; ++i)
							records_[i] = {};
		}

		template<class Batch>
		bool Accept(GPUGraph const& graph, Batch const& batch, bool compute, bool separateCompute) noexcept
		{
			bool accepted = false;
			if (!compute)
				for (auto index : batch.rasterPassRefs) accepted = raster_[index].accepted = true;
			for (auto index : batch.computePassRefs)
				if ((graph.GetComputePasses()[index].asyncCompute && separateCompute) == compute)
					accepted = compute_[index].accepted = true;
			return accepted;
		}
	};
}
