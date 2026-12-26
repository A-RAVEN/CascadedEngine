// Compare retained physical objects before and after ordinary graph submissions.
// Readbacks are deliberately postponed until all retirement observations are complete.
namespace graph_cache_test
{
	using namespace graphics_backend;
	using BudgetHook = void (*)(unsigned, uint64_t, uint64_t, bool) noexcept;
	using GateAction = bool (*)(CRenderBackend*, int) noexcept;

	struct Job
	{
		uint32_t chunk = 0, count = 0;
		BufferHandle output;
		ImageHandle image;
		std::vector<uint32_t> expected;
	};

	constexpr uint32_t Oversize = 2 * 1024 * 1024;
	void Require(bool condition, char const* why)
	{
		if (!condition) throw std::runtime_error(std::string("TestGraphCacheRetirement: ") + why);
	}

	// Independent integer-ratio comparison, including budgets near UINT64_MAX.
	void CheckPolicy()
	{
		std::array<cache_budget::Pressure, 2> domains{};
		for (uint64_t budget : std::array<uint64_t, 8>{1, 2, 7, 10, 11, 197, UINT64_MAX-1, UINT64_MAX})
		{
			auto floorRatio = [budget](unsigned n) {
				return (budget / 10) * n + ((budget % 10) * n) / 10;
			};
			auto const low = floorRatio(8);
			auto const high = floorRatio(9) + (((budget % 10) * 9) % 10 != 0);
			auto& domain = domains[0];
			Require(!domain.Update({0,0}) && !domain.Update({high - 1,budget}), "false high pressure");
			Require(domain.Update({high,budget}) && domain.Update({UINT64_MAX,budget}), "high pressure missed");
			Require(!domains[1].Update({low,budget}) && domain.active, "unrelated pressure domain");
			Require(domain.Update({low + 1,budget}) && !domain.Update({low,budget}), "low water");
		}
	}

	struct Gate
	{
		CRenderBackend& backend;
		GateAction action;
		bool armed = false, opened = false;
		~Gate()
		{
			if (armed)
			{
				if (!opened) action(&backend, 1);
				action(&backend, 2);
			}
		}
	};

	uint64_t Digest(std::vector<uint32_t> const& words)
	{
		uint64_t value = 14695981039346656037ull;
		for (auto word : words) value = (value ^ word) * 1099511628211ull;
		return value;
	}

	void Record(TestContext& ctx, GPUGraph& graph, Job& job, uint32_t step, bool async)
	{
		if (!job.chunk)
		{
			graph.Rast(RenderPass::New(job.image, AttachmentConfig::Clear(
				GraphicsClearValue::ClearColor(float(step % 2), float((step + 1) % 2), 0, 1))));
			return;
		}
		uint32_t const words = static_cast<uint32_t>(job.expected.size());
		BufferHandle source(CANAME("CacheRetirementInput"));
		graph.AllocBuffer(source, GPUBufferDescriptor::Create(words, 4));
		for (uint32_t i = 0; i < words; ++i)
			job.expected[i] = i * 65537u + (step + 7) * 313u;
		for (uint32_t i = 0; i < job.count; ++i)
		{
			auto const offset = i * job.chunk;
			graph.ScheduleData(source, job.expected.data() + offset / 4, job.chunk, offset);
		}
		uint32_t const last = job.count * job.chunk;
		graph.ScheduleData(source, job.expected.data() + last / 4, Oversize, last);
		auto params = ctx.pGPUBackend->CreateShaderStruct(CANAME("GraphSyncParams"));
		Require(bool(params), "missing reflected parameters");
		params->SetBuffer(CANAME("inputValues"), source).SetBuffer(CANAME("outputValues"), job.output)
			.SetValue(CANAME("increment"), 17u);
		auto batch = ComputeBatch::New(async);
		batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncAliasKernel", words / 64, 1, 1,
			{{CANAME("syncParams"), params}});
		graph.Comp(batch);
		for (auto& word : job.expected) word += 17;
	}

	void Verify(TestContext& ctx, Job const& job, uint32_t step)
	{
		if (!job.chunk)
		{
			bool ok = false;
			auto pixels = ReadbackRGBA(ctx, job.image, 8, 4, &ok);
			Require(ok && pixels.size() == 8 * 4 * 4, "clear readback size");
			for (size_t i = 0; i < pixels.size(); i += 4)
				Require(pixels[i] == 255 * (step % 2) && pixels[i + 1] == 255 * ((step + 1) % 2)
					&& pixels[i + 2] == 0 && pixels[i + 3] == 255, "clear output");
			std::cout << "[cache] verify=" << step << " bytes=" << pixels.size()
				<< " red=" << 255 * (step % 2) << std::endl;
			return;
		}
		std::vector<uint32_t> actual(job.expected.size());
		auto token = ctx.pGPUBackend->Readback(job.output, {reinterpret_cast<uint8_t*>(actual.data()), actual.size() * 4});
		Require(bool(token), "buffer readback");
		token->Wait();
		Require(token->IsReady() && actual == job.expected, "buffer contents");
		std::cout << "[cache] verify=" << step << " bytes=" << actual.size() * 4
			<< " digest=" << Digest(actual) << std::endl;
	}
}

