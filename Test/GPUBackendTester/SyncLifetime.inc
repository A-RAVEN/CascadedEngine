static void TestSyncLifetime(TestContext& ctx)
{
	constexpr auto direct = EGPUQueueType::eDirect;
	constexpr auto compute = EGPUQueueType::eCompute;
	constexpr uint64_t waitNs = 3000000000ull;
	constexpr uint32_t elements = 4;
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
	using GateAction = bool (*)(CRenderBackend*, int) noexcept;
	auto gateAction = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
	auto ordinaryResult = reinterpret_cast<void (*)(GraphSubmissionResult*) noexcept>(
		GetProcAddress(module, "TestOrdinaryGraphResult"));
	auto testReuse = reinterpret_cast<bool (*)(CRenderBackend*) noexcept>(
		GetProcAddress(module, "TestGraphResourceReuse"));
	DeferredGraphTest::Require(gateAction && ordinaryResult && testReuse, "missing lifecycle test exports");
	DeferredGraphTest::Require(testReuse(&backend), "controlled same-storage replacement failed");

	struct Gate
	{
		CRenderBackend& backend;
		GateAction action;
		std::atomic<bool> timedOut{false};
		std::jthread watchdog;
		bool armed = false;

		void Arm()
		{
			armed = action(&backend, 3);
			DeferredGraphTest::Require(armed, "could not arm Compute lifecycle gate");
			auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			watchdog = std::jthread([this, deadline](std::stop_token stop) {
				while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline)
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				if (!stop.stop_requested())
				{
					timedOut = true;
					action(&backend, 1);
				}
			});
		}

		bool Open()
		{
			if (watchdog.joinable())
			{
				watchdog.request_stop();
				watchdog.join();
			}
			return action(&backend, 1);
		}

		~Gate()
		{
			if (!armed) return;
			try
			{
				if (!Open()) return;
				backend.WaitIdle();
				action(&backend, 2);
			}
			catch (...) {}
		}
	};

	auto makeBuffer = [&](char const* name, EBufferUsageFlags usage) {
		auto resource = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(elements, sizeof(uint32_t)),
			EBufferUsage::eStructuredBuffer | usage);
		DeferredGraphTest::Require(bool(resource), "could not allocate lifecycle buffer");
		resource->SetName(name);
		return resource;
	};
	auto only = [](GPUCompletionSet const& all, EGPUQueueType queue) {
		GPUCompletionSet set;
		set.owner = all.owner;
		set.generation = all.generation;
		set.Add({queue, all.Value(queue)});
		DeferredGraphTest::Require(!set.Empty(), "missing lifecycle queue point");
		return set;
	};
	auto wait = [&](GPUCompletionSet const& points) {
		DeferredGraphTest::Require(!points.Empty() && WaitGraphPoints(backend, points, waitNs) == GPUWaitStatus::Complete,
			"lifecycle queue point did not complete");
	};
	auto read = [&](BufferHandle const& output, std::array<uint32_t, elements> const& input, uint32_t increment) {
		std::array<uint32_t, elements> actual{};
		auto token = backend.Readback(output, {reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)});
		DeferredGraphTest::Require(bool(token), "missing lifecycle readback");
		token->Wait();
		DeferredGraphTest::Require(token->IsReady(), "lifecycle readback did not complete");
		for (size_t i = 0; i < input.size(); ++i)
			DeferredGraphTest::Require(actual[i] == input[i] + increment, "lifecycle readback contains the wrong generation");
	};
	auto readClear = [&](ImageHandle const& target, std::array<uint8_t, 4> const& expected) {
		bool ok = false;
		auto pixels = ReadbackRGBA(ctx, target, 4, 4, &ok);
		DeferredGraphTest::Require(ok && CenterPixelRGBA(pixels, 4, 4) == expected,
			"lifecycle clear output contains the wrong generation");
	};
	auto addKernel = [&](GPUGraph& graph, auto const& params, bool async) {
		auto batch = ComputeBatch::New(async);
		batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncKernel", elements, 1, 1,
			{{CANAME("syncParams"), params}});
		graph.Comp(batch);
	};
	auto clear = [](GPUGraph& graph, ImageHandle const& target, GraphicsClearValue color) {
		graph.Rast(RenderPass::New(target, AttachmentConfig::Clear(color)));
	};
	auto setParams = [](auto const& params, BufferHandle const& input, BufferHandle const& output, uint32_t n) {
		params->SetBuffer(CANAME("inputValues"), input).SetBuffer(CANAME("outputValues"), output)
			.SetValue(CANAME("increment"), n);
	};

	for (bool ordinary : {true, false})
	{
		auto const* entry = ordinary ? "ordinary" : "deferred";
		auto submit = [&](castl::shared_ptr<GPUGraph> const& graph, char const* phase) {
			std::cout << "[sync-lifetime] phase=" << phase << " entry=" << entry
				<< " graph=" << reinterpret_cast<uintptr_t>(graph.get()) << std::endl;
			GraphSubmissionResult result;
			if (ordinary)
			{
				backend.ExecuteGraph(scheduler.get(), graph);
				ordinaryResult(&result);
			}
			else result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			DeferredGraphTest::Require(result.status == GraphStatus::Success && result.deferred && !result.points.Empty(),
				"lifecycle graph did not submit asynchronously");
			return result.points;
		};
		constexpr std::array<uint32_t, elements> oldValues{9, 21, 63, 256};
		constexpr std::array<uint32_t, elements> newValues{301, 512, 909, 1701};
		constexpr uint32_t oldIncrement = 13, newIncrement = 57;
		auto oldInput = makeBuffer("sync-lifetime-old-input", EBufferUsage::eDataDst);
		// Keep the second generation physically independent while old Compute is gated.
		std::array<decltype(oldInput), 2> occupancy;
		if (ctx.backendName == "d3d12")
		{
			constexpr size_t half = 32768 / sizeof(uint32_t);
			for (size_t i = 0; i < occupancy.size(); ++i)
			{
				occupancy[i] = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(half - i * elements, sizeof(uint32_t)),
					EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst);
				DeferredGraphTest::Require(bool(occupancy[i]), "lifetime occupancy allocation");
			}
		}
		auto oldOutput = makeBuffer("sync-lifetime-old-output", EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
		auto oldTarget = CreateCaptureRT(ctx, 4, 4);
		{
			auto upload = backend.CreateRecordingGraph();
			upload->ScheduleData(BufferHandle(oldInput), oldValues.data(), sizeof(oldValues));
			wait(submit(upload, "upload"));
			auto warmOutput = makeBuffer("sync-lifetime-warm-output", EBufferUsage::eUnorderedAccess);
			auto warmParams = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			DeferredGraphTest::Require(bool(warmParams), "missing lifecycle shader parameters");
			setParams(warmParams, BufferHandle(oldInput), BufferHandle(warmOutput), 1);
			auto warm = backend.CreateRecordingGraph();
			addKernel(*warm, warmParams, true);
			wait(submit(warm, "prepare"));
		}
		backend.WaitIdle();

		castl::weak_ptr<GPUBuffer> oldWitness(oldInput);
		auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
		DeferredGraphTest::Require(bool(params), "missing old lifecycle parameters");
		setParams(params, BufferHandle(oldInput), BufferHandle(oldOutput), oldIncrement);
		auto oldGraph = backend.CreateRecordingGraph();
		clear(*oldGraph, oldTarget, GraphicsClearValue::ClearColor(1, 0, 0, 1));
		addKernel(*oldGraph, params, true);
		auto const oldIdentity = reinterpret_cast<uintptr_t>(oldInput.get());
		auto const oldOutputIdentity = reinterpret_cast<uintptr_t>(oldOutput.get());
		auto const oldTargetIdentity = reinterpret_cast<uintptr_t>(oldTarget.GetExternalManagedTexture().get());
		Gate gate{backend, gateAction};
		gate.Arm();
		auto const oldPoints = submit(oldGraph, "old");
		auto const gatedPoint = only(oldPoints, compute);
		auto const freePoint = only(oldPoints, direct);
		oldGraph.reset();
		params.reset();
		oldInput.reset();
		wait(freePoint);
		DeferredGraphTest::Require(WaitGraphPoints(backend, gatedPoint, 0) == GPUWaitStatus::Pending &&
			!oldWitness.expired() && !gate.timedOut, "old graph did not retain its input across partial completion");
		std::cout << "[sync-lifetime] phase=partial entry=" << entry << " input=" << oldIdentity
			<< " output=" << oldOutputIdentity << " target=" << oldTargetIdentity << " direct=" << oldPoints.Value(direct)
			<< " compute=" << oldPoints.Value(compute) << " alive=1" << std::endl;

		auto newInput = makeBuffer("sync-lifetime-new-input", EBufferUsage::eDataDst);
		auto newOutput = makeBuffer("sync-lifetime-new-output", EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
		auto newTarget = CreateCaptureRT(ctx, 4, 4);
		auto newParams = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
		DeferredGraphTest::Require(bool(newParams), "missing new lifecycle parameters");
		setParams(newParams, BufferHandle(newInput), BufferHandle(newOutput), newIncrement);
		auto newGraph = backend.CreateRecordingGraph();
		newGraph->ScheduleData(BufferHandle(newInput), newValues.data(), sizeof(newValues));
		clear(*newGraph, newTarget, GraphicsClearValue::ClearColor(0, 1, 0, 1));
		addKernel(*newGraph, newParams, false);
		auto const newPoints = submit(newGraph, "new");
		DeferredGraphTest::Require(!newPoints.Value(compute), "new generation unexpectedly used the gated queue");
		wait(only(newPoints, direct));
		DeferredGraphTest::Require(WaitGraphPoints(backend, gatedPoint, 0) == GPUWaitStatus::Pending &&
			!oldWitness.expired() && !gate.timedOut, "new generation did not finish independently of retained old input");
		std::cout << "[sync-lifetime] phase=second-slot entry=" << entry
			<< " input=" << reinterpret_cast<uintptr_t>(newInput.get())
			<< " output=" << reinterpret_cast<uintptr_t>(newOutput.get())
			<< " target=" << reinterpret_cast<uintptr_t>(newTarget.GetExternalManagedTexture().get())
			<< " direct=" << newPoints.Value(direct) << " alive=1" << std::endl;

		DeferredGraphTest::Require(gate.Open() && !gate.timedOut, "lifecycle gate reached watchdog deadline");
		wait(oldPoints);
		if (ctx.backendName == "vulkan")
		{
			auto mirror = makeBuffer("sync-lifetime-mirror", EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
			auto copy = backend.CreateRecordingGraph();
			auto repeat = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			DeferredGraphTest::Require(bool(repeat), "missing readback parameters");
			setParams(repeat, BufferHandle(oldOutput), BufferHandle(mirror), 0);
			addKernel(*copy, repeat, false);
			wait(submit(copy, "return-direct"));
			read(BufferHandle(mirror), oldValues, oldIncrement);
		}
		read(BufferHandle(oldOutput), oldValues, oldIncrement);
		read(BufferHandle(newOutput), newValues, newIncrement);
		readClear(oldTarget, {255, 0, 0, 255});
		readClear(newTarget, {0, 255, 0, 255});
		backend.WaitIdle();
		DeferredGraphTest::Require(oldWitness.expired(), "old graph input remained retained after retirement");
		DeferredGraphTest::Require(gateAction(&backend, 2), "could not clean up completed lifecycle gate");
		gate.armed = false;
		std::cout << "[sync-lifetime] phase=retired entry=" << entry << " alive=0 oldRead=1 newRead=1" << std::endl;
	}
	std::cout << "[sync-lifetime] phase=pass" << std::endl;
}
