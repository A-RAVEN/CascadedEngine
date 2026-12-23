// GM-08B. Keep content readbacks out of the allocator trace.
void TestTransientRetention(TestContext& ctx)
{
	auto require = [](bool ok, std::string const& why) {
		if (!ok) throw std::runtime_error("TestTransientRetention: " + why);
	};
	auto env = [](char const* name) -> std::string {
		auto const* value = std::getenv(name);
		return value ? value : "";
	};
	auto const scenario = env("CASCADED_RETENTION_CASE");
	auto const mode = env("CASCADED_RETENTION_MODE");
	auto const run = env("CASCADED_GPU_MEMORY_RUN");
	bool const detail = mode == "detail";
	require(ctx.backendName == "d3d12" && !run.empty() && (detail || mode == "verify")
		&& (env("CASCADED_GPU_MEMORY_STATS") == "1") == detail
		&& !env("CASCADED_GPU_MEMORY_REPORT").empty() == detail, "unexpected configuration");
	std::vector<std::string> stages;
	if (scenario == "mixed")
		stages = {"large", "small", "zero", "large", "large", "small", "zero", "large"};
	else
	{
		require(scenario == "large" || scenario == "small" || scenario == "zero", "unexpected case");
		stages.push_back(scenario);
	}

	constexpr uint32_t largeWords = 65'536, smallWords = 1'024, extent = largeWords + 64;
	constexpr auto direct = EGPUQueueType::eDirect;
	constexpr auto mask = static_cast<uint32_t>(direct);
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto checkpoint = [&](std::string const& phase) -> std::ostream& {
		if (detail) gpu_memory_test::Sample(backend, phase);
		return std::cout << "[retention] v=1 run=" << run << " case=" << scenario << " mode=" << mode
			<< " phase=" << phase;
	};
	checkpoint("baseline") << std::endl;
	auto output = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(extent, sizeof(uint32_t)),
		EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
	require(bool(output), "output unavailable");
	checkpoint("ready") << " words=" << extent << std::endl;
	uintptr_t owner = 0;
	uint64_t generation = 0, lastPoint = 0;
	uint32_t index = 0;
	auto execute = [&](std::string const& kind) {
		++index;
		auto const label = std::to_string(index) + "." + kind;
		uint32_t const count = kind == "large" ? largeWords : kind == "small" ? smallWords : 0;
		uint32_t const sentinel = 0xf0000000u + index;
		BufferHandle const target(output);
		auto graph = castl::make_shared<GPUGraph>();
		std::vector<uint32_t> initial(extent, sentinel), input(count);
		if (!count)
			for (uint32_t j = 0; j < smallWords; ++j) initial[j] = index * 100000u + j + 17u;
		graph->ScheduleData(target, initial);
		if (count)
		{
			BufferHandle const source(CANAME("RetentionSource"));
			for (uint32_t j = 0; j < count; ++j) input[j] = index * 100000u + j;
			graph->AllocBuffer(source, GPUBufferDescriptor::Create(count, sizeof(uint32_t))).ScheduleData(source, input);
			auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			require(bool(params), "GraphSyncParams unavailable");
			params->SetBuffer(CANAME("inputValues"), source).SetBuffer(CANAME("outputValues"), target)
				.SetValue(CANAME("increment"), 17u);
			auto batch = ComputeBatch::New(false);
			batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncAliasKernel", count / 64, 1, 1,
				{{CANAME("syncParams"), params}});
			graph->Comp(batch);
		}

		auto const result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
		auto const& points = result.points;
		auto const point = points.Value(direct);
		if (index == 1)
		{
			owner = points.owner;
			generation = points.generation;
		}
		require(result.status == GraphStatus::Success && result.error == GraphError::None && result.deferred
			&& result.submissions && !result.presentAttempts && result.submittedMask == mask && result.signaledMask == mask
			&& point > lastPoint && !points.Value(EGPUQueueType::eCompute) && !points.Value(EGPUQueueType::eCopy)
			&& owner && generation && points.owner == owner && points.generation == generation,
			label + " missing deferred Direct submission or timeline changed");
		lastPoint = point;
		checkpoint(label + ".submitted") << " input=" << count << " output=" << extent << " sentinel=" << sentinel
			<< " deferred=" << result.deferred << " submissions=" << result.submissions << " presented=" << result.presentAttempts
			<< " submittedMask=" << result.submittedMask << " signaledMask=" << result.signaledMask
			<< " sameOwner=" << (points.owner == owner) << " generation=" << points.generation
			<< " direct=" << point << " status=success" << std::endl;
		graph.reset();
		checkpoint(label + ".released") << std::endl;
		require(WaitGraphPoints(backend, points, 10'000'000'000ull) == GPUWaitStatus::Complete, label + " point wait failed");
		checkpoint(label + ".completed") << " generation=" << points.generation << " direct=" << point
			<< " wait=complete" << std::endl;
		if (detail) return;

		std::vector<uint32_t> actual(extent, ~sentinel);
		auto token = backend.Readback(target, {reinterpret_cast<uint8_t*>(actual.data()), actual.size() * sizeof(uint32_t)});
		require(bool(token), label + " missing readback");
		token->Wait();
		require(token->IsReady(), label + " readback not ready");
		uint64_t hash = 14695981039346656037ull;
		for (uint32_t j = 0; j < extent; ++j)
		{
			auto const expected = j < (count ? count : smallWords) ? index * 100000u + j + 17u : sentinel;
			if (actual[j] != expected) throw std::runtime_error(label + " output mismatch at word " + std::to_string(j));
			hash = (hash ^ actual[j]) * 1099511628211ull;
		}
		checkpoint(label + ".verified") << " words=" << extent << " hash=" << hash << std::endl;
	};
	for (auto const& stage : stages)
		for (unsigned slot = 0; slot < 4; ++slot) execute(stage);
	backend.WaitIdle();
	checkpoint("drained") << std::endl;
	// Drain drops graph references. Only the next use resets each slot's transient allocator.
	for (unsigned slot = 0; slot < 4; ++slot) execute("sweep");
	backend.WaitIdle();
	checkpoint("swept") << std::endl;
	castl::weak_ptr<GPUBuffer> released(output);
	output.reset();
	require(released.expired(), "output still retained after final drain");
	checkpoint("end") << " graphs=" << index << " expired=1" << std::endl;
}
