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
		gpu_memory_test::Sample(backend, "deferred.baseline");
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
			if (frame == 0) gpu_memory_test::Sample(backend, "deferred.first-upload-submitted");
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
			if (frame == 0) gpu_memory_test::Sample(backend, "deferred.first-draw-submitted");
			if (ctx.backendName == "vulkan")
				DeferredGraphTest::Require(uploaded.submissions == 1 && rendered.submissions == 1,
					phase + ": pure graphics graph lost its single dispatch");
		}
		texture.reset();
		sample.reset();
		gpu_memory_test::Sample(backend, "deferred.released");
		DeferredGraphTest::Require(test.deferredCount == test.submissionCount ||
			(ctx.backendName == "vulkan" && test.deferredCount == 0), "unexpected transfer fallback");
		test.Finish(witness);
		gpu_memory_test::Sample(backend, "deferred.completed");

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
		gpu_memory_test::Sample(backend, "deferred.drained");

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
		gpu_memory_test::Sample(backend, "deferred.shared-verified");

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

	void TestOrdinaryGraphRetirement(TestContext& ctx)
	{
		constexpr uint32_t size = 64;
		constexpr size_t frames = 12;
		auto const require = DeferredGraphTest::Require;
		auto& backend = *ctx.pGPUBackend;
		gpu_memory_test::Sample(backend, "retirement.baseline");
		auto scheduler = ctx.pThreadManager->NewScheduler();
		bool const vulkan = ctx.backendName == "vulkan";
		auto module = GetModuleHandleA(vulkan ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
		auto install = reinterpret_cast<graph_probe::Install>(GetProcAddress(module, "InstallGraphSubmissionProbe"));
		require(install != nullptr, "missing ordinary submission probe");

		struct Observation
		{
			GraphSubmissionResult result;
			GPUWaitStatus query = GPUWaitStatus::Invalid;
			uintptr_t context = 0;
			uint32_t contextWaits = 0;
			uint32_t batchWaits = 0;
			uint32_t deferredSubmits = 0;
			uint32_t validations = 0;
			uint32_t idle = 0;
		};
		static thread_local Observation* active = nullptr;
		struct Observe
		{
			Observation* previous;
			explicit Observe(Observation& observation) noexcept : previous(active) { active = &observation; }
			~Observe() { active = previous; }
		};
		struct Uninstall
		{
			graph_probe::Install install;
			~Uninstall() { install(nullptr); active = nullptr; }
		} uninstall{install};
		install([](char const* stage, int64_t, int64_t, void const* identity) noexcept {
			if (!active) return;
			std::string_view const name(stage);
			if (name == "backendContext") active->context = reinterpret_cast<uintptr_t>(identity);
			if (name == "contextWait") ++active->contextWaits;
			if (name == "batchWait") ++active->batchWaits;
			if (name == "deferredSubmit") ++active->deferredSubmits;
			if (name == "validate") ++active->validations;
			if (name == "idle") ++active->idle;
		});
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		auto lastResult = reinterpret_cast<void (*)(GraphSubmissionResult*) noexcept>(
			GetProcAddress(module, "TestOrdinaryGraphResult"));
		require(lastResult != nullptr, "missing ordinary submission result");
#endif

		auto submit = [&](castl::shared_ptr<GPUGraph> const& graph, char const* phase, size_t index) {
			Observation observation;
			{
				Observe observe(observation);
				backend.ExecuteGraph(scheduler.get(), graph);
			}
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
			lastResult(&observation.result);
			if (!observation.result.points.Empty())
				observation.query = WaitGraphPoints(backend, observation.result.points, 0);
#endif
			std::cout << "[ordinary] " << phase << " index=" << index << " context=" << observation.context
				<< " contextWait=" << observation.contextWaits << " batchWait=" << observation.batchWaits
				<< " deferredSubmit=" << observation.deferredSubmits
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
				<< " status=" << static_cast<int>(observation.result.status)
				<< " count=" << observation.result.submissions
				<< " direct=" << observation.result.points.Value(EGPUQueueType::eDirect)
				<< " deferred=" << observation.result.deferred
				<< " query=" << static_cast<int>(observation.query)
#endif
				<< std::endl;
			return observation;
		};

		auto texture = backend.CreateGPUTexture(GPUTextureDescriptor::Create(size, size, ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
		auto sample = backend.CreateShaderStruct(CANAME("SamplingTextureData"));
		require(texture && sample, "missing ordinary upload texture or parameters");
		castl::weak_ptr<GPUTexture> textureWitness(texture);
		sample->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());
		struct Vertex { float xyz[3]; float uv[2]; };
		auto layout = VertexInputsDescriptor::Create(sizeof(Vertex), {
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(Vertex, uv), VertexInputFormat::eR32G32_SFloat, CANAME("TEXCOORD")) }, false);
		std::array<Vertex, 3> vertices{{
			{{-0.5f,-0.5f,0.5f},{0,0}}, {{0.5f,-0.5f,0.5f},{0,0}}, {{0,0.5f,0.5f},{0,0}}
		}};
		BufferHandle vertexBuffer(CANAME("OrdinaryTextureVertices"));
		auto draw = castl::make_shared<GPUGraph>();
		draw->AllocAndUploadBuffer(vertexBuffer, vertices);
		auto makePass = [&](ImageHandle const& target) {
			return RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,1,0,1)))
				.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithTextureSampling") })
				.SetParam(CANAME("textureData"), sample)
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertexBuffer).Draw(3)));
		};
		std::array<ImageHandle, frames> output;
		for (auto& image : output) image = CreateCaptureRT(ctx, size, size);
		std::vector<uint8_t> source(size * size * 4, 17);
		auto writeTexture = [&] {
			auto graph = castl::make_shared<GPUGraph>();
			graph->ScheduleData(ImageHandle(texture), source.data(), source.size(), 0, false);
			return graph;
		};
		auto bindView = [&](bool red) {
			auto swizzle = red ? GPUTextureSwizzle::SingleChannel(EColorChannel::eR) : GPUTextureSwizzle::Create();
			sample->SetImage(CANAME("testTexture"), ImageHandle(texture),
				GPUTextureView::CreateDefaultForSampling(ETextureFormat::E_R8G8B8A8_UNORM, swizzle));
		};
		bindView(false);
		// SetParam snapshots the bindings when constructing the pass.
		draw->Rast(makePass(output[0]));
		submit(writeTexture(), "warmup-upload", 0);
		[[maybe_unused]] auto const warmed = submit(draw, "warmup-draw", 0);
		backend.WaitIdle();
		gpu_memory_test::Sample(backend, "retirement.warmed");

		auto empty = submit(castl::make_shared<GPUGraph>(), "empty", 0);
		auto invalid = castl::make_shared<GPUGraph>();
		invalid->Rast(RenderPass::New(output[0], AttachmentConfig::Clear())
			.SetShaderInfo({ CAPATH("Shaders/Test/H6MissingShader") })
			.Batch(DrawCallBatch::New().DrawCall(DrawCall::New().Draw(3))));
		auto rejected = submit(invalid, "rejected", 0);
		require(!empty.context && !rejected.context, "empty or rejected ordinary graph acquired a context");
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		require(empty.result.status == GraphStatus::Empty && rejected.result.status == GraphStatus::Rejected
			&& !empty.result.submissions && !rejected.result.submissions, "ordinary empty or rejected graph submitted work");

		using GateAction = bool (*)(CRenderBackend*, int) noexcept;
		auto gateAction = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
		auto attach = reinterpret_cast<graph_probe::InstallAnnotations>(GetProcAddress(module, "InstallGraphAnnotations"));
		require(gateAction != nullptr && attach != nullptr, "missing ordinary queue gate or annotation export");
		struct GateCleanup
		{
			int releaseReason = 0;
			bool released = false;
			bool callbackDetached = false;
			bool drained = false;
			bool gateDestroyed = false;
		};
		static thread_local std::atomic<int>* activeGate = nullptr;
		struct QueueGate
		{
			CRenderBackend& backend;
			GateAction action;
			graph_probe::InstallAnnotations attach;
			GateCleanup& cleanup;
			char const* mode;
			std::atomic<int> request{0}; // 1 = context wait, 2 = deadline, 3 = cleanup.
			std::atomic<bool> signaled{false};
			std::thread watchdog;
			bool started = false;

			void Start()
			{
				activeGate = &request;
				attach([](char const* stage) noexcept {
					if (stage && activeGate && std::string_view(stage) == "contextWait")
					{
						int open = 0;
						activeGate->compare_exchange_strong(open, 1);
					}
				});
				watchdog = std::thread([this] {
					auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(750);
					while (!request.load() && std::chrono::steady_clock::now() < limit)
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					int open = 0;
					request.compare_exchange_strong(open, 2);
					signaled.store(action(&backend, 1));
				});
				started = true;
			}

			~QueueGate()
			{
				int open = 0;
				request.compare_exchange_strong(open, 3);
				if (watchdog.joinable()) watchdog.join();
				if (!started) signaled.store(action(&backend, 1));
				cleanup.releaseReason = request.load();
				cleanup.released = signaled.load();
				attach(nullptr);
				activeGate = nullptr;
				cleanup.callbackDetached = true;
				try
				{
					if (cleanup.released)
					{
						backend.WaitIdle();
						cleanup.drained = true;
						cleanup.gateDestroyed = action(&backend, 2);
					}
				}
				catch (...) {}
				try
				{
					std::cout << "[ordinary-gate] mode=" << mode << " releaseReason=" << cleanup.releaseReason
						<< " released=" << cleanup.released << " callbackDetached=" << cleanup.callbackDetached
						<< " drained=" << cleanup.drained << " gateDestroyed=" << cleanup.gateDestroyed << std::endl;
				}
				catch (...) {}
			}
		};
		auto verifyCleanup = [&](GateCleanup const& cleanup, int reason) {
			require(cleanup.releaseReason == reason && cleanup.released && cleanup.callbackDetached
				&& cleanup.drained && cleanup.gateDestroyed, "ordinary queue gate cleanup or release reason failed");
		};
		auto pending = [](Observation const& record) {
			return record.result.status == GraphStatus::Success && record.result.submissions == 1
				&& record.result.deferred && record.result.points.Value(EGPUQueueType::eDirect)
				&& record.query == GPUWaitStatus::Pending && record.context && !record.contextWaits && !record.batchWaits;
		};
		auto completed = [&](Observation const& record) {
			return !record.result.points.Empty()
				&& WaitGraphPoints(backend, record.result.points, 0) == GPUWaitStatus::Complete;
		};
		constexpr size_t pressureLimit = 8;
		std::array<Observation, pressureLimit> pressure;
		std::array<castl::shared_ptr<GPUGraph>, pressureLimit> independent;
		std::array<ImageHandle, pressureLimit> independentTargets;
		for (size_t i = 1; i < independent.size(); ++i)
		{
			independentTargets[i] = CreateCaptureRT(ctx, size, size);
			independent[i] = castl::make_shared<GPUGraph>();
			independent[i]->Rast(RenderPass::New(independentTargets[i],
				AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1, 0, 1, 1))));
		}
		auto purple = [&](size_t index) {
			bool read = false;
			auto pixels = ReadbackRGBA(ctx, independentTargets[index], size, size, &read);
			return read && CenterPixelRGBA(pixels, size, size) == std::array<uint8_t, 4>{255,0,255,255};
		};
		auto const* requested = std::getenv("CASCADED_GS_GATE");
		std::string_view const calibration = requested ? requested : "";
		require(calibration.empty() || calibration == "early" || calibration == "watchdog"
			|| calibration == "calibrate", "unknown ordinary queue gate calibration");
		require(warmed.result.status == GraphStatus::Success, "ordinary gate warmup did not submit successfully");
		bool const gateAvailable = warmed.result.deferred;
		auto arm = [&] {
			require(gateAction(&backend, 0), "ordinary graphics queue gate could not be armed");
		};
		auto calibrate = [&](char const* mode, size_t target, bool waitForDeadline) {
			GateCleanup cleanup;
			Observation record;
			arm();
			{
				QueueGate gate{backend, gateAction, attach, cleanup, mode};
				gate.Start();
				record = submit(independent[target], mode, target);
				require(pending(record), "calibration ordinary submission did not return pending");
				if (waitForDeadline) gate.watchdog.join();
			}
			verifyCleanup(cleanup, waitForDeadline ? 2 : 3);
			bool const complete = completed(record);
			bool const read = purple(target);
			std::cout << "[ordinary-gate] mode=" << mode << " pending=1 complete=" << complete
				<< " purple=" << read << std::endl;
			require(complete && read, "ordinary queue gate calibration lost completion or output");
		};
		std::fill(source.begin(), source.end(), 113);
		if (gateAvailable)
		{
			if (calibration == "early" || calibration == "calibrate") calibrate("early", 6, false);
			if (calibration == "watchdog" || calibration == "calibrate") calibrate("watchdog", 7, true);

			GateCleanup cleanup;
			size_t used = 0;
			independent[0] = writeTexture();
			arm();
			{
				QueueGate gate{backend, gateAction, attach, cleanup, "pressure"};
				gate.Start();
				while (used < pressure.size() && !gate.request.load())
				{
					pressure[used] = submit(independent[used], "gated-independent", used);
					if (used == 0)
					{
						independent[0].reset();
						std::fill(source.begin(), source.end(), 0xFA);
					}
					++used;
				}
			}
			auto const capacity = vulkan ? size_t{2} : size_t{4};
			std::cout << "[ordinary] pressure used=" << used << " expectedSlots=" << capacity
				<< " releaseReason=" << cleanup.releaseReason << " released=" << cleanup.released << std::endl;
			verifyCleanup(cleanup, 1);
			require(used == capacity + 1,
				"ordinary queue did not fill its bounded pool before selecting a context wait");
			for (size_t i = 0; i < capacity; ++i)
			{
				auto const& record = pressure[i];
				require(pending(record), "ordinary submission did not return genuinely pending before pool pressure");
				for (size_t earlier = 0; earlier < i; ++earlier)
					require(record.context != pressure[earlier].context, "ordinary graph reused a still-pending context");
			}
			require(pressure[capacity].contextWaits && !pressure[capacity].batchWaits
				&& pressure[capacity].result.status == GraphStatus::Success,
				"pool-full ordinary submission did not resume through a context wait");
			for (size_t i = 0; i < used; ++i)
				require(completed(pressure[i]), "gated ordinary submission remained incomplete after cleanup");
			require(purple(1),
				"ordinary independent graph did not retain its own color output");
			submit(draw, "gated-upload-read", 0);
			bool uploadRead = false;
			auto pixels = ReadbackRGBA(ctx, output[0], size, size, &uploadRead);
			require(uploadRead && CenterPixelRGBA(pixels, size, size) == std::array<uint8_t, 4>{0,0,113,255},
				"gated upload read changed source bytes after ordinary ExecuteGraph returned");
			std::cout << "[ordinary-gate] mode=pressure completed=" << used << " upload=113 purple=1" << std::endl;
		}
		else
		{
			std::cout << "[ordinary] graphics queue gate unavailable; exercising compatibility path" << std::endl;
			require(vulkan && warmed.result.IsComplete() && warmed.batchWaits == 1,
				"ordinary graphics queue gate unavailable without a synchronous Vulkan result");
			require(calibration.empty(), "ordinary queue gate calibration needs an asynchronous graphics queue");
		}