void TestGraphCacheRetirement(TestContext& ctx)
{
	using namespace graph_cache_test;
	CheckPolicy();
	bool const injected = EnvTextA("CA_CACHE_MODE") == "pressure";
	bool const gated = EnvTextA("CA_CACHE_MODE") == "gate";
	bool const flip = EnvTextA("CA_CACHE_VARIANT") == "1";
	bool const detail = EnvTextA("CASCADED_GPU_MEMORY_STATS") == "1";
	auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
	auto setBudget = reinterpret_cast<BudgetHook>(GetProcAddress(module, "TestGraphCacheBudget"));
	auto gateAction = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
	Require((!injected || setBudget) && (!gated || gateAction), "missing isolated probe");
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto adapter = QueryExternalTextures(backend);
	Require(adapter.vendorId && adapter.adapterLuid, "missing physical adapter identity");
	std::cout << "[cache] device=" << adapter.deviceId << " vendor=" << adapter.vendorId << " luid=" << adapter.adapterLuid
		<< " pressure=" << injected << " gate=" << gated << " detail=" << detail << " flip=" << flip << std::endl;

	// Includes both directions through the dead band, unknown and zero budget, and two regrowths.
	struct Step { uint32_t kind, usage, budget; };
	std::vector<Step> plan{{1,70,100},{2,85,100},{0,91,100},{0,85,100},{0,80,100},{1,85,100},
		{2,98,100},{0,123,100},{0,86,100},{0,70,100},{2,85,100},{1,0,0},{0,152,100},{0,0,0},{0,80,100}};
	if (gated) plan = {{1,0,0},{2,0,0},{0,0,0},{0,0,0}};
	std::vector<Job> jobs(plan.size());
	for (size_t i = 0; i < plan.size(); ++i)
	{
		auto& job = jobs[i];
		if (!plan[i].kind) { job.image = CreateCaptureRT(ctx, 8, 4); continue; }
		bool const larger = (plan[i].kind == 1) != flip;
		job.chunk = larger ? 61'440u : 32'256u;
		job.count = larger ? 17 : 21;
		job.expected.resize((size_t(job.chunk) * job.count + Oversize) / 4);
		auto const desc = GPUBufferDescriptor::Create(static_cast<uint32_t>(job.expected.size()), 4);
		auto output = backend.CreateGPUBuffer(desc,
			EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
		Require(bool(output), "allocate output");
		job.output = BufferHandle(output);
	}
	auto sample = [&](std::string phase) {
		if (detail) gpu_memory_test::Sample(backend, phase);
	};
	sample("baseline");
	Gate gate{backend, gateAction};
	GPUCompletionSet blocked;
	for (uint32_t i = 0; i < plan.size(); ++i)
	{
		auto const s = plan[i];
		auto const prefix = std::to_string(i) + ".";
		auto graph = backend.CreateRecordingGraph();
		Record(ctx, *graph, jobs[i], i, gated && i == 0);
		if (injected) setBudget(UINT_MAX, s.usage, s.budget, true);
		if (gated && i == 0) { gate.armed = gateAction(&backend, 3); Require(gate.armed, "arm Compute"); }
		auto const start = graph_probe::Now();
		auto result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
		auto const ns = graph_probe::Now() - start;
		Require(result.status == GraphStatus::Success && result.deferred && !result.points.Empty()
			&& result.submissions && result.submittedMask == result.signaledMask, "submit with actual completion points");
		graph.reset();
		sample(prefix + "submitted");
		auto points = result.points;
		if (gated && !i)
		{
			blocked = points;
			points = {};
			points.owner = blocked.owner;
			points.generation = blocked.generation;
			points.Add({EGPUQueueType::eDirect, blocked.Value(EGPUQueueType::eDirect)});
			Require(!points.Empty() && blocked.Value(EGPUQueueType::eCompute), "gate independent queues");
		}
		auto const wait = graph_probe::Now();
		Require(WaitGraphPoints(backend, points, 10'000'000'000ull) == GPUWaitStatus::Complete, "queue did not finish");
		auto const waitNs = graph_probe::Now() - wait;
		sample(prefix + "observed");
		sample(prefix + "again");
		std::cout << "[cache] step=" << i << " kind=" << s.kind << " words=" << jobs[i].expected.size()
			<< " chunk=" << jobs[i].chunk << " count=" << jobs[i].count << " usage=" << s.usage << " budget=" << s.budget
			<< " owner=" << result.points.owner << " gen=" << result.points.generation
			<< " direct=" << result.points.Value(EGPUQueueType::eDirect) << " compute=" << result.points.Value(EGPUQueueType::eCompute)
			<< " submits=" << result.submissions << " submitNs=" << ns << " waitNs=" << waitNs << std::endl;
		if (gated && i <= 2)
		{
			Require(WaitGraphPoints(backend, blocked, 0) == GPUWaitStatus::Pending, "gated graph unexpectedly completed");
			std::cout << "[cache] pending=" << i << std::endl;
			if (i == 2)
			{
				gate.opened = gateAction(&backend, 1);
				Require(gate.opened && WaitGraphPoints(backend, blocked, 10'000'000'000ull) == GPUWaitStatus::Complete, "release gated graph");
			}
		}
	}
	if (injected) setBudget(0, 0, 0, false);
	// Readback requires graphics ownership on Vulkan. Both backends execute
	// the same real Direct read after the gated observation window.
	if (gated)
	{
		auto const n = static_cast<uint32_t>(jobs[0].expected.size());
		auto mirror = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(n, 4),
			EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
		Require(bool(mirror), "mirror allocation");
		Job mirrored;
		mirrored.chunk = jobs[0].chunk;
		mirrored.expected = jobs[0].expected;
		mirrored.output = BufferHandle(mirror);
		auto copy = backend.CreateRecordingGraph();
		auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
		Require(bool(params), "mirror parameter block");
		params->SetBuffer(CANAME("inputValues"), jobs[0].output).SetBuffer(CANAME("outputValues"), mirrored.output)
			.SetValue(CANAME("increment"), 0u);
		auto batch = ComputeBatch::New(false);
		batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncAliasKernel", n / 64, 1, 1,
			{{CANAME("syncParams"), params}});
		copy->Comp(batch);
		auto result = ExecuteGraphDeferred(backend, scheduler.get(), copy);
		Require(result.status == GraphStatus::Success && result.points.Value(EGPUQueueType::eDirect)
			&& result.submissions && result.submittedMask == result.signaledMask
			&& WaitGraphPoints(backend, result.points, 10'000'000'000ull) == GPUWaitStatus::Complete,
			"return output to Direct for readback");
		std::vector<uint32_t> actual(n);
		auto token = backend.Readback(mirrored.output, {reinterpret_cast<uint8_t*>(actual.data()), actual.size() * 4});
		Require(bool(token), "mirror token");
		token->Wait();
		Require(token->IsReady() && actual == mirrored.expected, "mirror contents");
		std::cout << "[cache] mirror=1 words=" << n << " digest=" << Digest(actual)
			<< " direct=" << result.points.Value(EGPUQueueType::eDirect)
			<< " compute=" << result.points.Value(EGPUQueueType::eCompute) << std::endl;
	}
	for (uint32_t i = 0; i < jobs.size(); ++i) Verify(ctx, jobs[i], i);
}
