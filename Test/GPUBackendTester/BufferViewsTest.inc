namespace buffer_view_test
{
	constexpr uint32_t wordsPerRecord = 20;
	using Record = std::array<uint32_t, wordsPerRecord>;
	static_assert(sizeof(Record) == 80);
	using Buffers = std::vector<castl::shared_ptr<GPUBuffer>>;
	using Probe = bool (*)(CRenderBackend*, unsigned) noexcept;
	using NewBackend = CRenderBackend* (*)(cacore::IModuleManager*, CRenderBackend*) noexcept;

	void Require(bool condition, std::string const& message)
	{
		if (!condition) throw std::runtime_error("TestBufferViews: " + message);
	}

	struct Fixture
	{
		TaskScheduler* scheduler;
		Probe probe;
		std::string_view testCase;
		std::string_view run;

		std::ostream& Log(char const* phase) const
		{
			return std::cout << "[buffer-views] v=1 case=" << testCase << " phase=" << phase << " run=" << run;
		}

		void Inventory(CRenderBackend& backend, std::string const& label) const
		{
			Require(probe(&backend, 1), "inventory failed at " + label);
			Log("inventory") << " label=" << label << std::endl;
		}

		uint64_t Submit(CRenderBackend& backend, castl::shared_ptr<GPUGraph> graph) const
		{
			auto const result = ExecuteGraphDeferred(backend, scheduler, graph);
			auto const direct = result.points.Value(EGPUQueueType::eDirect);
			Require(result.status == GraphStatus::Success && result.error == GraphError::None && result.deferred
				&& result.submissions && result.submittedMask == result.signaledMask && !result.presentAttempts && direct,
				"deferred submission failed, status " + std::to_string(int(result.status)) +
				", error " + std::to_string(int(result.error)));
			graph.reset();
			constexpr uint64_t timeoutNs = 10'000'000'000ull;
			Require(WaitGraphPoints(backend, result.points, timeoutNs) == GPUWaitStatus::Complete,
				"deferred graph point did not complete");
			return direct;
		}

		void Rotate(CRenderBackend& backend, uint32_t round) const
		{
			auto storage = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(1, sizeof(uint32_t)), EBufferUsage::eDataDst);
			Require(bool(storage), "could not allocate transfer-only rotation buffer");
			for (uint32_t step = 1; step <= 4; ++step)
			{
				auto graph = backend.CreateRecordingGraph();
				graph->ScheduleData(BufferHandle(storage), &step, sizeof(step));
				auto const direct = Submit(backend, std::move(graph));
				Log("rotated") << " round=" << round << " step=" << step << " direct=" << direct << std::endl;
			}
		}

		static castl::shared_ptr<GPUBuffer> MakeBuffer(CRenderBackend& backend, GPUBufferDescriptor descriptor,
			EBufferUsageFlags usage, std::string const& name)
		{
			auto buffer = backend.CreateGPUBuffer(descriptor, usage);
			Require(buffer && buffer->GetDescriptor() == descriptor && ResourceOwnership(*buffer).Usage() == usage,
				"unexpected descriptor or usage for " + name);
			buffer->SetName(name.c_str());
			return buffer;
		}

		static castl::shared_ptr<GPUBuffer> MakeInput(CRenderBackend& backend, std::string const& name)
		{
			return MakeBuffer(backend, GPUBufferDescriptor::Create(1, sizeof(Record)),
				EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst, name);
		}

		static castl::shared_ptr<GPUBuffer> MakeOutput(CRenderBackend& backend, uint32_t count, std::string const& name)
		{
			return MakeBuffer(backend, GPUBufferDescriptor::Create(count * wordsPerRecord, sizeof(uint32_t)),
				EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataDst |
				EBufferUsage::eDataSrc, name);
		}

		static uint32_t ExpectedWord(uint32_t round, uint32_t record, uint32_t word)
		{
			return round * 1'000'000 + record * 32 + word;
		}

		void Verify(CRenderBackend& backend, Buffers const& inputs, castl::shared_ptr<GPUBuffer> const& output,
			uint32_t round, uint32_t sequence) const
		{
			auto const count = static_cast<uint32_t>(inputs.size());
			auto const sentinel = 0xF0000000u + (round - 1) * 2 + sequence;
			std::vector<uint32_t> const initial(count * wordsPerRecord, sentinel);
			BufferHandle const outputHandle(output);
			auto graph = backend.CreateRecordingGraph();
			graph->ScheduleData(outputHandle, initial);
			{
				auto batch = ComputeBatch::New(false);
				for (uint32_t i = 0; i < count; ++i)
				{
					BufferHandle const input(inputs[i]);
					if (sequence == 1)
					{
						Record record;
						for (uint32_t j = 0; j < wordsPerRecord; ++j) record[j] = ExpectedWord(round, i, j);
						graph->ScheduleData(input, record);
					}
					auto params = backend.CreateShaderStruct(CANAME("PersistentVerifyParams"));
					Require(bool(params), "could not create PersistentVerifyParams");
					params->SetBuffer(CANAME("records"), input).SetBuffer(CANAME("outputWords"), outputHandle)
						.SetValue(CANAME("sourceBase"), 0u).SetValue(CANAME("destinationBase"), i)
						.SetValue(CANAME("step"), 1u).SetValue(CANAME("recordCount"), 1u);
					batch.Dispatch({CAPATH("Shaders/Test/TestPersistentBuffers")}, "verifyPersistentRecords", 1, 1, 1,
						{{CANAME("verifyParams"), params}});
				}
				graph->Comp(batch);
			}
			auto const direct = Submit(backend, std::move(graph));
			std::vector<uint32_t> actual(initial.size(), ~sentinel);
			auto token = backend.Readback(outputHandle,
				{reinterpret_cast<uint8_t*>(actual.data()), actual.size() * sizeof(uint32_t)});
			Require(bool(token), "could not read back verification output");
			token->Wait();
			Require(token->IsReady(), "verification readback did not complete");
			uint64_t hash = 14695981039346656037ull;
			for (uint32_t i = 0; i < count; ++i)
				for (uint32_t j = 0; j < wordsPerRecord; ++j)
				{
					auto const value = actual[i * wordsPerRecord + j];
					if (value != ExpectedWord(round, i, j))
						throw std::runtime_error("TestBufferViews: wrong value at round " + std::to_string(round)
							+ " graph " + std::to_string(sequence) + " record " + std::to_string(i)
							+ " word " + std::to_string(j) + ", got " + std::to_string(value));
					hash = (hash ^ value) * 1099511628211ull;
				}
			Log("verified") << " round=" << round << " graph=" << sequence << " records=" << count
				<< " words=" << actual.size() << " sentinel=" << sentinel << " value_hash=" << hash
				<< " direct=" << direct << std::endl;
		}

		void Retire(CRenderBackend& backend, Buffers& inputs, castl::shared_ptr<GPUBuffer>& output,
			uint32_t round) const
		{
			std::vector<castl::weak_ptr<GPUBuffer>> witnesses(inputs.begin(), inputs.end());
			castl::weak_ptr<GPUBuffer> outputWitness(output);
			inputs.clear();
			output.reset();
			Rotate(backend, round);
			Require(std::all_of(witnesses.begin(), witnesses.end(), [](auto const& witness) { return witness.expired(); })
				&& outputWitness.expired(), "buffers survived four completed deferred graph rotations");
			Log("expired") << " round=" << round << " inputs=" << witnesses.size() << " output=1" << std::endl;
		}
	};

	void RunCycles(Fixture const& fixture, CRenderBackend& backend)
	{
		constexpr uint32_t count = 1025;
		fixture.Inventory(backend, "baseline");
		for (uint32_t round = 1; round <= 3; ++round)
		{
			auto const prefix = "R" + std::to_string(round);
			auto unused = fixture.MakeInput(backend, prefix + "Unused");
			castl::weak_ptr<GPUBuffer> unusedWitness(unused);
			unused.reset();
			Require(unusedWitness.expired(), "unbound input survived release");
			fixture.Log("unused") << " round=" << round << " expired=1" << std::endl;
			fixture.Inventory(backend, prefix + "Unused");

			Buffers inputs;
			inputs.reserve(count);
			std::set<GPUBuffer const*> identities;
			for (uint32_t i = 0; i < count; ++i)
			{
				auto input = fixture.MakeInput(backend, prefix + "I" + std::to_string(i));
				Require(identities.insert(input.get()).second, "duplicate live input in " + prefix);
				inputs.push_back(std::move(input));
			}
			auto output = fixture.MakeOutput(backend, count, prefix + "O");
			fixture.Verify(backend, inputs, output, round, 1);
			fixture.Inventory(backend, prefix + "First");
			fixture.Verify(backend, inputs, output, round, 2);
			fixture.Inventory(backend, prefix + "Bound");
			fixture.Retire(backend, inputs, output, round);
			fixture.Inventory(backend, prefix + "Retired");
		}
	}

	void RunRebuild(Fixture const& fixture, TestContext& ctx, NewBackend newBackend)
	{
		auto& oldBackend = *ctx.pGPUBackend;
		Buffers oldInputs{fixture.MakeInput(oldBackend, "OldI")};
		auto oldOutput = fixture.MakeOutput(oldBackend, 1, "OldO");
		fixture.Verify(oldBackend, oldInputs, oldOutput, 1, 1);
		fixture.Inventory(oldBackend, "OldBound");
		castl::weak_ptr<GPUBuffer> oldOutputWitness(oldOutput);
		oldOutput.reset();
		fixture.Rotate(oldBackend, 1);
		Require(oldOutputWitness.expired(), "old output survived deferred retirement");
		fixture.Inventory(oldBackend, "OldRetired");

		castl::weak_ptr<GPUBuffer> oldInputWitness(oldInputs.front());
		oldBackend.Release();
		Require(!oldInputWitness.expired(), "old input did not survive backend release");
		fixture.Log("old-released") << " alive=1" << std::endl;

		auto const dispose = [newBackend](CRenderBackend* backend) { newBackend(nullptr, backend); };
		std::unique_ptr<CRenderBackend, decltype(dispose)> fresh(newBackend(ctx.pModuleManager, nullptr), dispose);
		Require(bool(fresh), "could not initialize a fresh backend");
		auto& mounts = dynamic_cast<IShaderLibraryMounts&>(*fresh);
		auto const file = std::filesystem::path(ctx.assetPath) / "D3D12ShaderLibrary.shLib";
		auto const project = mounts.MountShaderLibrary("Project", file, ShaderManifestPath(file));
		Require(bool(project), "fresh backend could not mount the project shader library: " + project.error);

		Buffers newInputs{fixture.MakeInput(*fresh, "NewI")};
		auto newOutput = fixture.MakeOutput(*fresh, 1, "NewO");
		fixture.Verify(*fresh, newInputs, newOutput, 2, 1);
		fixture.Inventory(*fresh, "NewBound");
		oldInputs.clear();
		Require(oldInputWitness.expired(), "old input survived final release");
		fixture.Log("old-expired") << " expired=1" << std::endl;
		fixture.Verify(*fresh, newInputs, newOutput, 2, 2);
		fixture.Inventory(*fresh, "NewRebound");
		fixture.Retire(*fresh, newInputs, newOutput, 2);
		fixture.Inventory(*fresh, "NewRetired");
	}
}