#endif

		std::array<uint8_t, frames> expected{};
		for (size_t i = 0; i < frames; ++i)
		{
			uint8_t const alpha = static_cast<uint8_t>(17 + 19 * i);
			uint8_t const red = static_cast<uint8_t>(231 - 13 * i);
			std::fill(source.begin(), source.end(), alpha);
			for (size_t j = 0; j < source.size(); j += 4) source[j] = red;
			auto uploaded = submit(writeTexture(), "upload", i);
			std::fill(source.begin(), source.end(), 0xFA);
			bool useRed = i % 2 != 0;
			bindView(useRed);
			draw->GetRenderPassForWrite(0) = makePass(output[i]);
			auto rendered = submit(draw, "sample", i);
			expected[i] = useRed ? red : alpha;
			for (auto const* record : {&uploaded, &rendered})
			{
				require(record->context && record->deferredSubmits + record->batchWaits == 1,
					"ordinary texture graph needs exactly one completion mode");
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
				require(record->result.status == GraphStatus::Success
					&& (gateAvailable ? record->result.deferred && !record->batchWaits
						: record->result.IsComplete() && record->batchWaits == 1),
					"ordinary texture graph had unexpected submission or wait behavior");
#endif
			}
		}
		gpu_memory_test::Sample(backend, "retirement.submitted");
		draw.reset();
		sample.reset();
		texture.reset();
		std::vector<uint8_t>().swap(source);
		gpu_memory_test::Sample(backend, "retirement.released");
		backend.WaitIdle();
		require(textureWitness.expired(), "ordinary texture remained retained after WaitIdle");
		gpu_memory_test::Sample(backend, "retirement.drained");
		for (size_t i = 0; i < frames; ++i)
		{
			bool ok = false;
			auto pixels = ReadbackRGBA(ctx, output[i], size, size, &ok);
			require(ok && CenterPixelRGBA(pixels, size, size) == std::array<uint8_t, 4>{0,0,expected[i],255},
				"ordinary texture readback mismatch for frame " + std::to_string(i));
		}
		// The public outcome is a projection of one submission. Use the ordinary
		// probe only for the call count, never to obtain the status being tested.
		auto run = [&](castl::shared_ptr<GPUGraph> graph, GraphStatus status, GraphError error, uint32_t count) {
			Observation observed;
			auto const result = [&] {
				Observe observe(observed);
				return backend.ExecuteGraphWithResult(scheduler.get(), graph);
			}();
			graph.reset();
			std::cout << "[outcome] status=" << int(result.status) << " error=" << int(result.error)
				<< " accepted=" << result.submissions << " validate=" << observed.validations
				<< " idle=" << observed.idle << " deferred=" << observed.deferredSubmits << std::endl;
			require(result.status == status && result.error == error && result.submissions == count,
				"unexpected per-call submission outcome");
			require(observed.validations == 1 && !observed.idle, "duplicate execution or device idle");
		};
		auto destination = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, 4),
			EBufferUsage::eStructuredBuffer | EBufferUsage::eDataSrc | EBufferUsage::eDataDst);
		auto writes = [&](uint32_t value, bool invalidRange) {
			auto graph = castl::make_shared<GPUGraph>();
			for (uint32_t offset : {0u, 4u, 8u, 12u})
			{
				uint32_t word = value + offset;
				graph->ScheduleData(BufferHandle(destination), &word, sizeof(word), offset, true);
			}
			if (invalidRange)
				graph->ScheduleData(BufferHandle(destination), &value, sizeof(value), 16, true);
			return graph;
		};
		auto verify = [&](uint32_t value) {
			std::array<uint32_t, 4> actual{};
			auto token = backend.Readback(BufferHandle(destination),
				std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)));
			require(bool(token), "outcome readback rejected");
			token->Wait();
			require(actual == std::array<uint32_t, 4>{value, value+4, value+8, value+12},
				"valid writes were lost or a failed upload leaked into the destination");
		};
		run(writes(11, false), GraphStatus::Success, GraphError::None, 1);
		verify(11);
		run(castl::make_shared<GPUGraph>(), GraphStatus::Empty, GraphError::None, 0);
		run(invalid, GraphStatus::Rejected, GraphError::Validation, 0);
		run(writes(52, true), GraphStatus::Failed, GraphError::Recording, 0);
		verify(11);
		run(writes(37, false), GraphStatus::Success, GraphError::None, 1);
		verify(37);
		gpu_memory_test::Sample(backend, "retirement.verified");
		std::cout << "[ordinary] all " << frames << " snapshots and retired texture references verified" << std::endl;
	}

	void TestDeferredResourceUses(TestContext& ctx, TaskScheduler* scheduler)
	{
		constexpr auto direct = EGPUQueueType::eDirect;
		constexpr auto compute = EGPUQueueType::eCompute;
		constexpr uint32_t size = 64;
		auto const require = DeferredGraphTest::Require;
		auto& backend = *ctx.pGPUBackend;
		auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
#ifdef CA_SHADER_LIFETIME_PROBES
		using Kind = graph_dependency::Kind;
		using Event = graph_dependency::Event;
		auto install = reinterpret_cast<graph_dependency::Install>(GetProcAddress(module, "InstallGraphDependencyProbe"));
		require(install != nullptr, "missing resource dependency probe");
		struct Trace
		{
			std::array<Event, 128> events{};
			size_t count = 0;
			bool overflow = false;
		};
		static thread_local Trace* activeTrace = nullptr;
		struct Reset
		{
			graph_dependency::Install install;
			~Reset() { install(nullptr); activeTrace = nullptr; }
		} reset{install};
		install([](Event const& event) noexcept {
			if (!activeTrace) return;
			if (activeTrace->count == activeTrace->events.size())
				activeTrace->overflow = true;
			else
				activeTrace->events[activeTrace->count++] = event;
		});
#else
		require(GetProcAddress(module, "InstallGraphDependencyProbe") == nullptr,
			"ordinary build must not export InstallGraphDependencyProbe");
		struct Trace {};
#endif

		auto makeVertexBuffer = [&] {
			return backend.CreateGPUBuffer(EBufferUsage::eUnorderedAccess | EBufferUsage::eStructuredBuffer
				| EBufferUsage::eVertexBuffer, 9, sizeof(float));
		};
		auto x = makeVertexBuffer();
		auto z = makeVertexBuffer();
		require(x && z && x != z, "missing independent resource-scope buffers");
		auto yTexture = backend.CreateGPUTexture(GPUTextureDescriptor::Create(size, size, ETextureFormat::E_R8G8B8A8_UNORM),
			ETextureAccessType::eRT | ETextureAccessType::eSampled | ETextureAccessType::eTransferSrc);
		require(bool(yTexture), "missing resource-scope color target");
		ImageHandle y(yTexture);
		auto xTarget = CreateCaptureRT(ctx, size, size);
		auto zTarget = CreateCaptureRT(ctx, size, size);
		auto layout = VertexInputsDescriptor::Create(12, {
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")) }, false);
		auto recordWrite = [&](GPUGraph& graph, BufferHandle const& target, bool right) {
			auto params = backend.CreateShaderStruct(CANAME("GraphKernelParams"));
			require(bool(params), "missing resource-scope compute parameters");
			params->SetBuffer(CANAME("outputVertices"), target);
			params->SetValue(CANAME("shift"), right ? 0.25f : -0.25f);
			ShaderStructDic blocks;
			blocks[CANAME("kernelParams")] = params;
			auto batch = ComputeBatch::New(true);
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphKernels") }, right ? "rightKernel" : "leftKernel", 3, 1, 1, blocks);
			graph.Comp(batch);
		};
		auto recordRead = [&](GPUGraph& graph, BufferHandle const& source, ImageHandle const& target) {
			graph.Rast(RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,1,1)))
				.SetShaderInfo({ CAPATH("Shaders/Test/TestNaiveTriangle") })
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), source).Draw(3))));
		};
		DeferredGraphTest test{ctx};
		auto submit = [&](castl::shared_ptr<GPUGraph> graph, char const* phase, [[maybe_unused]] Trace& trace) {
#ifdef CA_SHADER_LIFETIME_PROBES
			activeTrace = &trace;
			auto result = test.Submit(scheduler, graph, phase);
			activeTrace = nullptr;
			require(!trace.overflow, std::string(phase) + ": dependency trace overflow");
			for (size_t i = 0; i < trace.count; ++i)
			{
				auto const& event = trace.events[i];
				std::cout << "[graph-use] " << phase << " event=" << static_cast<int>(event.kind)
					<< " resource=" << static_cast<void const*>(event.resource) << " queue=" << static_cast<int>(event.queue)
					<< " producer=" << static_cast<int>(event.producer) << " value=" << event.value << '\n';
			}
			return result;
#else
			return test.Submit(scheduler, graph, phase);
#endif
		};

		Trace written, consumed, independentRead;
		auto producer = castl::make_shared<GPUGraph>();
		recordWrite(*producer, BufferHandle(x), false);
		producer->Rast(RenderPass::New(y, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,1,0,1))));
		auto write = submit(std::move(producer), "scope write X and Y", written);
		auto consumer = castl::make_shared<GPUGraph>();
		recordWrite(*consumer, BufferHandle(z), true);
		recordRead(*consumer, BufferHandle(x), xTarget);
		auto read = submit(std::move(consumer), "scope unrelated Z then read X", consumed);
		auto zDraw = castl::make_shared<GPUGraph>();
		recordRead(*zDraw, BufferHandle(z), zTarget);
		submit(std::move(zDraw), "scope read Z", independentRead);

		std::array<Trace, 2> viewTraces;
		std::array<ImageHandle, 2> viewTargets{ CreateCaptureRT(ctx, size, size), CreateCaptureRT(ctx, size, size) };
		struct SampleVertex { float position[3]; float uv[2]; };
		std::array<SampleVertex, 3> const sampleVertices{{
			{{-0.5f,-0.5f,0.5f},{0,0}}, {{0.5f,-0.5f,0.5f},{0,0}}, {{0,0.5f,0.5f},{0,0}}
		}};
		auto sampleLayout = VertexInputsDescriptor::Create(sizeof(SampleVertex), {
			VertexAttribute::Create(offsetof(SampleVertex, position), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(SampleVertex, uv), VertexInputFormat::eR32G32_SFloat, CANAME("TEXCOORD"))
		}, false);
		for (size_t i = 0; i < viewTargets.size(); ++i)
		{
			auto params = backend.CreateShaderStruct(CANAME("SamplingTextureData"));
			require(bool(params), "missing texture view shader parameters");
			auto swizzle = i ? GPUTextureSwizzle::SingleChannel(EColorChannel::eR) : GPUTextureSwizzle::Create();
			params->SetImage(CANAME("testTexture"), ImageHandle(yTexture),
				GPUTextureView::CreateDefaultForSampling(ETextureFormat::E_R8G8B8A8_UNORM, swizzle));
			params->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());
			auto graph = castl::make_shared<GPUGraph>();
			BufferHandle vertices(CANAME("ScopedViewVertices"));
			graph->AllocBuffer(vertices, GPUBufferDescriptor::Create(sampleVertices.size(), sizeof(SampleVertex)))
				.ScheduleData(vertices, sampleVertices)
				.Rast(RenderPass::New(viewTargets[i], AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1,0,0,1)))
					.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithTextureSampling") })
					.SetParam(CANAME("textureData"), params)
					.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), sampleLayout)
						.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertices).Draw(3))));
			submit(std::move(graph), i ? "scope read Y red view" : "scope read Y default view", viewTraces[i]);
		}

		if (!test.points.Empty())
			require(WaitGraphPoints(backend, test.points, 10'000'000'000ull) == GPUWaitStatus::Complete,
				"resource-scope graph did not complete");
		auto pixel = [&](ImageHandle const& image, int xPos) {
			bool ok = false;
			auto pixels = ReadbackRGBA(ctx, image, size, size, &ok);
			require(ok, "resource-scope readback failed");
			return PixelAtRGBA(pixels, size, size, xPos, 32);
		};
		using Color = std::array<uint8_t, 4>;
		require(pixel(xTarget, 16) == Color{255,0,0,255} && pixel(xTarget, 48) == Color{0,0,255,255},
			"X must be visible to its graphics reader");
		require(pixel(y, 32) == Color{0,255,0,255}, "independent Y clear was lost");
		require(pixel(zTarget, 48) == Color{255,0,0,255} && pixel(zTarget, 16) == Color{0,0,255,255},
			"Z prefix must reach its own graphics reader");
		require(pixel(viewTargets[0], 32) == Color{0,0,255,255} && pixel(viewTargets[1], 32) == Color{0,0,0,255},
			"Y default and red-swizzled views must sample the original color differently");

		if (!write.deferred)
		{
			std::cout << "[graph-use] synchronous fallback; pixels checked\n";
			return;
		}
#ifndef CA_SHADER_LIFETIME_PROBES
		(void)direct;
		(void)compute;
		(void)read;
		std::cout << "[graph-use] ordinary build; pixels checked\n";
		return;
#else
		auto writes = std::span(written.events.data(), written.count);
		auto reads = std::span(consumed.events.data(), consumed.count);
		auto published = [](auto events, void const* resource, EGPUQueueType queue) {
			uint64_t value = 0;
			for (auto const& event : events)
				if (event.kind == Kind::Publish && event.resource == resource && event.queue == queue)
					value = std::max(value, event.value);
			return value;
		};
		void const* xUse = nullptr;
		void const* yUse = nullptr;
		for (auto const& event : writes)
		{
			if (event.kind != Kind::Publish) continue;
			bool usedByReader = published(reads, event.resource, direct) || published(reads, event.resource, compute);
			auto& identity = usedByReader ? xUse : yUse;
			require(!identity || identity == event.resource, "resource identities were not unique to X and Y");
			identity = event.resource;
		}
		require(xUse && yUse && xUse != yUse, "X UAV and vertex views must share one resource identity, distinct from Y");
		for (auto const& trace : viewTraces)
		{
			auto view = std::span(trace.events.data(), trace.count);
			require(published(view, yUse, direct) != 0, "Y sampling view did not publish under its texture identity");
			require(std::none_of(view.begin(), view.end(), [](auto const& event) { return event.kind == Kind::Wait; }),
				"Y-only draw waited on an unrelated queue");
		}
		if (!write.points.Value(compute))
		{
			require(std::none_of(reads.begin(), reads.end(), [](auto const& event) { return event.kind == Kind::Wait; }),
				"single physical queue must not wait on its own completion timeline");
			std::cout << "[graph-use] single physical queue; independent queue coverage unavailable\n";
			return;
		}
		auto const xPoint = write.points.Value(compute);
		auto const yPoint = write.points.Value(direct);
		require(xPoint && yPoint && write.submissions == 2 && read.points.Value(compute) && read.points.Value(direct),
			"scope graphs must submit to their independent actual queues");
		auto const producerWait = std::any_of(writes.begin(), writes.end(), [](auto const& event) {
			return event.kind == Kind::Wait;
		});
		auto const falseWait = std::any_of(reads.begin(), reads.end(), [&](auto const& event) {
			return event.kind == Kind::Wait && event.queue == compute && event.producer == direct && event.value >= yPoint;
		});
		auto const trueWait = std::any_of(reads.begin(), reads.end(), [&](auto const& event) {
			return event.kind == Kind::Wait && event.queue == direct && event.producer == compute && event.value >= xPoint;
		});
		std::cout << "[graph-use] producerWait=" << producerWait << " unrelatedWait=" << falseWait << " requiredWait=" << trueWait
			<< " Xdirect=" << published(writes, xUse, direct) << " Xcompute=" << published(writes, xUse, compute)
			<< " Ydirect=" << published(writes, yUse, direct) << " Ycompute=" << published(writes, yUse, compute) << '\n';
		require(!falseWait && trueWait, "independent compute Z waited on Y, or graphics failed to wait on X");
		require(!producerWait, "independent writes to X and Y must not wait on each other");
		require(published(writes, xUse, compute) == xPoint && !published(writes, xUse, direct)
			&& published(writes, yUse, direct) == yPoint && !published(writes, yUse, compute),
			"X and Y must publish only their actual queue points");
#endif
	}

	void TestDeferredGraphQueues(TestContext& ctx)
	{
		if (EnvTextA("CASCADED_POOL_CASE") == "replay")
			return pooled_buffer_test::Replay(ctx);
#ifdef CA_SHADER_LIFETIME_PROBES
		if (auto const mode = EnvTextA("CASCADED_POOL_CASE"); !mode.empty())
			return TestPooledBuffers(ctx, mode);
#endif
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		auto const fault = EnvTextA("CASCADED_GS_FAULT");
		bool const injectHandoff = fault.empty() && EnvTextA("CASCADED_TEST_FAIL_GRAPH_HANDOFF") == "1";
		bool const useOrdinaryFault = (!fault.empty() || injectHandoff) &&
			EnvTextA("CASCADED_TEST_ORDINARY_HANDOFF") == "1";
		bool const vk = ctx.backendName == "vulkan";
		unsigned const faultStage = fault == "submit" ? 1 : fault == "wait" ? 2 : fault == "signal" ? 3 : 0;
		DeferredGraphTest::Require(fault.empty() || (faultStage && (!vk || faultStage == 1)),
			"unsupported graph synchronization fault");
#ifndef CA_SHADER_LIFETIME_PROBES
		DeferredGraphTest::Require(fault.empty(), "graph synchronization fault probes are unavailable");
#endif
		bool const combineFault = !vk && faultStage;
#endif
#ifndef NDEBUG
		std::array<uint64_t, 2> plannerWaits{};
		if (ctx.backendName == "d3d12")
		{
			auto planner = reinterpret_cast<void (*)(uint64_t*)>(GetProcAddress(
				GetModuleHandleA("D3D12RenderBackend.dll"), "TestGraphReadBeforeOverwrite"));
			DeferredGraphTest::Require(planner != nullptr, "missing D3D12 first-conflict planner probe");
			planner(plannerWaits.data());
			std::cout << "[graph-use] compatibleReadWait=" << plannerWaits[0]
				<< " overwriteWait=" << plannerWaits[1] << std::endl;
		}
#endif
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
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
		auto executeFaultGraph = [&](castl::shared_ptr<GPUGraph> const& graph) {
			if (!useOrdinaryFault) return ExecuteGraphDeferred(backend, scheduler.get(), graph);
			auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
			auto resultProbe = reinterpret_cast<void (*)(GraphSubmissionResult*) noexcept>(
				GetProcAddress(module, "TestOrdinaryGraphResult"));
			DeferredGraphTest::Require(resultProbe != nullptr, "missing ordinary failure result probe");
			backend.ExecuteGraph(scheduler.get(), graph);
			GraphSubmissionResult result;
			resultProbe(&result);
			std::cout << "[ordinary] handoff status=" << static_cast<int>(result.status)
				<< " error=" << static_cast<int>(result.error) << " count=" << result.submissions
				<< " submitted=" << result.submittedMask << " signaled=" << result.signaledMask << std::endl;
			return result;
		};
#endif
		for (size_t i = 0; i < targets.size(); ++i)
		{
			auto compute = castl::make_shared<GPUGraph>();
			auto batch = ComputeBatch::New(true);
			params->SetValue(CANAME("shift"), i ? 0.25f : -0.25f);
			ShaderStructDic blocks;
			blocks[CANAME("kernelParams")] = params;
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphKernels") }, i ? "rightKernel" : "leftKernel", 3, 1, 1, blocks);
			compute->Comp(batch);
			GraphSubmissionResult write;
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
			if (!combineFault)
				write = useOrdinaryFault ? executeFaultGraph(compute) :
#endif
				test.Submit(scheduler.get(), compute, i ? "compute overwrite" : "compute write");
			if (write.deferred)
				DeferredGraphTest::Require(write.points.Value(EGPUQueueType::eCompute) ||
					(ctx.backendName == "vulkan" && write.points.Value(EGPUQueueType::eDirect)),
					"compute dispatch has no actual compute or aliased direct point");
			if (i && ctx.backendName == "d3d12")
				DeferredGraphTest::Require(test.queueWaits > 0, "compute overwrite did not wait on the direct reader");

			auto draw =
#if !defined(NDEBUG) || defined(CA_SHADER_LIFETIME_PROBES)
				combineFault ? compute :
#endif
				castl::make_shared<GPUGraph>();
			draw->Rast(RenderPass::New(targets[i], AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,1,1)))
				.SetShaderInfo({ CAPATH("Shaders/Test/TestNaiveTriangle") })
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), buffer).Draw(3))));
#ifdef CA_SHADER_LIFETIME_PROBES
			if (faultStage)
			{
				if (vk)
				{
					// The external draw owns no transient storage. Record independent
					// local operations on the same rejected Direct batch to witness
					// retention of the failed executor through the isolated retry.
					ImageHandle const color(CANAME("FaultLocalColor"));
					draw->AllocImage(color, GPUTextureDescriptor::Create(size, size, ETextureFormat::E_R8G8B8A8_UNORM));
					draw->Rast(RenderPass::New(color, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1,0,0,1))));
					std::array<uint32_t, 4> const words{17, 23, 29, 31};
					draw->AllocAndUploadBuffer(BufferHandle(CANAME("FaultLocalUpload")), words);
				}
				auto module = GetModuleHandleA(vk ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
				auto arm = reinterpret_cast<unsigned (*)(unsigned) noexcept>(
					GetProcAddress(module, "TestGraphSyncFault"));
				auto const direct = static_cast<uint32_t>(EGPUQueueType::eDirect);
				auto const computeBit = static_cast<uint32_t>(EGPUQueueType::eCompute);
				DeferredGraphTest::Require(arm && (!vk || (write.deferred && write.points.Value(EGPUQueueType::eCompute))),
					"fault matrix requires a separate compute timeline and its fault probe");
				arm(faultStage);
				auto const failed = executeFaultGraph(draw);
				auto const expected = faultStage == 2 ? GraphError::Wait :
					faultStage == 3 ? GraphError::Signal : GraphError::Submit;
				DeferredGraphTest::Require(arm(0) == faultStage && failed.status == GraphStatus::Partial &&
					failed.error == expected, "fault did not hit its intended stage after a successful prefix");
				DeferredGraphTest::Require(failed.submissions == (faultStage == 3 ? 2u : 1u) &&
					failed.submittedMask == (computeBit | (faultStage == 3 ? direct : 0)) &&
					failed.signaledMask == computeBit && !(failed.completedMask & direct) &&
					!failed.points.Value(EGPUQueueType::eDirect) &&
					failed.points.Value(EGPUQueueType::eCompute) > write.points.Value(EGPUQueueType::eCompute),
					"failed graph reported unexpected work or an unpublished completion point");
				DeferredGraphTest::Require(WaitGraphPoints(backend, failed.points, 5000000000ULL) == GPUWaitStatus::Complete,
					"successful prefix completion point could not be drained");
				auto const retry = executeFaultGraph(draw);
				DeferredGraphTest::Require(retry.status == GraphStatus::Rejected && !retry.submissions &&
					!retry.submittedMask && !retry.signaledMask && retry.points.Empty(),
					"backend reused quarantined work");
				std::cout << "[gs-fault] stage=" << fault << " hit=1 ordinary=" << useOrdinaryFault
					<< " submissions=" << failed.submissions << " submitted=" << failed.submittedMask
					<< " signaled=" << failed.signaledMask << " retry=isolated" << std::endl;
				return;
			}
