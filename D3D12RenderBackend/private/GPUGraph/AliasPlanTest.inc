// Controlled inputs to the same interval, queue and split planners as real graphs.
// Identity tokens are never dereferenced or passed to D3D12.
static bool TestAttachmentHistory()
{
	using namespace graph_alias;
	auto const rgba = GPUTextureDescriptor::Create(3, 2, ETextureFormat::E_R8G8B8A8_UNORM);
	auto const ds = GPUTextureDescriptor::Create(3, 2, ETextureFormat::E_D32_SFLOAT_S8_UINT);
	auto const data = GPUDataTransfers::DataReference::Create(nullptr, 8, 0, 24, true);
	auto shortData = data, offset = data, stencil = data;
	shortData.dataSize = 23;
	offset.dstOffset = 1;
	stencil.dataSize = 48;
	if (CheckUpload(rgba, data, 32) != UploadCoverage::Complete ||
		CheckUpload(rgba, shortData, 32) != UploadCoverage::Invalid ||
		CheckUpload(rgba, offset, 32) != UploadCoverage::Invalid ||
		CheckUpload(rgba, data, 31) != UploadCoverage::Invalid ||
		CheckUpload(ds, stencil, 56) != UploadCoverage::Partial) return false;

	auto history = [&](bool clear, bool discard, bool load, int vertices = 0, bool restore = false) {
		GPUGraph graph;
		ImageHandle image(CANAME("stored"));
		graph.AllocImage(image, rgba);
		castl::vector<GPUExecutionBatch> batches(1);
		auto pass = [&](AttachmentConfig config) {
			batches.emplace_back().rasterPassRefs.push_back(static_cast<uint32_t>(graph.GetRenderPasses().size()));
			auto raster = RenderPass::New(image, config);
			if (config.loadOp == EAttachmentLoadOp::eDontCare && vertices)
			{
				auto draw = DrawCall::New();
				draw.Draw(vertices);
				if (vertices == 3) draw.Scissor(0, 0, 0, 0);
				raster.Batch(DrawCallBatch::New().DrawCall(draw));
			}
			graph.Rast(raster);
		};
		if (clear) pass(AttachmentConfig::Clear());
		if (discard) pass(AttachmentConfig::Create(EAttachmentLoadOp::eDontCare));
		if (restore) pass(AttachmentConfig::Clear());
		if (load) pass(AttachmentConfig::Create());
		return AttachmentsValid(graph, batches);
	};
	if (!history(true, false, true)) return false;
	// No draw, incomplete triangle, or an empty scissor. Discard invalidates even an earlier clear.
	for (int vertices : {0, 1, 3})
		if (!history(false, true, false, vertices) || history(false, true, true, vertices) ||
			history(true, true, true, vertices) || !history(false, true, true, vertices, true)) return false;
	auto upload = [&](bool depth, bool clear, size_t bytes, uint64_t dst) {
		GPUGraph graph;
		ImageHandle color(CANAME("upload-color")), z(CANAME("upload-depth"));
		graph.AllocImage(color, rgba);
		if (depth) graph.AllocImage(z, ds);
		std::array<uint8_t,48> input{};
		graph.ScheduleData(depth ? z : color, input.data(), bytes, dst, true);
		castl::vector<GPUExecutionBatch> batches(2);
		batches[1].transferPassRefs.push_back(0);
		if (clear)
		{
			graph.Rast(RenderPass::New(color, z, AttachmentConfig::Clear(), AttachmentConfig::ClearDepthStencil()));
			batches.emplace_back().rasterPassRefs.push_back(0);
		}
		batches.emplace_back().rasterPassRefs.push_back(clear ? 1u : 0u);
		if (depth) graph.Rast(RenderPass::New(color, z, AttachmentConfig::Clear(), AttachmentConfig::Create()));
		else graph.Rast(RenderPass::New(color, AttachmentConfig::Create()));
		return AttachmentsValid(graph, batches);
	};
	return upload(false,false,24,0) && !upload(false,false,23,0) && !upload(false,false,24,1) &&
		!upload(true,false,48,0) && upload(true,true,48,0);
}

static bool TestAliasAllocatorCycles(RenderBackend_D3D12* app)
{
	constexpr uint64_t unit = 65536;
	AliasedMemoryAllocator allocator(app, 4 * unit);
	struct Cleanup { AliasedMemoryAllocator& owner; ~Cleanup() { owner.Release(); } } cleanup{allocator};
	for (int pass = 0; pass != 3; ++pass)
	{
		uint64_t expected = 0;
		auto allocate = [&](uint64_t size) {
			auto desc = CD3DX12_RESOURCE_DESC::Buffer(size);
			auto info = app->GetDevice()->GetResourceAllocationInfo(0, 1, &desc);
			expected += (info.SizeInBytes + unit - 1) / unit * unit;
			allocator.AllocateGPUResource(desc, D3D12_HEAP_TYPE_DEFAULT);
		};
		if (pass == 0) { allocate(4 * unit); allocate(unit); }
		if (pass == 1) allocate(64);
		allocator.CommitAllocations();
		gpu_memory::Cycle cycle{};
		allocator.ReadMemoryUsage(cycle);
		printf("[alias] cycle step=%d allocations=%llu bytes=%llu expected=%llu bindings=%llu\n",
			pass, cycle.aliasAllocations, cycle.aliasBytes, expected, cycle.aliasBindings);
		if (cycle.aliasBytes != expected || cycle.aliasAllocations != 2u - pass ||
			cycle.aliasBindings != 2u - pass) return false;
		allocator.Reset();
	}
	return true;
}

