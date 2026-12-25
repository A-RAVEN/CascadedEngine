	void TestPersistentBuffers(TestContext& ctx)
	{
		constexpr uint32_t recordCount = 1000;
		constexpr uint32_t wordsPerRecord = 20;
		using Record = std::array<uint32_t, wordsPerRecord>;
		constexpr uint64_t stride = sizeof(Record);
		static_assert(stride == 80);
		constexpr auto usage = EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst;
		constexpr uint64_t timeoutNs = 10'000'000'000ull;
		constexpr uint64_t hashSeed = 14695981039346656037ull;
		auto const hashValue = [](uint64_t hash, uint32_t value) { return (hash ^ value) * 1099511628211ull; };
		auto const require = [](bool pass, std::string const& message) {
			if (!pass) throw std::runtime_error("TestPersistentBuffers: " + message);
		};
		auto const env = [](char const* name) -> std::string_view {
			auto const* value = std::getenv(name);
			return value ? value : "";
		};
		auto const layout = env("CASCADED_PERSISTENT_LAYOUT");
		auto const mode = env("CASCADED_PERSISTENT_MODE");
		require(layout == "separate" || layout == "packed", "expected separate or packed layout");
		require(mode == "detail" || mode == "time" || mode == "verify", "expected detail, time or verify mode");
		bool const packed = layout == "packed";
		bool const verify = mode == "verify";
		bool const detail = mode == "detail";
		require((env("CASCADED_GPU_MEMORY_STATS") == "1") == detail
			&& (!env("CASCADED_GPU_MEMORY_REPORT").empty()) == detail,
			"only detail mode requires enabled memory statistics and a report path");
		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto const log = [&](std::string const& phase) -> std::ostream& {
			return std::cout << "[persistent] v=1 layout=" << layout << " mode=" << mode << " phase=" << phase;
		};
		auto const sample = [&](std::string const& phase) {
			if (detail) gpu_memory_test::Sample(backend, "persistent." + phase);
		};
		auto const submit = [&](castl::shared_ptr<GPUGraph> const& graph, int64_t& submitNs) {
			auto const started = graph_probe::Now();
			auto const result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			submitNs = graph_probe::Now() - started;
			return result;
		};
		auto const submissionFields = [](std::ostream& out, GraphSubmissionResult const& result) -> std::ostream& {
			auto const& points = result.points;
			return out << " status=" << int(result.status) << " error=" << int(result.error)
				<< " submissions=" << result.submissions << " deferred=" << result.deferred
				<< " points=" << (int(points.values[0] != 0) + int(points.values[1] != 0) + int(points.values[2] != 0))
				<< " owner=" << points.owner << " generation=" << points.generation
				<< " direct=" << points.Value(EGPUQueueType::eDirect) << " compute=" << points.Value(EGPUQueueType::eCompute)
				<< " copy=" << points.Value(EGPUQueueType::eCopy) << " presents=" << result.presentAttempts;
		};
		auto const checkSubmission = [&](GraphSubmissionResult const& result, std::string const& phase) {
			require(result.status == GraphStatus::Success && result.error == GraphError::None && result.deferred
				&& result.submissions && result.submittedMask == result.signaledMask && !result.presentAttempts
				&& result.points.Value(EGPUQueueType::eDirect) != 0, phase + " did not return a direct completion point");
		};
		auto const wait = [&](GraphSubmissionResult const& result, int64_t& waitNs) {
			auto const started = graph_probe::Now();
			auto const status = WaitGraphPoints(backend, result.points, timeoutNs);
			waitNs = graph_probe::Now() - started;
			return status;
		};

		using Inspect = uint64_t (*)(CRenderBackend*, GPUBuffer const*, unsigned);
		auto inspect = ctx.backendName == "d3d12" ? reinterpret_cast<Inspect>(
			GetProcAddress(GetModuleHandleA("D3D12RenderBackend.dll"), "TestPersistentBufferInfo")) : nullptr;
		auto const initialBarriers = inspect ? inspect(&backend, nullptr, 4) : 0;
		auto const initialWaits = inspect ? inspect(&backend, nullptr, 5) : 0;
		auto& baseline = log("baseline");
		if (inspect) baseline << " pool_enabled=" << inspect(&backend, nullptr, 0)
			<< " tight_alignment=" << inspect(&backend, nullptr, 1);
		baseline << '\n';
		sample("baseline");
		uint32_t sentinel = 0xF0000000;
		for (uint32_t round = 0; round < 3; ++round)
		{
			auto const prefix = "r" + std::to_string(round) + ".";
			std::array<castl::shared_ptr<GPUBuffer>, recordCount> buffers;
			std::array<Record, recordCount> expected{};
			std::array<bool, recordCount> active{};
			auto const desc = GPUBufferDescriptor::Create(packed ? recordCount : 1, stride);
			auto const objectCount = [&] { return std::count_if(buffers.begin(), buffers.end(), [](auto const& b) { return bool(b); }); };
			auto const activeCount = [&] { return std::count(active.begin(), active.end(), true); };
			auto const state = [&](std::string const& phase) -> std::ostream& {
				return log(phase) << " active=" << activeCount() << " objects=" << objectCount();
			};
			auto const handle = [&](uint32_t i) { return BufferHandle(buffers[packed ? 0 : i]); };
			auto const create = [&](std::string const& phase, bool refill) {
				int64_t createNs = 0;
				uint32_t created = 0;
				for (uint32_t i = 0; i < (packed ? 1 : recordCount); i += refill ? 2 : 1)
				{
					if (buffers[i]) continue;
					auto const started = graph_probe::Now();
					auto buffer = backend.CreateGPUBuffer(desc, usage);
					createNs += graph_probe::Now() - started;
					require(buffer && buffer->GetDescriptor() == desc && ResourceOwnership(*buffer).Usage() == usage,
						phase + " buffer descriptor or usage mismatch");
					buffers[i] = std::move(buffer);
					++created;
				}
				std::set<GPUBuffer const*> identities;
				for (auto const& buffer : buffers)
					if (buffer) require(identities.insert(buffer.get()).second, phase + " duplicate buffer object");
				for (uint32_t i = 0; i < recordCount; i += refill ? 2 : 1) active[i] = true;
				auto const& witness = *buffers[0];
				auto& out = state(phase) << " created=" << created << " stride=" << witness.GetDescriptor().stride
					<< " elements=" << witness.GetDescriptor().count
					<< " usage=" << static_cast<EBufferUsageFlags::MaskType>(ResourceOwnership(witness).Usage());
				if (created) out << " create_ns=" << createNs;
				if (inspect)
				{
					std::set<uint64_t> pages;
					uint32_t pooled = 0;
					for (uint32_t i = 0; created && i < (packed ? 1 : recordCount); i += refill ? 2 : 1)
					{
						pages.insert(inspect(&backend, buffers[i].get(), 2));
						pooled += uint32_t(inspect(&backend, buffers[i].get(), 3));
					}
					out << " pooled_created=" << pooled << " physical_created=" << pages.size();
				}
				out << '\n';
				sample(phase);
			};
			auto const release = [&](bool all) {
				for (uint32_t i = 0; i < recordCount; i += all ? 1 : 2)
				{
					if (all || !packed) buffers[i].reset();
					active[i] = false;
				}
				auto const phase = prefix + (all ? "all.released" : "half.released");
				state(phase) << '\n';
				sample(phase);
			};
			auto const checkContents = [&](char const* stage) {
				if (!verify) return;
				auto const phase = prefix + stage + ".verified";
				std::vector<uint32_t> initial(recordCount * wordsPerRecord, ++sentinel);
				auto output = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(initial.size(), sizeof(uint32_t)),
					EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataDst | EBufferUsage::eDataSrc);
				require(bool(output), phase + " failed to allocate verification output");
				BufferHandle const outputHandle(output);
				auto graph = castl::make_shared<GPUGraph>();
				graph->ScheduleData(outputHandle, initial);
				auto batch = ComputeBatch::New(false);
				auto const dispatch = [&](uint32_t source, uint32_t destination, uint32_t step, uint32_t count) {
					auto params = backend.CreateShaderStruct(CANAME("PersistentVerifyParams"));
					require(bool(params), phase + " missing verification shader parameters");
					params->SetBuffer(CANAME("records"), handle(destination));
					params->SetBuffer(CANAME("outputWords"), outputHandle);
					params->SetValue(CANAME("sourceBase"), source);
					params->SetValue(CANAME("destinationBase"), destination);
					params->SetValue(CANAME("step"), step);
					params->SetValue(CANAME("recordCount"), count);
					ShaderStructDic blocks;
					blocks[CANAME("verifyParams")] = params;
					batch.Dispatch({CAPATH("Shaders/Test/TestPersistentBuffers")}, "verifyPersistentRecords",
						(count + 31) / 32, 1, 1, blocks);
				};
				if (packed)
				{
					uint32_t const start = active[0] ? 0 : 1;
					dispatch(start, start, start + 1, static_cast<uint32_t>(activeCount()));
				}
				else
					for (uint32_t i = 0; i < recordCount; ++i)
						if (active[i]) dispatch(0, i, 1, 1);
				graph->Comp(batch);
				int64_t submitNs{}, waitNs{};
				auto const result = submit(graph, submitNs);
				checkSubmission(result, phase);
				graph.reset();
				auto const waitStatus = wait(result, waitNs);
				require(waitStatus == GPUWaitStatus::Complete, phase + " verification graph completion failed");
				std::vector<uint32_t> actual(initial.size(), ~sentinel);
				std::span<uint8_t> bytes(reinterpret_cast<uint8_t*>(actual.data()), actual.size() * sizeof(uint32_t));
				auto const readbackStarted = graph_probe::Now();
				auto token = backend.Readback(outputHandle, bytes);
				require(bool(token), phase + " readback rejected");
				token->Wait();
				auto const readbackNs = graph_probe::Now() - readbackStarted;
				require(token->IsReady(), phase + " readback failed");
				uint64_t valueHash = hashSeed;
				uint32_t words = 0, inactiveWords = 0;
				for (uint32_t i = 0; i < recordCount; ++i)
					for (uint32_t j = 0; j < wordsPerRecord; ++j)
					{
						auto const value = actual[i * wordsPerRecord + j];
						if (value != (active[i] ? expected[i][j] : sentinel))
							throw std::runtime_error(phase + " mismatch at record " + std::to_string(i) + " word " + std::to_string(j));
						if (!active[i]) { ++inactiveWords; continue; }
						valueHash = hashValue(valueHash, value);
						++words;
					}
				submissionFields(state(phase), result) << " words=" << words << " value_hash=" << valueHash
					<< " sentinel=" << sentinel << " submit_ns=" << submitNs << " wait_ns=" << waitNs
					<< " wait_status=" << int(waitStatus) << " readback_ns=" << readbackNs
					<< " inactive_words=" << inactiveWords << '\n';
			};
			auto const upload = [&](char const* stage, uint32_t version, uint32_t start, uint32_t count, uint32_t step) {
				auto const phase = prefix + stage;
				for (uint32_t n = 0; n < count; ++n)
				{
					uint32_t const i = start + n * step;
					for (uint32_t j = 0; j < wordsPerRecord; ++j)
						expected[i][j] = (round + 1) * 10'000'000 + version * 100'000 + i * 32 + j;
				}
				auto graph = castl::make_shared<GPUGraph>();
				uint32_t requests = 0;
				uint64_t updateHash = hashSeed;
				int64_t uploadNs = 0;
				for (uint32_t n = 0; n < count; ++n)
				{
					uint32_t const i = start + n * step;
					auto const started = graph_probe::Now();
					graph->ScheduleData(handle(i), expected[i].data(), stride, packed ? i * stride : 0, false);
					uploadNs += graph_probe::Now() - started;
					++requests;
					updateHash = hashValue(updateHash, i);
				}
				int64_t submitNs{}, waitNs{};
				auto const result = submit(graph, submitNs);
				submissionFields(state(phase + ".submitted"), result) << " requests=" << requests << " bytes=" << requests * stride
					<< " update_hash=" << updateHash << " upload_ns=" << uploadNs << " submit_ns=" << submitNs << '\n';
				checkSubmission(result, phase);
				sample(phase + ".submitted");
				graph.reset();
				if (!verify && version >= 4) release(version == 5);
				auto const waitStatus = wait(result, waitNs);
				submissionFields(state(phase + ".completed"), result)
					<< " wait_status=" << int(waitStatus) << " wait_ns=" << waitNs << '\n';
				require(waitStatus == GPUWaitStatus::Complete, phase + " GPU completion failed");
				sample(phase + ".completed");
				checkContents(stage);
				if (verify && version >= 4) release(version == 5);
			};

			create(prefix + "held", false);
			upload("initial", 1, 0, recordCount, 1);
			state(prefix + "static") << " requests=0 bytes=0\n";
			sample(prefix + "static");
			checkContents("static");
			upload("single", 2, 417, 1, 1);
			upload("subset", 3, 3, 100, 10);
			upload("full", 4, 0, recordCount, 1);
			checkContents("half");
			create(prefix + "refill.held", true);
			upload("refill", 5, 0, recordCount / 2, 2);
		}
		auto const drainStarted = graph_probe::Now();
		backend.WaitIdle();
		auto& drained = log("drained") << " active=0 objects=0 wait_ns=" << graph_probe::Now() - drainStarted;
		if (inspect) drained << " sync_barriers=" << inspect(&backend, nullptr, 4) - initialBarriers
			<< " sync_waits=" << inspect(&backend, nullptr, 5) - initialWaits;
		drained << std::endl;
		sample("drained");
	}
