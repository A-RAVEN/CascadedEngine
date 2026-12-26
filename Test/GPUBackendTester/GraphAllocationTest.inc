namespace graph_allocation_test
{
	constexpr auto rgba8 = ETextureFormat::E_R8G8B8A8_UNORM;
	constexpr auto d32 = ETextureFormat::E_D32_SFLOAT;
	using Graph = castl::shared_ptr<GPUGraph>;

	void Require(bool ok, std::string const& detail)
	{
		if (!ok) throw std::runtime_error("TestGraphAllocation: " + detail);
	}

	struct Fixture
	{
		TestContext& ctx;
		CRenderBackend& backend;
		TaskScheduler* scheduler;

#ifdef CA_SHADER_LIFETIME_PROBES
		bool (*inject)(unsigned) noexcept = nullptr;

		gpu_memory::Snapshot Capture(char const* phase) const
		{
			auto result = QueryGPUMemory(backend, gpu_memory::Mode::Summary, phase);
			Require(result.status == gpu_memory::Status::Ready && !result.contexts.empty(),
				std::string("memory statistics unavailable at ") + phase);
			return result;
		}

		void ReportBlockCycle(gpu_memory::Snapshot const& before, gpu_memory::Snapshot const& after, bool failed) const
		{
			Require(after.instance == before.instance && after.generation == before.generation &&
				after.contexts.size() == before.contexts.size(), "backend changed during graph submission");
			unsigned changed = 0;
			for (auto const& slot : after.contexts)
			{
				auto previous = std::find_if(before.contexts.begin(), before.contexts.end(),
					[&](auto const& c) { return c.slot == slot.slot; });
				Require(previous != before.contexts.end(), "unknown graph slot");
				auto const& cycle = slot.current;
				if (cycle.sequence == previous->current.sequence) continue;
				Require(cycle.sequence > previous->current.sequence, "graph slot sequence did not advance");
				++changed;
				std::cout << "[block-test] slot=" << slot.slot << " sequence=" << cycle.sequence << std::endl;
				std::cout << "[block-test] physical=" << cycle.aliasBytes << " virtual=" << cycle.aliasVirtualBytes
					<< " allocations=" << cycle.aliasAllocations << " bindings=" << cycle.aliasBindings << std::endl;
				if (failed)
					Require(!cycle.aliasRequested && !cycle.aliasUnknown && !cycle.aliasReusedBindings &&
						!cycle.aliasUnreferenced, "failed graph retained binding statistics");
			}
			Require(changed == 1, "expected one new graph cycle");
			if (!failed) return;
			// Fault cases are the first graph in an isolated process. No older
			// graph should retire and hide new objects in an aggregate reduction.
			auto totals = [](gpu_memory::Snapshot const& snapshot) {
				gpu_memory::Group result{};
				for (auto const& group : snapshot.groups)
					if (group.purpose == gpu_memory::Purpose::Graph)
					{
						result.objects += group.objects;
						result.allocations += group.allocations;
					}
				return result;
			};
			auto const a = totals(before), b = totals(after);
			std::cout << "[block-test] objectsBefore=" << a.objects << " objectsAfter=" << b.objects
				<< " allocationsBefore=" << a.allocations << " allocationsAfter=" << b.allocations << std::endl;
			Require(!a.objects && !b.objects && !a.allocations && !b.allocations,
				"graph objects or allocations still live");
		}

		void CheckRelease(gpu_memory::Snapshot const& before, gpu_memory::Snapshot const& after) const
		{
			Require(after.instance == before.instance && after.generation == before.generation &&
				after.contexts.size() == before.contexts.size(), "backend changed on allocation failure");
			auto graphTotals = [](gpu_memory::Snapshot const& snapshot) {
				gpu_memory::Group total{};
				for (auto const& group : snapshot.groups)
					if (group.purpose == gpu_memory::Purpose::Graph)
					{
						total.allocated += group.allocated;
						total.objects += group.objects;
						total.allocations += group.allocations;
					}
				return total;
			};
			auto const initial = graphTotals(before), final = graphTotals(after);
			std::cout << "[alloc-test] graphBefore=" << initial.allocated << " graphAfter=" << final.allocated
				<< " slots=" << after.contexts.size() << " objectsBefore=" << initial.objects
				<< " objectsAfter=" << final.objects << " allocationsBefore=" << initial.allocations
				<< " allocationsAfter=" << final.allocations << std::endl;
			// Retiring storage preserves the cycle statistics as historical observations.
			// A failed acquisition may retire another completed slot without reusing it.
			gpu_memory::Group retired{};
			for (auto const& slot : after.contexts)
			{
				auto previous = std::find_if(before.contexts.begin(), before.contexts.end(),
					[&](auto const& c) { return c.slot == slot.slot; });
				Require(previous != before.contexts.end(), "unknown memory slot");
				auto const& old = previous->current;
				auto const& cycle = slot.current;
				std::cout << "[alloc-slot] id=" << slot.slot << " old=" << old.sequence << " next=" << cycle.sequence
					<< " oldRetired=" << previous->storageRetired << " nextRetired=" << slot.storageRetired
					<< " oldBytes=" << old.aliasBytes << " nextBytes=" << cycle.aliasBytes
					<< " oldBindings=" << old.aliasBindings << " nextBindings=" << cycle.aliasBindings
					<< " oldAllocations=" << old.aliasAllocations << " nextAllocations=" << cycle.aliasAllocations
					<< " oldVirtual=" << old.aliasVirtualBytes << " nextVirtual=" << cycle.aliasVirtualBytes << std::endl;
				bool const replaced = cycle.sequence != old.sequence;
				if (!previous->storageRetired && (slot.storageRetired || replaced))
				{
					retired.allocated += old.aliasBytes;
					retired.objects += old.aliasBindings;
					retired.allocations += old.aliasAllocations;
				}
				if (!replaced)
				{
					Require((!previous->storageRetired || slot.storageRetired) &&
						old.aliasBytes == cycle.aliasBytes && old.aliasBindings == cycle.aliasBindings &&
						old.aliasAllocations == cycle.aliasAllocations && old.aliasVirtualBytes == cycle.aliasVirtualBytes,
						"untouched graph cycle changed during failed submission");
					continue;
				}
				Require(cycle.sequence > old.sequence, "failed graph cycle regressed");
				Require(!cycle.aliasBindings && !cycle.aliasAllocations && !cycle.aliasBytes &&
					!cycle.aliasVirtualBytes, "failed slot retained graph allocations");
			}
			auto balanced = [](uint64_t before, uint64_t released, uint64_t after) {
				return released <= before && before - released == after;
			};
			Require(balanced(initial.allocated, retired.allocated, final.allocated) &&
				balanced(initial.objects, retired.objects, final.objects) &&
				balanced(initial.allocations, retired.allocations, final.allocations), "graph allocation balance mismatch");
		}
#endif

		void Submit(Graph const& graph, GraphError expected = GraphError::None, unsigned fault = 0,
			[[maybe_unused]] bool reportBlocks = false) const
		{
#ifdef CA_SHADER_LIFETIME_PROBES
			gpu_memory::Snapshot before;
			if (expected != GraphError::None || reportBlocks)
			{
				if (expected != GraphError::None) backend.WaitIdle();
				before = Capture("allocation.before");
				if (fault) Require(inject(fault), "injection failed");
			}
#endif
			auto const r = ExecuteGraphDeferred(backend, scheduler, graph);
			std::cout << "[alloc-test] status=" << int(r.status) << " error=" << int(r.error)
				<< " submits=" << r.submissions << " mask=" << r.submittedMask << " signaled=" << r.signaledMask
				<< " completed=" << r.completedMask << " points=" << int(!r.points.Empty())
				<< " present=" << r.presentAttempts << std::endl;
#ifdef CA_SHADER_LIFETIME_PROBES
			gpu_memory::Snapshot after;
			if (expected != GraphError::None || reportBlocks)
				after = Capture(r.error == GraphError::None ? "allocation.submitted" : "allocation.failed");
			if (reportBlocks) ReportBlockCycle(before, after, r.error != GraphError::None);
#endif
			Require(!r.presentAttempts && !r.presentSuccesses && r.error == expected, "unexpected offscreen result");
			if (expected != GraphError::None)
			{
				auto const status = expected == GraphError::Validation ? GraphStatus::Rejected : GraphStatus::Failed;
				Require(r.status == status && !r.submissions && !r.submittedMask && !r.signaledMask &&
					!r.completedMask && r.points.Empty(), "failed graph submitted or signaled work");
#ifdef CA_SHADER_LIFETIME_PROBES
				CheckRelease(before, after);
#endif
				return;
			}
			Require(r.status == GraphStatus::Success && r.submissions && r.submittedMask &&
				r.submittedMask == r.signaledMask && !r.points.Empty(), "missing submission or signal");
			Require(WaitGraphPoints(backend, r.points, 15'000'000'000ull) == GPUWaitStatus::Complete,
				"graph completion failed");
			std::cout << "[alloc-test] complete=1" << std::endl;
		}

		template<class V>
		BufferHandle Vertices(GPUGraph& graph, std::array<V, 3> const& data) const
		{
			auto buffer = backend.CreateGPUBuffer(EBufferUsage::eVertexBuffer | EBufferUsage::eDataDst, 3, sizeof(V));
			Require(bool(buffer), "vertex buffer creation failed");
			BufferHandle handle(buffer);
			graph.ScheduleData(handle, data);
			return handle;
		}

		ImageHandle Sample(GPUGraph& graph, ImageHandle const& source, uint32_t w, uint32_t h,
			ETextureAspect aspect = ETextureAspect::eDefault, bool feedback = false) const
		{
			struct V { float xyz[3], uv[2]; };
			std::array<V, 3> const quad{{
				{{-1,-1,.5f},{0,1}}, {{3,-1,.5f},{2,1}}, {{-1,3,.5f},{0,-1}}
			}};
			auto const screen = Vertices(graph, quad);
			auto const layout = VertexInputsDescriptor::Create(sizeof(V), {
				VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
				VertexAttribute::Create(offsetof(V,uv), VertexInputFormat::eR32G32_SFloat, CANAME("TEXCOORD")) }, false);
			auto params = backend.CreateShaderStruct(CANAME("SamplingTextureData"));
			Require(bool(params), "missing sampling parameters");
			params->SetImage(CANAME("testTexture"), source, GPUTextureView::Create(0, 1, 0, 1, aspect));
			params->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());
			auto target = feedback ? source : CreateCaptureRT(ctx, w, h);
			Require(feedback || bool(target.GetExternalManagedTexture()), "sampling target creation failed");
			graph.Rast(RenderPass::New(target, AttachmentConfig::Clear())
				.SetShaderInfo({CAPATH("Shaders/Test/TestBlitToScreenPass")}).SetParam(CANAME("textureData"), params)
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), screen).Draw(3))));
			return target;
		}

		std::vector<uint8_t> Read(ImageHandle const& target, uint32_t w, uint32_t h) const
		{
			std::vector<uint8_t> bytes(static_cast<size_t>(GetImageByteSize(w, h, rgba8)));
			auto token = backend.Readback(target, bytes);
			Require(bool(token), "image readback rejected");
			token->Wait();
			Require(token->IsReady(), "image readback incomplete");
			return bytes;
		}

		static constexpr uint32_t side = 64;
		void Pixel(std::vector<uint8_t> const& bytes, unsigned x, unsigned y, int r, int g, int b) const
		{
			auto const p = PixelAtRGBA(bytes, side, side, float(x), float(y));
			std::cout << "[alloc-test] pixel x=" << x << " y=" << y << " rgba=" << int(p[0]) << ','
				<< int(p[1]) << ',' << int(p[2]) << ',' << int(p[3]) << std::endl;
			Require(std::abs(p[0] - r) <= 1 && std::abs(p[1] - g) <= 1 && std::abs(p[2] - b) <= 1 &&
				p[3] == 255, "unexpected draw or clear pixel");
		}

		static int ClearRed(unsigned i) { return 32 + int((37u * i) % 192); }

		std::vector<ImageHandle> AddColor(Graph const& graph, uint32_t width, uint32_t height,
			ETextureFormat format, unsigned count, bool sampled, bool rename = false) const
		{
			Require(width && height && count, "empty color fixture");
			struct V { float xyz[3]; };
			auto triangle = [&](float center) {
				return Vertices(*graph, std::array<V, 3>{{
					{{center-.4f,-.8f,.5f}}, {{center+.4f,-.8f,.5f}}, {{center,.8f,.5f}}
				}});
			};
			auto const left = triangle(-.5f), right = triangle(.5f);
			auto const layout = VertexInputsDescriptor::Create(sizeof(V), {
				VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")) }, false);
			std::vector<ImageHandle> images, outputs;
			for (unsigned i = 0; i < count; ++i)
			{
				auto const prefix = rename ? "renamed-target-" : "allocation-image-";
				images.emplace_back(cacore::NameHash((prefix + std::to_string(i)).c_str()));
				graph->AllocImage(images.back(), GPUTextureDescriptor::Create(width, height, format));
			}
			// All images must stay live across the two rounds. Sampling is a
			// separate suffix, never a dependency of the attachment-only case.
			for (unsigned round = 0; round < 2; ++round)
				for (unsigned i = 0; i < count; ++i)
				{
					auto config = round ? AttachmentConfig::Create(EAttachmentLoadOp::eLoad, EAttachmentStoreOp::eStore)
						: AttachmentConfig::Clear(GraphicsClearValue::ClearColor(ClearRed(i)/255.f,0,1,1),
							EAttachmentStoreOp::eStore);
					graph->Rast(RenderPass::New(images[i], config)
						.SetShaderInfo({CAPATH("Shaders/Test/TestNaiveTriangle")})
						.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
							.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), round ? right : left).Draw(3))));
				}
			if (sampled)
				for (auto const& image : images) outputs.push_back(Sample(*graph, image, side, side));
			return outputs;
		}

		void CheckColor(std::vector<ImageHandle> const& outputs) const
		{
			for (unsigned i = 0; i < outputs.size(); ++i)
			{
				auto const bytes = Read(outputs[i], side, side);
				Pixel(bytes, 16, 32, 255, 0, 0);
				Pixel(bytes, 48, 32, 255, 0, 0);
				Pixel(bytes, 32, 32, ClearRed(i), 0, 26);
			}
		}

		void Color(uint32_t width, uint32_t height, ETextureFormat format, unsigned count, bool sampled,
			unsigned fault = 0) const
		{
			auto graph = castl::make_shared<GPUGraph>();
			auto outputs = AddColor(graph, width, height, format, count, sampled);
			Submit(graph, !fault ? GraphError::None : fault == 1 ? GraphError::Validation : GraphError::Acquire, fault);
			CheckColor(outputs);
		}

		void Depth(bool sampled) const
		{
			auto graph = castl::make_shared<GPUGraph>();
			auto color = CreateCaptureRT(ctx, side, side);
			Require(bool(color.GetExternalManagedTexture()), "depth witness creation failed");
			ImageHandle depth(CANAME("allocation-depth"));
			graph->AllocImage(depth, GPUTextureDescriptor::Create(side, side, d32));
			struct V { float xyz[3], rgb[3]; };
			auto const layout = VertexInputsDescriptor::Create(sizeof(V), {
				VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
				VertexAttribute::Create(offsetof(V,rgb), VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")) }, false);
			CPipelineStateObject pipeline{};
			pipeline.depthStencilStates = DepthStencilStates::NormalOpaque();
			for (unsigned pass = 0; pass < 2; ++pass)
			{
				float const r = pass ? .9f : .25f, z = pass ? .5f : .25f, red = pass ? 0.f : 1.f;
				auto const buffer = Vertices(*graph, std::array<V, 3>{{
					{{-r,-r,z},{red,1-red,0}}, {{r,-r,z},{red,1-red,0}}, {{0,r,z},{red,1-red,0}}
				}});
				graph->Rast(RenderPass::New(color, depth,
					pass ? AttachmentConfig::Create() : AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,1,1)),
					pass ? AttachmentConfig::Create() : AttachmentConfig::ClearDepthStencil(1, 0, EAttachmentStoreOp::eStore))
					.SetShaderInfo({CAPATH("Shaders/Test/TestSimpleTriangle")})
					.Batch(DrawCallBatch::New().SetPipelineState(pipeline).VertexStream(CANAME("v"), layout)
						.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), buffer).Draw(3))));
			}
			auto target = sampled ? Sample(*graph, depth, side, side, ETextureAspect::eDepth) : color;
			Submit(graph);
			auto const bytes = Read(target, side, side);
			Pixel(bytes, 32, 32, sampled ? 64 : 255, 0, 0);
			Pixel(bytes, 42, 32, sampled ? 128 : 0, sampled ? 0 : 255, 0);
			Pixel(bytes, 2, 32, sampled ? 255 : 0, 0, sampled ? 0 : 255);
		}

		enum class UploadMode { Copy, Sample, InvalidUav, FinalizeUav };
		void Upload(UploadMode mode) const
		{
			constexpr uint32_t w = 79, h = 43;
			auto graph = castl::make_shared<GPUGraph>();
			ImageHandle image(CANAME("allocation-upload"));
			bool const invalid = mode == UploadMode::InvalidUav;
			graph->AllocImage(image, GPUTextureDescriptor::Create(w, h, invalid ? d32 : rgba8));
			std::vector<uint8_t> data(static_cast<size_t>(GetImageByteSize(w, h, rgba8)));
			if (invalid) graph->ScheduleData(image, std::vector<float>(w * h, .375f));
			else
			{
				for (uint32_t i = 0; i < w * h; ++i)
				{
					data[4*i] = uint8_t(13*i + i/w);
					data[4*i+1] = uint8_t(10*(i % 26));
					data[4*i+2] = uint8_t(10*((i/w) % 26));
					data[4*i+3] = 255;
				}
				graph->ScheduleData(image, data);
			}
			if (invalid || mode == UploadMode::FinalizeUav) graph->Finalize(image, ETextureAccessType::eUnorderedAccess);
			if (mode != UploadMode::Sample)
			{
				Submit(graph, invalid ? GraphError::Validation : GraphError::None);
				return;
			}
			auto target = Sample(*graph, image, w, h);
			Submit(graph);
			auto const bytes = Read(target, w, h);
			// TestBlitToScreenPass preserves R and attenuates G/B by 0.1.
			for (size_t i = 0; i < data.size(); i += 4)
			{
				if (bytes[i] == data[i] && bytes[i+1] == data[i+1]/10 && bytes[i+2] == data[i+2]/10 &&
					bytes[i+3] == 255) continue;
				std::cerr << "[alloc-test] upload pixel=" << i/4 << " expected=" << int(data[i]) << ','
					<< data[i+1]/10 << ',' << data[i+2]/10 << ",255 actual=" << int(bytes[i]) << ','
					<< int(bytes[i+1]) << ',' << int(bytes[i+2]) << ',' << int(bytes[i+3]) << std::endl;
				throw std::runtime_error("upload pixel mismatch");
			}
			std::cout << "[alloc-test] uploadBytes=" << bytes.size() << std::endl;
		}

		static constexpr uint32_t width = 79, height = 43;
		void UploadExternal(ImageHandle const& image, unsigned sequence, ETextureAccessType usage, GraphError expected) const
		{
			auto graph = castl::make_shared<GPUGraph>();
			std::vector<uint8_t> data(width * height * 4);
			for (unsigned i = 0; i < width * height; ++i)
			{
				data[4*i] = uint8_t(i + 31 * sequence);
				data[4*i+1] = 100;
				data[4*i+2] = 200;
				data[4*i+3] = 255;
			}
			graph->ScheduleData(image, data);
			graph->Finalize(image, usage);
			Submit(graph, expected);
		}

		void CheckPattern(Graph const& graph, ImageHandle const& image, unsigned sequence) const
		{
			auto target = Sample(*graph, image, width, height);
			Submit(graph);
			auto bytes = Read(target, width, height);
			for (unsigned i = 0; i < width * height; ++i)
			{
				uint8_t r = sequence ? uint8_t(i + 31 * sequence) : uint8_t(i % width + 17 * (i / width));
				if (bytes[4*i] != r || bytes[4*i+1] != 10 || bytes[4*i+2] != 20 || bytes[4*i+3] != 255)
					throw std::runtime_error("Pattern mismatch at pixel " + std::to_string(i));
			}
			std::cout << "[alloc-test] pattern=" << sequence << " bytes=" << bytes.size() << std::endl;
		}

		void Internal(bool missing, bool feedback) const
		{
			auto graph = castl::make_shared<GPUGraph>();
			ImageHandle image(CANAME("allocation-rw"));
			if (!missing) graph->AllocImage(image, GPUTextureDescriptor::Create(width, height, rgba8));
			if (missing || feedback)
			{
				if (missing) graph->Finalize(image, ETextureAccessType::eSampled);
				else Sample(*graph, image, width, height, ETextureAspect::eDefault, true);
				Submit(graph, GraphError::Validation);
				return;
			}
			auto params = backend.CreateShaderStruct(CANAME("GraphImageParams"));
			Require(bool(params), "missing GraphImageParams");
			params->SetImage(CANAME("destination"), image, GPUTextureView::Create(0, 1, 0, 1));
			ShaderStructDic blocks;
			blocks[CANAME("imageParams")] = params;
			auto batch = ComputeBatch::New(false);
			batch.Dispatch({CAPATH("Shaders/Test/TestGraphImage")}, "fillImage", width, height, 1, blocks);
			graph->Comp(batch);
			CheckPattern(graph, image, 0);
		}

		void Buffer() const
		{
			auto graph = castl::make_shared<GPUGraph>();
			constexpr uint32_t count = 257;
			auto const desc = GPUBufferDescriptor::Create(count, sizeof(uint32_t));
			BufferHandle input(CANAME("allocation-input")), temp(CANAME("allocation-output"));
			graph->AllocBuffer(input, desc).AllocBuffer(temp, desc);
			std::vector<uint32_t> data(count), actual(count);
			for (uint32_t i = 0; i < count; ++i) data[i] = 7u + 19u*i;
			graph->ScheduleData(input, data);
			auto witness = backend.CreateGPUBuffer(desc,
				EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
			Require(bool(witness), "buffer witness creation failed");
			BufferHandle output(witness);
			auto dispatch = [&](BufferHandle const& src, BufferHandle const& dst, uint32_t increment) {
				auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
				Require(bool(params), "missing GraphSyncParams");
				params->SetBuffer(CANAME("inputValues"), src);
				params->SetBuffer(CANAME("outputValues"), dst);
				params->SetValue(CANAME("increment"), increment);
				ShaderStructDic blocks;
				blocks[CANAME("syncParams")] = params;
				auto batch = ComputeBatch::New(false);
				batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncKernel", count, 1, 1, blocks);
				graph->Comp(batch);
			};
			dispatch(input, temp, 17);
			dispatch(temp, output, 43);
			Submit(graph);
			auto token = backend.Readback(output,
				std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), actual.size()*sizeof(uint32_t)));
			Require(bool(token), "buffer readback rejected");
			token->Wait();
			Require(token->IsReady(), "buffer readback incomplete");
			for (size_t i = 0; i < data.size(); ++i)
				if (actual[i] != data[i] + 17 + 43) throw std::runtime_error("UAV mismatch at word " + std::to_string(i));
			std::cout << "[alloc-test] bufferWords=" << actual.size() << std::endl;
		}
	};
}

