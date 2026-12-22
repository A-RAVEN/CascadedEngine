// Controlled inputs to the same interval, queue and split planners as real graphs.
// Identity tokens are never dereferenced or passed to D3D12.
extern "C" __declspec(dllexport) bool TestAliasPlans()
{
	using namespace graph_alias;
	constexpr auto D = EGPUQueueType::eDirect, K = EGPUQueueType::eCompute;
	int tokens[10]{};
	auto* slot = reinterpret_cast<AliasedMemoryAllocator*>(&tokens[0]);
	auto* heap = reinterpret_cast<ID3D12Heap*>(&tokens[1]);
	auto use = [&](int id, uint32_t first, uint64_t begin, uint64_t end) {
		return Use{{slot, 1, heap, 0, 8, begin, end}, reinterpret_cast<ID3D12Resource*>(&tokens[id+2]),
			Kind::Buffer, first, D, first};
	};
	std::vector<Use> uses{use(0,1,0,4), use(1,1,4,8), use(2,3,2,6), use(3,4,0,2), use(4,5,6,8)};
	uses[0].Touch(2, K);
	std::vector<Edge> edges;
	if (!Build(uses, edges) || edges.size()!=4) return false;
	auto edge = [&](uint64_t lo, uint64_t hi, int old, int next) {
		return std::any_of(edges.begin(), edges.end(), [&](Edge const& e) {
			return e.begin == lo && e.end == hi && uses[e.before].resource == reinterpret_cast<ID3D12Resource*>(&tokens[old+2]) &&
				uses[e.after].resource == reinterpret_cast<ID3D12Resource*>(&tokens[next+2]);
		});
	};
	if (!edge(2,4,0,2) || !edge(4,6,1,2) || !edge(0,2,0,3) || !edge(6,8,1,4)) return false;
	castl::vector<GPUExecutionBatch> batches(6);
	Order(uses, edges, batches);
	if (!batches[3].directHandoff.AnyBarrier() || !batches[3].directWaitingComputeBatches.count(2) ||
		!batches[4].directWaitingComputeBatches.count(2) || !batches[5].directWaitingComputeBatches.empty() ||
		CanSplitInRange(batches, 1, 4) || AcquisitionQueue(D | K) != D) return false;
	for (int reason = 0; reason < 3; ++reason)
	{
		castl::vector<GPUExecutionBatch> isolated(3);
		if (!CanSplitInRange(isolated, 0, 2)) return false;
		if (reason == 0) isolated[1].aliasBoundary = true;
		if (reason == 1) isolated[1].directHandoff.AddGlobalBarrier();
		if (reason == 2) isolated[1].computeHandoff.AddGlobalBarrier();
		if (CanSplitInRange(isolated, 0, 2)) return false;
		ResolveBufferSplits(isolated, {{0, 2, D, BufferHandle(CANAME("split-boundary")),
			{D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_VERTEX_SHADING,
			 D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_VERTEX_BUFFER, uses[0].resource, 0, ULLONG_MAX}}});
		auto const& full = isolated[2].aquireBarriers.bufferBarriers;
		if (isolated[0].releaseBarriers.AnyBarrier() || full.size() != 1 ||
			full.front().second.SyncBefore != D3D12_BARRIER_SYNC_COPY ||
			full.front().second.SyncAfter != D3D12_BARRIER_SYNC_VERTEX_SHADING) return false;
	}
	for (auto format : {DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D32_FLOAT_S8X24_UINT})
	{
		bool const stencil = format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
		auto clear = DepthAttachment(format, AttachmentConfig::ClearDepthStencil(.375f, 17));
		auto load = DepthAttachment(format, AttachmentConfig::Create());
		auto discard = DepthAttachment(format, AttachmentConfig::Create(EAttachmentLoadOp::eDontCare, EAttachmentStoreOp::eDontCare));
		for (bool testStencil : {false, true})
		{
			auto begin = [=](auto const& d) { return testStencil ? d.StencilBeginningAccess : d.DepthBeginningAccess; };
			auto end = [=](auto const& d) { return testStencil ? d.StencilEndingAccess.Type : d.DepthEndingAccess.Type; };
			if (testStencil && !stencil)
			{
				for (auto* d : {&clear, &load, &discard})
					if (begin(*d).Type != D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_NO_ACCESS ||
						end(*d) != D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_NO_ACCESS) return false;
				continue;
			}
			auto value = begin(clear).Clear.ClearValue;
			if (begin(clear).Type != D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR ||
				value.Format != format || value.DepthStencil.Depth != .375f || value.DepthStencil.Stencil != 17 ||
				end(clear) != D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE ||
				begin(load).Type != D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE ||
				end(load) != D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE ||
				begin(discard).Type != D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_DISCARD ||
				end(discard) != D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD) return false;
		}
	}
	uses = {use(0,1,0,4), use(1,1,1,3)};
	if (Build(uses, edges)) return false;
	uses[1].placement.heap = reinterpret_cast<ID3D12Heap*>(&tokens[9]);
	if (!Build(uses, edges) || !edges.empty()) return false;
	uses[1].placement.cycle++;
	if (Build(uses, edges)) return false;
	uses[1].placement.cycle--;
	uses[1].placement.bytes = UINT64_MAX;
	uses[1].placement.base = 1;
	return !Build(uses, edges);
}
