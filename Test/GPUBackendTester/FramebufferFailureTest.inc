// Faults are armed only on the calling thread and consumed at an actual device creation.
void TestFramebufferFailure(TestContext& ctx)
{
	auto require = DeferredGraphTest::Require;
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto arm = reinterpret_cast<bool (*)(unsigned)>(GetProcAddress(
		GetModuleHandleA("VulkanRenderBackend.dll"), "FailFramebufferCreationForTest"));
	auto const mode = EnvTextA("CASCADED_FB_MODE");
	bool const deferred = mode == "deferred";
	unsigned const ordinal = std::stoul(EnvTextA("CASCADED_FB_ORDINAL"));
	require(arm && (deferred || mode == "sync") && ordinal >= 1 && ordinal <= 2, "invalid fault parameters");

	auto execute = [&](auto const& graph) {
		return deferred ? ExecuteGraphDeferred(backend, scheduler.get(), graph)
			: ExecuteGraphTracked(backend, scheduler.get(), graph);
	};
	auto finish = [&](auto const& graph) {
		auto result = execute(graph);
		require(result.status == GraphStatus::Success && !result.Failed() && result.submissions &&
			result.deferred == deferred && result.submittedMask == result.signaledMask && !result.presentAttempts,
			"expected successful offscreen execution in requested mode");
		if (deferred)
			require(!result.points.Empty() && WaitGraphPoints(backend, result.points, 10'000'000'000ull)
				== GPUWaitStatus::Complete, "recovery point did not complete");
		else require(result.IsComplete(), "synchronous completion missing");
	};
	auto empty = execute(castl::make_shared<GPUGraph>());
	require(empty.status == GraphStatus::Empty && !empty.Failed() && !empty.submissions && empty.points.Empty(),
		"empty graph rejected");

	struct Target
	{
		uint32_t width, height;
		ImageHandle image;
		std::vector<uint8_t> sentinel;
	};
	std::vector<Target> targets;
	auto initial = castl::make_shared<GPUGraph>();
	for (uint32_t i : {0u, 1u})
	{
		uint32_t width = 64 + 32 * i, height = 48 + 16 * i;
		Target t{width, height, CreateCaptureRT(ctx, width, height), std::vector<uint8_t>(width * height * 4)};
		for (size_t j = 0; j < t.sentinel.size(); ++j) t.sentinel[j] = uint8_t(137 * j + 17 * i + 53);
		targets.push_back(std::move(t));
	}
	if (deferred) std::reverse(targets.begin(), targets.end());
	for (auto& t : targets) initial->ScheduleData(t.image, t.sentinel.data(), t.sentinel.size());
	auto makeStorage = [&] {
		auto buffer = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, 4),
			EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer);
		require(bool(buffer), "storage creation failed");
		return buffer;
	};
	auto storage = makeStorage();
	std::array<uint32_t, 4> sentinel{7, 17, 27, 37}, changed{11, 12, 13, 14};
	initial->ScheduleData(BufferHandle(storage), sentinel.data(), sizeof(sentinel));
	finish(initial);
	auto pixels = [&](Target const& t) {
		bool ok = false;
		auto data = ReadbackRGBA(ctx, t.image, t.width, t.height, &ok);
		require(ok, "RT readback failed");
		return data;
	};
	auto verifyBuffer = [&](auto const& expected) {
		std::array<uint32_t, 4> actual{};
		auto token = backend.Readback(BufferHandle(storage),
			std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)));
		require(bool(token), "buffer readback failed");
		token->Wait();
		require(actual == expected, "buffer contents wrong");
	};
	auto unchanged = [&] {
		for (auto const& t : targets) require(pixels(t) == t.sentinel, "target sentinel mismatch");
		verifyBuffer(sentinel);
	};
	unchanged();

	std::array<float, 9> vertices{-0.7f,-0.7f,0.5f, 0.7f,-0.7f,0.5f, 0.f,0.7f,0.5f};
	auto layout = VertexInputsDescriptor::Create(12, {
		VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")) }, false);
	auto mixed = [&] {
		auto graph = castl::make_shared<GPUGraph>();
		BufferHandle vertex(CANAME("FramebufferVertices"));
		graph->AllocBuffer(vertex, GPUBufferDescriptor::Create(3, 12))
			.ScheduleData(vertex, vertices).ScheduleData(BufferHandle(storage), changed.data(), sizeof(changed));
		for (auto const& t : targets)
			graph->Rast(RenderPass::New(t.image, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,1,0,1)))
				.SetShaderInfo({ CAPATH("Shaders/Test/TestNaiveTriangle") })
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertex).Draw(3))));
		return graph;
	};
	auto bad = mixed();
	auto only = makeStorage();
	castl::weak_ptr<GPUBuffer> witness(only);
	bad->ScheduleData(BufferHandle(only), changed.data(), sizeof(changed));
	only.reset();
	require(!witness.expired() && arm(ordinal), "fault not armed");
	auto failed = execute(bad);
	bad.reset();
	std::cout << "[fb] mode=" << mode << " ordinal=" << ordinal << " status=" << int(failed.status)
		<< " error=" << int(failed.error) << " submits=" << failed.submissions << " masks="
		<< failed.submittedMask << "/" << failed.signaledMask << "/" << failed.completedMask
		<< " pointsEmpty=" << failed.points.Empty() << " released=" << witness.expired() << std::endl;
	require(failed.status == GraphStatus::Failed && failed.error == GraphError::Recording &&
		failed.deferred == deferred && !failed.submissions && !failed.submittedMask && !failed.signaledMask &&
		!failed.completedMask && !failed.presentAttempts && !failed.presentSuccesses && failed.points.Empty(),
		"missing recording failure or phantom submission");
	require(witness.expired(), "unsubmitted graph owner retained");
	unchanged();
	finish(mixed());
	verifyBuffer(changed);
	for (auto const& t : targets)
	{
		auto data = pixels(t);
		require(CenterPixelRGBA(data, t.width, t.height) == std::array<uint8_t, 4>{255,0,0,255} &&
			data[0] == 0 && data[1] == 255 && data[2] == 0 && data[3] == 255, "missing draw or clear");
	}
	auto clear = castl::make_shared<GPUGraph>();
	for (auto const& t : targets)
		clear->Rast(RenderPass::New(t.image, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,0,1,1))));
	finish(clear);
	for (auto const& t : targets)
		require(CenterPixelRGBA(pixels(t), t.width, t.height) == std::array<uint8_t, 4>{0,0,255,255}, "clear failed");
	std::cout << "[fb] unchanged=1 recovered=2 buffer=1 clear=2" << std::endl;
}