void TestGraphAllocation(TestContext& ctx)
{
	using namespace graph_allocation_test;
	Require(ctx.backendName == "d3d12", "D3D12 required");
	auto scheduler = ctx.pThreadManager->NewScheduler();
	Fixture fixture{ctx, *ctx.pGPUBackend, scheduler.get()};
	auto run = [](std::string const& name, auto&& execute) {
		std::cout << "[alloc-test] begin=" << name << std::endl;
		execute();
		std::cout << "[alloc-test] end=" << name << std::endl;
	};
#ifdef CA_SHADER_LIFETIME_PROBES
	auto module = GetModuleHandleA("D3D12RenderBackend.dll");
	fixture.inject = reinterpret_cast<bool(*)(unsigned) noexcept>(GetProcAddress(module, "GraphAllocationFault"));
	Require(fixture.inject != nullptr, "missing graph allocation probe");
	Require(fixture.inject(0), "allocation classification mismatch");
	for (unsigned fault = 1; fault <= 4; ++fault)
	{
		run("fault" + std::to_string(fault), [&] { fixture.Color(321, 197, rgba8, 2, false, fault); });
		run("retry" + std::to_string(fault), [&] { fixture.Color(321, 197, rgba8, 2, false); });
	}
#endif
	constexpr auto rgba32 = ETextureFormat::E_R32G32B32A32_SFLOAT;
	run("color32", [&] { fixture.Color(2048, 2048, rgba32, 1, false); });
	run("sample32", [&] { fixture.Color(2048, 2048, rgba32, 1, true); });
	run("color8", [&] { fixture.Color(321, 197, rgba8, 1, false); });
	run("sample8", [&] { fixture.Color(321, 197, rgba8, 1, true); });
	run("depth", [&] { fixture.Depth(false); });
	run("sampleDepth", [&] { fixture.Depth(true); });
	run("upload", [&] { fixture.Upload(Fixture::UploadMode::Copy); });
	run("sampleUpload", [&] { fixture.Upload(Fixture::UploadMode::Sample); });
	run("invalidUav", [&] { fixture.Upload(Fixture::UploadMode::InvalidUav); });
	run("finalizeUav", [&] { fixture.Upload(Fixture::UploadMode::FinalizeUav); });
	run("bufferUav", [&] { fixture.Buffer(); });
	using Access = ETextureAccessType;
	auto external = ctx.pGPUBackend->CreateGPUTexture(GPUTextureDescriptor::Create(Fixture::width, Fixture::height, rgba8),
		Access::eTransferDst | Access::eSampled);
	Require(bool(external), "external texture creation failed");
	ImageHandle source(external);
	run("initial", [&] { fixture.UploadExternal(source, 1, Access::eSampled, GraphError::None); });
	run("externalUav", [&] { fixture.UploadExternal(source, 2, Access::eUnorderedAccess, GraphError::Validation); });
	run("afterUav", [&] { fixture.CheckPattern(castl::make_shared<GPUGraph>(), source, 1); });
	run("externalDepth", [&] { fixture.UploadExternal(source, 3, Access::eDepthStencil, GraphError::Validation); });
	run("afterDepth", [&] { fixture.CheckPattern(castl::make_shared<GPUGraph>(), source, 1); });
	run("update", [&] { fixture.UploadExternal(source, 4, Access::eSampled, GraphError::None); });
	run("afterUpdate", [&] { fixture.CheckPattern(castl::make_shared<GPUGraph>(), source, 4); });
	run("missing", [&] { fixture.Internal(true, false); });
	run("feedback", [&] { fixture.Internal(false, true); });
	run("imageUav", [&] { fixture.Internal(false, false); });
}