static bool TestConstantPageHistory()
{
	using namespace graph_alias;
	constexpr auto D = EGPUQueueType::eDirect, K = EGPUQueueType::eCompute;
	struct Source final : D3D12ConstantSource
	{
		cacore::NameHash name = CANAME("shared-type");
		uint64_t bytes;
		explicit Source(uint64_t n) : bytes(n) {}
		cacore::NameHash const& GetStructTypeName() const override { return name; }
		uint64_t GetCBufferSize() const override { return bytes; }
		void Upload(std::span<unsigned char>) const override { throw std::logic_error("planning only"); }
	} initial(513), late(11), compute(25), later(7);

	castl::vector<GPUExecutionBatch> batches(5);
	auto& first = batches[1].batchRWStates.cBufferUsageStates;
	first[&initial] = D;
	first[&late] = D;
	first[&compute] = K;
	batches[3].batchRWStates.cBufferUsageStates[&late] = K;
	batches[3].batchRWStates.cBufferUsageStates[&later] = D;
	castl::unordered_map<ImageHandle, ResourceUsageRangeData> images;
	castl::unordered_map<BufferHandle, ResourceUsageRangeData> buffers;
	castl::unordered_map<D3D12ConstantSource const*, CBufferUsageData> lifetimes;
	BuildResourceUsageRanges(images, buffers, lifetimes, batches);
	GPUConstantBufferManager constants(nullptr);
	constants.Plan(lifetimes);
	auto const& pages = constants.Pages();
	auto const index = constants.GetSlice(&late).page;
	if (pages.size() != 3 || constants.GetSlice(&initial).page != index ||
		constants.GetSlice(&compute).page == index || constants.GetSlice(&later).page == index ||
		constants.GetConstantBufferOffset(&late) != 768 || pages[index].bytes != 1024 ||
		pages[index].first != 1 || pages[index].last != 3 || pages[index].acquire != D) return false;

	int tokens[6]{};
	auto* slot = reinterpret_cast<AliasedMemoryAllocator*>(&tokens[0]);
	auto* heap = reinterpret_cast<ID3D12Heap*>(&tokens[1]);
	std::vector<Use> uses;
	size_t i = 0;
	AppendConstantUses(uses, constants, batches, [&](BufferHandle const&) {
		auto const p = i++;
		return std::pair{GraphPlacement{slot, 1, heap, 0, 3, p, p+1},
			reinterpret_cast<ID3D12Resource*>(&tokens[p+2])};
	});
	if (uses.size() != pages.size() || uses[index].direct != 1 || uses[index].compute != 3) return false;
	auto* next = reinterpret_cast<ID3D12Resource*>(&tokens[5]);
	auto const placement = uses[index].placement;
	std::vector<Edge> edges;
	// Direct reuse while the second snapshot is still being read must fail.
	auto early = uses;
	early.push_back({placement, next, Kind::Buffer, 2, D, 2});
	if (Build(early, edges)) return false;
	uses.push_back({placement, next, Kind::Buffer, 4, D, 4});
	if (!Build(uses, edges) || edges.size() != 1) return false;
	Order(uses, edges, batches);
	if (!batches[4].directHandoff.AnyBarrier() || !batches[4].directWaitingComputeBatches.count(3) ||
		!(batches[3].releaseBarriersEmitFenceQueues & K)) return false;

	for (uint64_t invalid : std::array<uint64_t, 3>{0, 65537, UINT64_MAX})
	{
		late.bytes = invalid;
		try { constants.Plan(lifetimes); return false; }
		catch (std::invalid_argument const&) {}
	}
	return true;
}

extern "C" __declspec(dllexport) bool TestAliasPlans()
{
	using namespace graph_alias;
	if (!TestAttachmentHistory() || !TestConstantPageHistory()) return false;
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
	// Moving two reads onto a separate shared page can cause a Direct owner
	// to reuse an unrelated Compute predecessor's hole. Test actual edges.
	{
		std::vector<Use> indirect{use(0,1,0,4), use(1,1,4,8), use(2,3,0,4)};
		indirect[0].acquire = K;
		indirect[0].direct = 0;
		indirect[0].compute = 2;
		indirect[1].direct = 4;
		std::vector<Edge> overlap;
		if (!Build(indirect, overlap) || overlap.size() != 1) return false;
		auto& prior = indirect[overlap[0].before];
		auto& later = indirect[overlap[0].after];
		auto isolate = [&] { return NeedsPageIsolation(HasPackedBuffer(indirect), prior, later); };
		if (isolate()) return false;
		for (auto& u : indirect)
		{
			u.sharedBuffer = true;
			if (!isolate()) return false;
			u.sharedBuffer = false;
		}
		later.sharedBuffer = true;
		later.acquire = K;
		later.direct = 0;
		later.compute = 3;
		if (isolate()) return false;
		prior.Touch(1, D);
		if (!isolate()) return false;
	}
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