#endif
#ifndef NDEBUG
			if (i == 0 && injectHandoff)
			{
				bool const vk = ctx.backendName == "vulkan";
				auto module = GetModuleHandleA(vk ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
				auto arm = reinterpret_cast<void(*)()>(GetProcAddress(module, "FailNextGraphHandoffForTest"));
				DeferredGraphTest::Require(arm && write.deferred && write.points.Value(EGPUQueueType::eCompute),
					"failure case requires separate compute queue");
				arm();
				auto failed = executeFaultGraph(draw);
				DeferredGraphTest::Require(failed.status == GraphStatus::Partial &&
					failed.error == (vk ? GraphError::Submit : GraphError::Signal),
					"failed graph did not retain the successful prefix");
				DeferredGraphTest::Require(vk
					? failed.points.Value(EGPUQueueType::eCompute) > write.points.Value(EGPUQueueType::eCompute)
						&& !failed.points.Value(EGPUQueueType::eDirect)
					: (failed.submittedMask & ~failed.signaledMask) != 0,
					"partial graph fabricated a completion signal");
				auto retry = executeFaultGraph(draw);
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
		TestDeferredResourceUses(ctx, scheduler.get());
#ifndef NDEBUG
		if (ctx.backendName == "d3d12")
			DeferredGraphTest::Require(plannerWaits == std::array<uint64_t, 2>{3, 7},
				"compatible read must wait only on writer 3; overwrite must wait on reader 7");
#endif
	}
