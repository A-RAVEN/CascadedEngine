	void TestSyncAlias(TestContext& ctx)
	{
		constexpr auto direct = EGPUQueueType::eDirect;
		constexpr auto compute = EGPUQueueType::eCompute;
		constexpr uint32_t wordsPerUnit = 65536 / sizeof(uint32_t);
		constexpr uint32_t groupSize = 64;
		constexpr uint64_t timeout = 10'000'000'000ull;
		auto const require = DeferredGraphTest::Require;
		auto const shape = EnvTextA("CASCADED_GS_SHAPE");
		auto const layout = EnvTextA("CASCADED_GS_LAYOUT");
		require(layout == "natural" || layout == "directed" || layout == "independent",
			"unknown GS03 layout");

		struct Generation
		{
			uint32_t units;
			uint32_t depth;
			EGPUQueueType queue;
			BufferHandle witness;
			BufferHandle returned;
			std::vector<uint32_t> expected;
		};
		std::vector<Generation> generations;
		if (shape == "join" || shape == "mirror")
			generations = {{2, 0, direct}, {2, 0, compute}, {2, 2, shape == "join" ? direct : compute}};
		else if (shape == "chain")
			generations = {{2, 0, direct}, {2, 2, compute}, {2, 4, direct}, {2, 6, compute}, {2, 8, direct}};
		else if (shape == "split")
			generations = {{4, 0, direct}, {2, 2, direct}, {2, 2, compute}, {2, 4, compute}, {4, 6, direct}};
		else
			require(false, "unknown GS03 shape");

		BufferHandle const temporary[]{
			BufferHandle(CANAME("GS03_A")), BufferHandle(CANAME("GS03_B")), BufferHandle(CANAME("GS03_C")),
			BufferHandle(CANAME("GS03_D")), BufferHandle(CANAME("GS03_E"))
		};
		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto allocate = [&](uint32_t words) {
			auto buffer = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(words, sizeof(uint32_t)),
				EBufferUsage::eDataSrc | EBufferUsage::eDataDst |
				EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
			require(bool(buffer), "GS03 persistent buffer allocation failed");
			return BufferHandle(buffer);
		};
		auto record = [&](GPUGraph& graph, EGPUQueueType queue, BufferHandle const& input,
			BufferHandle const& output, uint32_t words, uint32_t increment) {
			auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			require(bool(params), "missing GraphSyncParams");
			params->SetBuffer(CANAME("inputValues"), input);
			params->SetBuffer(CANAME("outputValues"), output);
			params->SetValue(CANAME("increment"), increment);
			ShaderStructDic blocks;
			blocks[CANAME("syncParams")] = params;
			auto batch = ComputeBatch::New(queue == compute);
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphSync") }, "syncAliasKernel", words / groupSize, 1, 1, blocks);
			graph.Comp(batch);
		};
		auto complete = [&](char const* phase, GraphSubmissionResult const& result) {
			std::cout << "[gs-alias] result=" << phase << " status=" << int(result.status)
				<< " error=" << int(result.error) << " submissions=" << result.submissions
				<< " deferred=" << result.deferred << " direct=" << result.points.Value(direct)
				<< " compute=" << result.points.Value(compute) << std::endl;
			require(result.status == GraphStatus::Success && !result.Failed() && result.submissions &&
				!result.presentAttempts, std::string("GS03 graph failed: ") + phase);
			if (result.deferred)
			{
				require(!result.points.Empty(), "GS03 missing completion points");
				auto const status = WaitGraphPoints(backend, result.points, timeout);
				std::cout << "[gs-alias] completion=" << phase << " status=" << int(status) << std::endl;
				require(status == GPUWaitStatus::Complete, std::string("GS03 graph completion failed: ") + phase);
			}
			else
				require(result.IsComplete(), std::string("GS03 fallback graph incomplete: ") + phase);
		};
		auto const sumWords = [](std::vector<uint32_t> const& words) {
			uint64_t sum = 0;
			for (auto word : words) sum += word;
			return sum;
		};

		auto upload = castl::make_shared<GPUGraph>();
		auto main = castl::make_shared<GPUGraph>();
		auto transfer = castl::make_shared<GPUGraph>();
		uint32_t passCount = 0;
		bool hasTransfer = false;
		for (size_t i = 0; i < generations.size(); ++i)
		{
			auto& generation = generations[i];
			auto const words = generation.units * wordsPerUnit;
			auto const base = uint32_t(i + 1) * 0x01000000u;
			generation.expected.resize(words);
			for (uint32_t word = 0; word < words; ++word)
				generation.expected[word] = base + word;
			generation.expected.front() = 0xA5000000u ^ base;
			generation.expected.back() = 0x5A000000u ^ (base + words - 1);
			auto input = allocate(words);
			upload->ScheduleData(input, generation.expected.data(), words * sizeof(uint32_t));

			auto dispatch = [&](BufferHandle const& output) {
				auto const increment = base / 256 + passCount + 1;
				record(*main, generation.queue, input, output, words, increment);
				for (auto& word : generation.expected) word += increment;
				input = output;
				++passCount;
			};
			for (uint32_t step = 0; step < generation.depth; ++step)
				dispatch(allocate(words));
			main->AllocBuffer(temporary[i], GPUBufferDescriptor::Create(words, sizeof(uint32_t)));
			auto const writePass = passCount;
			dispatch(temporary[i]);
			auto const readPass = passCount;
			generation.witness = allocate(words);
			dispatch(generation.witness);
			std::cout << "[gs-alias] generation=" << char('A' + i) << " index=" << i
				<< " writePass=" << writePass << " readPass=" << readPass
				<< " queue=" << (generation.queue == direct ? "direct" : "compute")
				<< " words=" << words << " expectedFirst=" << generation.expected.front()
				<< " expectedLast=" << generation.expected.back() << " expectedSum=" << sumWords(generation.expected)
				<< std::endl;
		}

		complete("upload", ExecuteGraphDeferred(backend, scheduler.get(), upload));
		std::cout << "[gs-alias] main shape=" << shape << " layout=" << layout << " passes=" << passCount << std::endl;
		auto const result = ExecuteGraphDeferred(backend, scheduler.get(), main);
		complete("main", result);

		for (auto& generation : generations)
		{
			if (generation.queue == compute)
			{
				auto const words = static_cast<uint32_t>(generation.expected.size());
				generation.returned = allocate(words);
				record(*transfer, direct, generation.witness, generation.returned, words, 0);
				hasTransfer = true;
			}
		}
		if (hasTransfer)
			complete("return-direct", ExecuteGraphDeferred(backend, scheduler.get(), transfer));

		size_t totalMismatches = 0;
		auto read = [&](size_t index, char const* source, BufferHandle const& buffer) {
			auto const& expected = generations[index].expected;
			std::vector<uint32_t> actual(expected.size());
			auto token = backend.Readback(buffer, std::span<uint8_t>(
				reinterpret_cast<uint8_t*>(actual.data()), actual.size() * sizeof(uint32_t)));
			require(bool(token), "GS03 readback rejected");
			token->Wait();
			size_t mismatches = 0;
			for (size_t word = 0; word < expected.size(); ++word)
			{
				if (actual[word] == expected[word]) continue;
				if (!mismatches)
					std::cout << "[gs-alias] firstMismatch generation=" << char('A' + index) << " source=" << source
						<< " word=" << word << " expected=" << expected[word] << " actual=" << actual[word] << '\n';
				++mismatches;
			}
			totalMismatches += mismatches;
			std::cout << "[gs-alias] readback generation=" << char('A' + index) << " source=" << source
				<< " words=" << actual.size() << " first=" << actual.front() << " last=" << actual.back()
				<< " sum=" << sumWords(actual) << " mismatches=" << mismatches << std::endl;
		};
		for (size_t i = 0; i < generations.size(); ++i)
		{
			read(i, "witness", generations[i].witness);
			if (generations[i].returned.IsValid()) read(i, "return-direct", generations[i].returned);
		}
		require(totalMismatches == 0, "GS03 readback mismatch");
	}
