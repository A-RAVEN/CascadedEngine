	void TestSyncQueues(TestContext& ctx)
	{
		using graph_dependency::Event;
		using graph_dependency::Kind;
		constexpr auto direct = EGPUQueueType::eDirect;
		constexpr auto compute = EGPUQueueType::eCompute;
		constexpr uint64_t deadline = 10'000'000'000ull;
		auto const require = DeferredGraphTest::Require;
		auto& backend = *ctx.pGPUBackend;
		bool const vulkan = ctx.backendName == "vulkan";
		bool const ordinary = EnvTextA("CASCADED_GS_ORDINARY") == "1";
		auto const mode = EnvTextA("CASCADED_GS_CASE");
		require(mode == "readerDirect" || mode == "readerCompute" || mode == "prefix" ||
			mode == "splitPrefix" || mode == "sequence", "unknown queue case");
		auto module = GetModuleHandleA(vulkan ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
		using GateAction = bool (*)(CRenderBackend*, int) noexcept;
		using SetBatchMode = void (*)(bool);
		auto gateAction = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
		auto lastResult = reinterpret_cast<void (*)(GraphSubmissionResult*) noexcept>(
			GetProcAddress(module, "TestOrdinaryGraphResult"));
		auto traceInstall = reinterpret_cast<graph_dependency::Install>(GetProcAddress(module, "InstallGraphDependencyProbe"));
		auto probeInstall = reinterpret_cast<graph_probe::Install>(GetProcAddress(module, "InstallGraphSubmissionProbe"));
		require(traceInstall && probeInstall && gateAction && (!ordinary || lastResult), "missing queue test exports");
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto make = [] { return castl::make_shared<GPUGraph>(); };
		using Words = std::array<uint32_t, 4>;
		auto allocate = [&](char const* name) {
			auto buffer = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, sizeof(uint32_t)),
				EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
			require(bool(buffer), std::string("missing queue test buffer ") + name);
			std::cout << "[gs-queue] buffer=" << name << " wrapper=" << buffer.get() << '\n';
			return BufferHandle(buffer);
		};
		auto record = [&](GPUGraph& graph, EGPUQueueType queue, BufferHandle const& input,
			BufferHandle const& output, uint32_t increment, bool accumulate = false) {
			auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			require(bool(params), "missing GraphSyncParams");
			params->SetBuffer(CANAME("inputValues"), input);
			params->SetBuffer(CANAME("outputValues"), output);
			params->SetValue(CANAME("increment"), increment);
			ShaderStructDic blocks;
			blocks[CANAME("syncParams")] = params;
			auto batch = ComputeBatch::New(queue == compute);
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphSync") },
				accumulate ? "syncAccumulate" : "syncKernel", 4, 1, 1, blocks);
			graph.Comp(batch);
		};
		struct Trace
		{
			GraphSubmissionResult result;
			std::array<Event, 128> events{};
			size_t count = 0;
			bool overflow = false;
			uint32_t contextWaits = 0;
			uint32_t batchWaits = 0;
			uint32_t drains = 0;
		};
		static thread_local Trace* active = nullptr;
		unsigned graphIndex = 0;
		auto submit = [&](castl::shared_ptr<GPUGraph> const& graph, char const* phase) {
			Trace trace;
			struct Reset
			{
				graph_dependency::Install traceInstall;
				graph_probe::Install probeInstall;
				~Reset() { probeInstall(nullptr); traceInstall(nullptr); active = nullptr; }
			} reset{traceInstall, probeInstall};
			active = &trace;
			traceInstall([](Event const& event) noexcept {
				if (!active) return;
				if (active->count == active->events.size()) active->overflow = true;
				else active->events[active->count++] = event;
			});
			probeInstall([](char const* stage, int64_t, int64_t, void const*) noexcept {
				if (!active || !stage) return;
				auto const name = std::string_view(stage);
				if (name == "contextWait") ++active->contextWaits;
				if (name == "batchWait") ++active->batchWaits;
				if (name == "drainWait" || name == "idleWait") ++active->drains;
			});
			auto index = ++graphIndex;
			std::cout << "[gs-queue] begin=" << phase << " index=" << index << " case=" << mode
				<< " ordinary=" << ordinary << std::endl;
			if (ordinary)
			{
				backend.ExecuteGraph(scheduler.get(), graph);
				lastResult(&trace.result);
			}
			else trace.result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			auto const& result = trace.result;
			std::cout << "[gs-queue] result=" << phase << " index=" << index
				<< " status=" << int(result.status) << " error=" << int(result.error)
				<< " submissions=" << result.submissions << " deferred=" << result.deferred
				<< " direct=" << result.points.Value(direct) << " compute=" << result.points.Value(compute)
				<< " contextWait=" << trace.contextWaits << " batchWait=" << trace.batchWaits << '\n';
			for (size_t i = 0; i < trace.count; ++i)
			{
				auto const& event = trace.events[i];
				std::cout << "[gs-queue] event=" << int(event.kind) << " phase=" << phase << " order=" << i
					<< " resource=" << event.resource << " queue=" << int(event.queue)
					<< " producer=" << int(event.producer) << " value=" << event.value << '\n';
			}
			require(!trace.drains && !trace.overflow && result.status == GraphStatus::Success && result.submissions && !result.presentAttempts,
				std::string(phase) + ": graph failed or trace overflowed");
			return trace;
		};
		auto dispatch = [&](char const* phase, EGPUQueueType queue, BufferHandle const& input,
			BufferHandle const& output, uint32_t increment, bool accumulate = false) {
			auto graph = make();
			record(*graph, queue, input, output, increment, accumulate);
			return submit(graph, phase);
		};
		auto query = [&](char const* label, GPUCompletionSet const& points, uint64_t timeout) {
			require(!points.Empty(), std::string(label) + ": missing actual completion point");
			auto status = WaitGraphPoints(backend, points, timeout);
			std::cout << "[gs-queue] query=" << label << " status=" << int(status)
				<< " direct=" << points.Value(direct) << " compute=" << points.Value(compute) << std::endl;
			return status;
		};
		auto complete = [&](char const* label, Trace const& trace) {
			if (trace.result.deferred)
				require(query(label, trace.result.points, deadline) == GPUWaitStatus::Complete,
					std::string(label) + ": graph failed to complete");
			else require(trace.result.IsComplete(), std::string(label) + ": fallback graph incomplete");
		};
		auto checkRead = [&](char const* label, BufferHandle const& buffer, Words expected) {
			Words actual{};
			auto token = backend.Readback(buffer,
				std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)));
			require(bool(token), std::string(label) + ": readback rejected");
			token->Wait();
			std::cout << "[gs-queue] readback=" << label;
			for (auto value : actual) std::cout << ' ' << value;
			std::cout << std::endl;
			require(actual == expected, std::string(label) + ": readback mismatch");
		};
		auto expectAsync = [&](Trace const& trace, char const* phase) {
			require(trace.result.deferred && !trace.contextWaits && !trace.batchWaits,
				std::string(phase) + ": work did not submit asynchronously without CPU drains");
		};
		struct Gate
		{
			CRenderBackend& backend;
			GateAction action;
			std::atomic<bool> releaseRequested{false};
			bool timedOut = false;
			bool released = false;
			bool armed = false;
			std::thread watchdog;

			void Arm(EGPUQueueType queue)
			{
				armed = action(&backend, queue == EGPUQueueType::eCompute ? 3 : 0);
				DeferredGraphTest::Require(armed, "could not arm native gate");
				auto const limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
				watchdog = std::thread([this, limit] {
					while (!releaseRequested.load() && std::chrono::steady_clock::now() < limit)
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					timedOut = std::chrono::steady_clock::now() >= limit;
					released = action(&backend, 1);
				});
			}
			void Open()
			{
				releaseRequested.store(true);
				if (watchdog.joinable()) watchdog.join();
				std::cout << "[gs-queue] gate released=" << released << " deadline=" << timedOut << std::endl;
				DeferredGraphTest::Require(released && !timedOut, "gate was not released before its independent deadline");
			}
			~Gate()
			{
				if (!armed) return;
				releaseRequested.store(true);
				if (watchdog.joinable()) watchdog.join();
				if (!released) released = action(&backend, 1);
				try
				{
					if (released)
					{
						backend.WaitIdle();
						std::cout << "[gs-queue] gate destroyed=" << action(&backend, 2) << std::endl;
					}
				}
				catch (...) {}
			}
		};
		auto waitCovers = [](Trace const& trace, EGPUQueueType consumer, EGPUQueueType producer, uint64_t point) {
			auto end = trace.events.begin() + trace.count;
			return point && std::any_of(trace.events.begin(), end, [&](Event const& event) {
				return event.kind == Kind::Wait && event.queue == consumer && event.producer == producer && event.value >= point;
			});
		};
		auto seed = allocate("seed");
		auto x = allocate("X");
		auto y = allocate("Y");
		auto z = allocate("Z");
		auto scratch = allocate("scratch");
		auto fresh = allocate("fresh");
		Words const initial{3, 5, 7, 11};
		auto upload = make();
		upload->ScheduleData(seed, initial.data(), sizeof(initial));
		complete("seed upload", submit(upload, "seed upload"));

		if (mode == "sequence")
		{
			auto const updateQueue = vulkan && EnvTextA("CASCADED_GS_SAME_FAMILY") == "1" ? compute : direct;
			auto a = dispatch("sequence initial UAV write", direct, seed, x, 10);
			auto b = dispatch("sequence next graph UAV update", updateQueue, seed, x, 100, true);
			auto graph = make();
			record(*graph, direct, x, y, 1000);
			record(*graph, updateQueue, seed, x, 10, true);
			auto c = submit(graph, "sequence same graph read then update");
			if (a.result.deferred)
			{
				expectAsync(a, "sequence A");
				expectAsync(b, "sequence B");
				if (vulkan)
					require(c.result.deferred && !c.batchWaits && c.contextWaits <= 1, "sequence C: unexpected drain");
				else expectAsync(c, "sequence C");
				require(a.result.points.Value(direct) < b.result.points.Value(direct) &&
					b.result.points.Value(direct) < c.result.points.Value(direct), "sequence missing ordered Direct points");
			}
			uint32_t const replacement = 0x91a2b3c4;
			auto patch = make();
			patch->ScheduleData(x, &replacement, sizeof(replacement), sizeof(uint32_t));
			complete("sequence upload", submit(patch, "sequence partial upload"));
			checkRead("sequence before overwrite", y, {1113, 1115, 1117, 1121});
			checkRead("sequence after upload", x, {123, replacement, 127, 131});
			return;
		}

		// A complete isolated compute submission identifies the actual queue before a gate is installed.
		auto mapping = dispatch("compute mapping", compute, seed, scratch, 0);
		complete("compute mapping", mapping);
		if (!mapping.result.deferred || !mapping.result.points.Value(compute))
		{
			require(!mapping.result.deferred || mapping.result.points.Value(direct), "unknown Compute mapping");
			require(!waitCovers(mapping, direct, direct, 1), "aliased queue waited on itself");
			std::cout << "[gs-queue] coverage=" << (mapping.result.deferred ? "single actual queue" : "synchronous fallback")
				<< " case=" << mode << std::endl;
			checkRead("compute mapping", scratch, initial);
			return;
		}

		if (mode == "readerDirect" || mode == "readerCompute")
		{
			auto const bQueue = mode == "readerDirect" ? direct : compute;
			auto const cQueue = bQueue == direct ? compute : direct;
			complete("prepare overwrite source", dispatch("prepare overwrite source", cQueue, seed, fresh, 10));
			complete("A", dispatch("A writes X version 1", bQueue, seed, x, 10));
			Trace c;
			if (vulkan)
			{
				c = dispatch("C reads version 1 before exclusive ownership transition", cQueue, x, z, 200);
				complete("C", c);
			}
			complete("prepare B SRV", dispatch("prepare B SRV", bQueue, x, scratch, 0));
			Gate gate{backend, gateAction};
			gate.Arm(bQueue);
			auto b = dispatch("B reads version 1 behind gate", bQueue, x, y, 100);
			expectAsync(b, "B");
			require(b.result.points.Value(bQueue) &&
				query("B gated", b.result.points, 0) == GPUWaitStatus::Pending, "gated B point not pending");
			if (!vulkan)
			{
				c = dispatch("C independently reads version 1", cQueue, x, z, 200);
				expectAsync(c, "C");
				require(c.result.points.Value(cQueue) && !c.result.points.Value(bQueue) &&
					query("C independent", c.result.points, 2'000'000'000ull) == GPUWaitStatus::Complete,
					"C did not complete independently of B");
			}
			auto d = dispatch("D overwrites X version 2", cQueue, fresh, x, 10);
			expectAsync(d, "D");
			require(c.result.points.Value(cQueue) && d.result.points.Value(cQueue) > c.result.points.Value(cQueue),
				"D does not follow C on their actual queue timeline");
			auto dPoint = d.result.points;
			dPoint.values[GPUCompletionSet::Index(bQueue)] = 0;
			require(query("D actual overwrite queue", dPoint, 0) == GPUWaitStatus::Pending &&
				waitCovers(d, cQueue, bQueue, b.result.points.Value(bQueue)),
				"D overwrite does not cover pending B");
			gate.Open();
			auto e = dispatch("E reads X version 2", cQueue, x, scratch, 300);
			complete("E", e);
			// Readback needs graphics ownership. Transfer only after the entire measured chain.
			if (vulkan)
			{
				auto confirm = [&](BufferHandle const& buffer, Words expected) {
					auto mirror = allocate("mirror");
					complete("return-direct", dispatch("return-direct", direct, buffer, mirror, 0));
					checkRead("return-direct", mirror, expected);
				};
				if (bQueue == compute) confirm(y, {113, 115, 117, 121});
				else
				{
					confirm(z, {213, 215, 217, 221});
					confirm(scratch, {323, 325, 327, 331});
				}
			}
			checkRead("B old witness", y, {113, 115, 117, 121});
			checkRead("C old witness", z, {213, 215, 217, 221});
			checkRead("E new witness", scratch, {323, 325, 327, 331});
			return;
		}

		require(mode != "splitPrefix" || vulkan, "splitPrefix uses Vulkan submission control");
		auto split = reinterpret_cast<SetBatchMode>(GetProcAddress(module, "SetBatchSubmissionControl"));
		struct ResetBatch
		{
			SetBatchMode set;
			~ResetBatch() { if (set) set(false); }
		} resetBatch{mode == "splitPrefix" ? split : nullptr};
		require(mode != "splitPrefix" || split, "missing Vulkan batch control");
		// The independent Direct input must have finished its ownership transition before the gate.
		complete("initialize prefix input", dispatch("initialize prefix input", direct, seed, fresh, 400));
		complete("prepare Compute seed", dispatch("prepare Compute seed", compute, seed, scratch, 0));
		if (!vulkan)
		{
			complete("seed X", dispatch("seed X", compute, seed, x, 10));
			complete("prepare X SRV", dispatch("prepare X SRV", compute, x, scratch, 0));
		}
		Gate gate{backend, gateAction};
		gate.Arm(compute);
		auto producer = vulkan ? dispatch("gated producer X", compute, seed, x, 10)
			: dispatch("gated compatible reader X", compute, x, scratch, 500);
		expectAsync(producer, "gated producer/reader");
		require(query("producer/reader gated", producer.result.points, 0) == GPUWaitStatus::Pending,
			"producer/reader point not pending");
		auto consumer = make();
		record(*consumer, direct, fresh, z, 1000);
		record(*consumer, direct, x, z, 2000);
		if (!vulkan) record(*consumer, direct, fresh, x, 3000);
		if (resetBatch.set) resetBatch.set(true);
		auto result = submit(consumer, "independent prefix then X conflict");
		expectAsync(result, "prefix consumer");
		auto const blocker = producer.result.points.Value(compute);
		size_t independent = 0;
		bool reachedWait = false;
		uint64_t firstPoint = 0;
		for (size_t i = 0; i < result.count; ++i)
		{
			auto const& event = result.events[i];
			if (event.queue != direct) continue;
			if (event.kind == Kind::Wait && event.producer == compute && event.value >= blocker)
				reachedWait = true;
			if (!reachedWait && event.kind == Kind::Signal)
			{
				++independent;
				if (!firstPoint) firstPoint = event.value;
			}
		}
		require(reachedWait, "consumer missing wait on gated X point");
		if (mode == "splitPrefix") require(independent, "forced split had no independent Direct submission before X wait");
		if (independent)
		{
			auto point = result.result.points;
			for (auto& value : point.values) value = 0;
			point.Add({direct, firstPoint});
			require(query("independent prefix", point, 2'000'000'000ull) == GPUWaitStatus::Complete,
				"independent prefix did not complete before the gate opened");
		}
		std::cout << "[gs-queue] prefix independentSignals=" << independent << " requiredWait=" << reachedWait << std::endl;
		gate.Open();
		complete("prefix consumer", result);
		auto after = dispatch("completed production point", direct, z, y, 10);
		expectAsync(after, "completed production point");
		complete("completed production point", after);
		checkRead("prefix X consumer", z, {2013, 2015, 2017, 2021});
		checkRead("completed production witness", y, {2023, 2025, 2027, 2031});
		if (!vulkan)
		{
			checkRead("gated compatible old witness", scratch, {513, 515, 517, 521});
			checkRead("prefix overwrite", x, {3403, 3405, 3407, 3411});
		}
	}