static void TestBufferViews(TestContext& ctx)
{
	using namespace buffer_view_test;
	auto const env = [](char const* name) -> std::string_view {
		auto const* value = std::getenv(name);
		return value ? value : "";
	};
	auto const testCase = env("CASCADED_VIEW_CASE");
	auto const run = env("CASCADED_VIEW_RUN");
	Require(ctx.backendName == "d3d12" && ctx.headlessFrames > 0, "requires a headless D3D12 process");
	Require(testCase == "cycles" || testCase == "rebuild" || testCase == "failure",
		"set CASCADED_VIEW_CASE to cycles, rebuild or failure");
	auto const module = GetModuleHandleA("D3D12RenderBackend.dll");
	Require(module != nullptr, "D3D12 backend is not loaded");
	auto const probe = reinterpret_cast<Probe>(GetProcAddress(module, "TestBufferViews"));
	Require(probe != nullptr, "buffer view probe export is missing");
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	Fixture const fixture{scheduler.get(), probe, testCase, run.empty() ? "local" : run};
	fixture.Log("start") << std::endl;
	if (testCase == "cycles")
		RunCycles(fixture, backend);
	else if (testCase == "rebuild")
	{
		auto const newBackend = reinterpret_cast<NewBackend>(GetProcAddress(module, "TestFreshViewBackend"));
		Require(newBackend != nullptr, "fresh backend probe export is missing");
		RunRebuild(fixture, ctx, newBackend);
	}
	else
	{
		fixture.Inventory(backend, "FailureBaseline");
		Require(probe(&backend, 2), "internal buffer view failure probe did not pass");
		fixture.Log("probe-complete") << std::endl;
		fixture.Inventory(backend, "FailureRetired");
	}
	fixture.Log("pass") << std::endl;
}
