	struct DeferredGraphTest
	{
		TestContext& ctx;
		GPUCompletionSet points;
		uint32_t deferredCount = 0;
		uint32_t submissionCount = 0;
		uint32_t pendingQueries = 0;
		uint32_t queueWaits = 0;
		uint32_t batchWaits = 0;
		inline static thread_local DeferredGraphTest* active = nullptr;

		static void Require(bool pass, std::string const& detail)
		{
			if (!pass) throw std::runtime_error("Deferred graphs: " + detail);
		}

		GraphSubmissionResult Submit(TaskScheduler* scheduler, castl::shared_ptr<GPUGraph> const& graph,
			std::string const& phase)
		{
			auto& backend = *ctx.pGPUBackend;
			auto module = GetModuleHandleA(ctx.backendName == "vulkan" ?
				"VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
			auto install = reinterpret_cast<graph_probe::Install>(GetProcAddress(module, "InstallGraphSubmissionProbe"));
			Require(install != nullptr, phase + ": missing submission probe");
			struct ResetProbe
			{
				graph_probe::Install install;
				~ResetProbe() { install(nullptr); active = nullptr; }
			} reset{install};
			queueWaits = batchWaits = 0;
			active = this;
			install([](char const* stage, int64_t, int64_t, void const*) noexcept {
				if (!active) return;
				if (std::string_view(stage) == "queueWait") ++active->queueWaits;
				if (std::string_view(stage) == "batchWait") ++active->batchWaits;
			});
			auto result = ExecuteGraphDeferred(backend, scheduler, graph);
			std::cout << "[graph-fence] " << phase << " status=" << static_cast<int>(result.status)
				<< " error=" << static_cast<int>(result.error) << " submitted=" << result.submittedMask
				<< " count=" << result.submissions << " deferred=" << result.deferred
				<< " direct=" << result.points.Value(EGPUQueueType::eDirect)
				<< " compute=" << result.points.Value(EGPUQueueType::eCompute)
				<< " copy=" << result.points.Value(EGPUQueueType::eCopy)
				<< " queueWaits=" << queueWaits << " batchWaits=" << batchWaits << std::endl;
			Require(result.status == GraphStatus::Success && result.submissions > 0 && !result.presentAttempts,
				phase + ": expected successful offscreen submission");
			++submissionCount;
			if (result.deferred)
			{
				++deferredCount;
				Require(!result.points.Empty() && result.points.owner && result.points.generation,
					phase + ": missing completion identity");
				Require(!batchWaits, phase + ": deferred graph waited for its GPU batch on the CPU");
				for (auto queue : { EGPUQueueType::eDirect, EGPUQueueType::eCompute, EGPUQueueType::eCopy })
				{
					auto value = result.points.Value(queue);
					Require(bool(value) == bool(result.submittedMask & static_cast<uint32_t>(queue)),
						phase + ": reported queue and completion point disagree");
					if (value)
						Require(value > points.Value(queue), phase + ": actual queue point did not advance");
				}
				points.Merge(result.points);
				auto query = WaitGraphPoints(backend, result.points, 0);
				Require(query == GPUWaitStatus::Complete || query == GPUWaitStatus::Pending,
					phase + ": new point unavailable for nonblocking query");
				pendingQueries += query == GPUWaitStatus::Pending;
			}
			else
			{
				Require(result.IsComplete() && result.points.Empty(), phase + ": missing synchronous fallback proof");
			}
			return result;
		}

		template<class Resource>
		void Finish(castl::weak_ptr<Resource> const& resource)
		{
			auto& backend = *ctx.pGPUBackend;
			if (points.Empty())
			{
				std::cout << "[graph-fence] synchronous fallback graphs=" << submissionCount << std::endl;
				return;
			}
			auto const query = WaitGraphPoints(backend, points, 0);
			std::cout << "[graph-fence] query=" << static_cast<int>(query)
				<< " deferredGraphs=" << deferredCount << '/' << submissionCount
				<< " pendingQueries=" << pendingQueries << std::endl;
			Require(query == GPUWaitStatus::Complete || query == GPUWaitStatus::Pending,
				"zero-duration query returned neither Complete nor Pending");
			if (query == GPUWaitStatus::Pending && resource.expired())
				Require(WaitGraphPoints(backend, points, 0) == GPUWaitStatus::Complete,
					"resource released while its graph was still pending");
			auto foreign = points;
			foreign.generation ^= uint64_t{1} << 63;
			Require(WaitGraphPoints(backend, foreign, 0) == GPUWaitStatus::Invalid,
				"changed generation was accepted by the device");
			foreign = points;
			foreign.Add({ EGPUQueueType::eDirect, points.Value(EGPUQueueType::eDirect) + 1000 });
			Require(WaitGraphPoints(backend, foreign, 0) == GPUWaitStatus::Invalid,
				"unpublished value must be rejected without a wait");
			foreign = points;
			foreign.owner ^= uintptr_t{1};
			Require(WaitGraphPoints(backend, foreign, 0) == GPUWaitStatus::Invalid,
				"changed owner was accepted by the device");
			Require(WaitGraphPoints(backend, points, 10'000'000'000ull) == GPUWaitStatus::Complete,
				"submitted points did not complete within 10 seconds");
			Require(WaitGraphPoints(backend, points, 0) == GPUWaitStatus::Complete,
				"completion point was not stable after waiting");
		}
	};

	void TestDeferredGraphTransfers(TestContext& ctx)
	{
		constexpr uint32_t size = 64;
		constexpr size_t frames = 12;
		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto texture = backend.CreateGPUTexture(GPUTextureDescriptor::Create(size, size, ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
		auto sample = backend.CreateShaderStruct(CANAME("SamplingTextureData"));
		DeferredGraphTest::Require(texture && sample, "missing upload texture or sampler block");
		sample->SetImage(CANAME("testTexture"), texture);
		sample->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());

		struct Vertex { float xyz[3]; float uv[2]; };
		auto layout = VertexInputsDescriptor::Create(sizeof(Vertex), {
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(Vertex, uv), VertexInputFormat::eR32G32_SFloat, CANAME("TEXCOORD")) }, false);
		std::array<Vertex, 3> vertices{{
			{{-0.5f,-0.5f,0.5f},{0,0}}, {{0.5f,-0.5f,0.5f},{0,0}}, {{0,0.5f,0.5f},{0,0}}
		}};
		std::array<ImageHandle, frames> targets;
		std::vector<uint8_t> bytes(size * size * 4);
		DeferredGraphTest test{ctx};
		castl::weak_ptr<GPUTexture> witness(texture);
		for (size_t frame = 0; frame < frames; ++frame)
		{
			auto phase = "transfer frame " + std::to_string(frame);
			std::fill(bytes.begin(), bytes.end(), static_cast<uint8_t>(17 + frame * 19));
			auto upload = castl::make_shared<GPUGraph>();
			upload->ScheduleData(ImageHandle(texture), bytes.data(), bytes.size(), 0, false);
			auto uploaded = test.Submit(scheduler.get(), upload, phase + " upload");
			upload.reset();
			std::fill(bytes.begin(), bytes.end(), 0xFA);

			BufferHandle vertexBuffer(CANAME("DeferredTextureVertices"));
			targets[frame] = CreateCaptureRT(ctx, size, size);
			auto draw = castl::make_shared<GPUGraph>();
			draw->AllocBuffer(vertexBuffer, GPUBufferDescriptor::Create(vertices.size(), sizeof(Vertex)))
				.ScheduleData(vertexBuffer, vertices)
				.Rast(RenderPass::New(targets[frame], AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,1,0,1)))
					.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithTextureSampling") })
					.SetParam(CANAME("textureData"), sample)
					.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
						.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertexBuffer).Draw(3))));
			auto rendered = test.Submit(scheduler.get(), draw, phase + " draw");
			if (ctx.backendName == "vulkan")
				DeferredGraphTest::Require(uploaded.submissions == 1 && rendered.submissions == 1,
					phase + ": pure graphics graph lost its single dispatch");
		}
		texture.reset();
		sample.reset();
		DeferredGraphTest::Require(test.deferredCount == test.submissionCount ||
			(ctx.backendName == "vulkan" && test.deferredCount == 0), "unexpected transfer fallback");
		test.Finish(witness);

		for (size_t frame = 0; frame < frames; ++frame)
		{
			bool ok = false;
			auto pixels = ReadbackRGBA(ctx, targets[frame], size, size, &ok);
			std::array<uint8_t, 4> expected{0, 0, static_cast<uint8_t>(17 + frame * 19), 255};
			DeferredGraphTest::Require(ok && CenterPixelRGBA(pixels, size, size) == expected,
				"transfer frame " + std::to_string(frame) + ": wrong dynamic upload bytes");
		}
		backend.WaitIdle();
		DeferredGraphTest::Require(witness.expired(), "completed transfer texture remains retained after drain");

		// Two handles share one underlying allocation, including the untouched bytes.
		auto storage = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, 4),
			EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer);
		std::array<uint32_t, 4> initial{1, 2, 3, 4};
		uint32_t replacement = 98;
		auto initialize = castl::make_shared<GPUGraph>();
		initialize->ScheduleData(BufferHandle(storage), initial.data(), sizeof(initial));
		test.Submit(scheduler.get(), initialize, "initialize shared buffer");
		auto patch = castl::make_shared<GPUGraph>();
		patch->ScheduleData(BufferHandle(storage), &replacement, sizeof(replacement), 4);
		test.Submit(scheduler.get(), patch, "patch shared buffer");
		std::array<uint32_t, 4> actual{};
		auto token = backend.Readback(BufferHandle(storage),
			std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)));
		DeferredGraphTest::Require(bool(token), "buffer readback rejected");
		token->Wait();
		DeferredGraphTest::Require(actual == std::array<uint32_t, 4>{1, 98, 3, 4}, "partial update lost unrelated bytes");

		// Concurrent submitters race on one texture and also update independent
		// targets. The highest direct point determines the final shared bytes.
		if (!test.deferredCount) return;
		constexpr size_t submissions = 16;
		auto shared = CreateCaptureRT(ctx, size, size);
		std::array<ImageHandle, 2> independent{ CreateCaptureRT(ctx, size, size), CreateCaptureRT(ctx, size, size) };
		std::array<std::array<GraphSubmissionResult, submissions>, 2> issued{};
		std::array<std::array<castl::shared_ptr<GPUGraph>, submissions>, 2> graphs{};
		for (size_t worker = 0; worker < 2; ++worker)
			for (size_t i = 0; i < submissions; ++i)
			{
				auto& graph = graphs[worker][i];
				graph = castl::make_shared<GPUGraph>();
				std::fill(bytes.begin(), bytes.end(), static_cast<uint8_t>(1 + worker * submissions + i));
				// All graphs are recorded before either submitter starts. Own the input bytes.
				graph->ScheduleData(i % 2 ? shared : independent[worker], bytes.data(), bytes.size(), 0, true);
			}
		auto run = [&](size_t worker) {
			for (size_t i = 0; i < submissions; ++i)
				issued[worker][i] = ExecuteGraphDeferred(backend, scheduler.get(), graphs[worker][i]);
		};
		std::thread background(run, 1);
		run(0);
		background.join();
		uint64_t latest = 0;
		uint8_t expected = 0;
		std::set<uint64_t> unique;
		for (size_t worker = 0; worker < 2; ++worker)
			for (size_t i = 0; i < submissions; ++i)
			{
				auto const& result = issued[worker][i];
				auto point = result.points.Value(EGPUQueueType::eDirect);
				DeferredGraphTest::Require(result.deferred && !result.Failed() && point && unique.insert(point).second,
					"parallel submission failed or reused a completion point");
				if (i % 2 && point > latest)
				{
					latest = point;
					expected = static_cast<uint8_t>(1 + worker * submissions + i);
				}
			}
		auto verify = [&](ImageHandle const& target, uint8_t value) {
			bool ok = false;
			auto pixels = ReadbackRGBA(ctx, target, size, size, &ok);
			DeferredGraphTest::Require(ok && CenterPixelRGBA(pixels, size, size)[0] == value,
				"parallel graph output differs from submission order");
		};
		verify(shared, expected);
		verify(independent[0], submissions - 1);
		verify(independent[1], 2 * submissions - 1);
		std::cout << "[graph-fence] parallel admissions=" << unique.size() << " latest=" << latest << std::endl;
	}

	void TestDeferredGraphQueues(TestContext& ctx)
	{
		constexpr uint32_t size = 64;
		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto layout = VertexInputsDescriptor::Create(12, {
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")) }, false);
		auto buffer = backend.CreateGPUBuffer(
			EBufferUsage::eUnorderedAccess | EBufferUsage::eStructuredBuffer | EBufferUsage::eVertexBuffer, 9, sizeof(float));
		auto params = backend.CreateShaderStruct(CANAME("GraphKernelParams"));
		DeferredGraphTest::Require(buffer && params, "missing shared compute vertex buffer or shader parameters");
		params->SetBuffer(CANAME("outputVertices"), buffer);
		castl::weak_ptr<GPUBuffer> witness(buffer);
		std::array<ImageHandle, 2> targets{ CreateCaptureRT(ctx, size, size), CreateCaptureRT(ctx, size, size) };
		DeferredGraphTest test{ctx};
		for (size_t i = 0; i < targets.size(); ++i)
		{
			auto compute = castl::make_shared<GPUGraph>();
			auto batch = ComputeBatch::New(true);
			params->SetValue(CANAME("shift"), i ? 0.25f : -0.25f);
			ShaderStructDic blocks;
			blocks[CANAME("kernelParams")] = params;
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphKernels") }, i ? "rightKernel" : "leftKernel", 3, 1, 1, blocks);
			compute->Comp(batch);
			auto write = test.Submit(scheduler.get(), compute, i ? "compute overwrite" : "compute write");
			if (write.deferred)
				DeferredGraphTest::Require(write.points.Value(EGPUQueueType::eCompute) ||
					(ctx.backendName == "vulkan" && write.points.Value(EGPUQueueType::eDirect)),
					"compute dispatch has no actual compute or aliased direct point");
			if (i && ctx.backendName == "d3d12")
				DeferredGraphTest::Require(test.queueWaits > 0, "compute overwrite did not wait on the direct reader");

			auto draw = castl::make_shared<GPUGraph>();
			draw->Rast(RenderPass::New(targets[i], AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,1,1)))
				.SetShaderInfo({ CAPATH("Shaders/Test/TestNaiveTriangle") })
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), buffer).Draw(3))));
#ifndef NDEBUG
			if (i == 0 && EnvTextA("CASCADED_TEST_FAIL_GRAPH_HANDOFF") == "1")
			{
				bool const vk = ctx.backendName == "vulkan";
				auto module = GetModuleHandleA(vk ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
				auto arm = reinterpret_cast<void(*)()>(GetProcAddress(module, "FailNextGraphHandoffForTest"));
				DeferredGraphTest::Require(arm && write.deferred && write.points.Value(EGPUQueueType::eCompute),
					"failure case requires separate compute queue");
				arm();
				auto failed = ExecuteGraphDeferred(backend, scheduler.get(), draw);
				DeferredGraphTest::Require(failed.status == GraphStatus::Partial &&
					failed.error == (vk ? GraphError::Submit : GraphError::Signal),
					"failed graph did not retain the successful prefix");
				DeferredGraphTest::Require(vk
					? failed.points.Value(EGPUQueueType::eCompute) > write.points.Value(EGPUQueueType::eCompute)
						&& !failed.points.Value(EGPUQueueType::eDirect)
					: (failed.submittedMask & ~failed.signaledMask) != 0,
					"partial graph fabricated a completion signal");
				auto retry = ExecuteGraphDeferred(backend, scheduler.get(), draw);
				DeferredGraphTest::Require(retry.Failed() && !retry.submissions && retry.points.Empty(),
					"backend reused quarantined work");
				std::cout << "[graph-fence] injected handoff failure isolated; submitted=" << failed.submittedMask
					<< " signaled=" << failed.signaledMask << std::endl;
				return;
			}
#endif
			auto read = test.Submit(scheduler.get(), draw, i ? "graphics read overwritten vertices" : "graphics read original vertices");
			if (read.deferred)
				DeferredGraphTest::Require(read.points.Value(EGPUQueueType::eDirect) != 0, "draw missing its actual direct point");
			if (ctx.backendName == "d3d12")
				DeferredGraphTest::Require(test.queueWaits > 0, "graphics reader did not wait on the compute writer");
		}
		buffer.reset();
		params.reset();
		DeferredGraphTest::Require(test.deferredCount == test.submissionCount ||
			(ctx.backendName == "vulkan" && test.deferredCount == 0), "unexpected compute/graphics fallback");
		test.Finish(witness);
		for (size_t i = 0; i < targets.size(); ++i)
		{
			bool ok = false;
			auto rgba = ReadbackRGBA(ctx, targets[i], size, size, &ok);
			DeferredGraphTest::Require(ok
				&& PixelAtRGBA(rgba, size, size, i ? 48 : 16, 32) == std::array<uint8_t, 4>{255,0,0,255}
				&& PixelAtRGBA(rgba, size, size, i ? 16 : 48, 32) == std::array<uint8_t, 4>{0,0,255,255},
				i ? "compute overwrite must move triangle to right output only" : "first draw must read left geometry before overwrite");
		}
		backend.WaitIdle();
		DeferredGraphTest::Require(witness.expired(), "completed shared vertex buffer remains retained after drain");
	}
