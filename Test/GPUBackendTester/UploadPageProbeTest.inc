#ifdef CA_SHADER_LIFETIME_PROBES
namespace upload_page_probe
{
	constexpr size_t pageBytes = 65536;
	constexpr size_t largeBytes = pageBytes + 1;
	constexpr size_t targetBytes = pageBytes + 512;
	constexpr size_t firstOffset = 13, firstBytes = 37;
	constexpr size_t secondOffset = 189, secondBytes = 53;
	constexpr size_t largeOffset = 383;
	constexpr size_t deferredSlots = 4;
	constexpr auto direct = EGPUQueueType::eDirect;
	constexpr auto compute = EGPUQueueType::eCompute;
	constexpr uint64_t waitNs = 1000000000ull;
	using Graph = castl::shared_ptr<GPUGraph>;
	using GateAction = bool (*)(CRenderBackend*, int) noexcept;
	using UploadFailure = bool (*)(unsigned) noexcept;

	void Require(bool condition, std::string const& message)
	{
		if (!condition) throw std::runtime_error("TestUploadPageProbe: " + message);
	}

	struct QueueGate
	{
		CRenderBackend& backend;
		GateAction action;
		std::atomic<bool> timedOut{false};
		std::jthread watchdog;
		bool armed = false;

		void Arm(EGPUQueueType queue)
		{
			armed = action && action(&backend, queue == compute ? 3 : 0);
			Require(armed, "could not arm queue gate");
			watchdog = std::jthread([this](std::stop_token stop) {
				auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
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

		void Release()
		{
			Require(action(&backend, 2), "could not release completed queue gate");
			armed = false;
		}

		~QueueGate()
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

	gpu_memory::Snapshot Capture(CRenderBackend& backend, char const* phase)
	{
		auto snapshot = QueryGPUMemory(backend, gpu_memory::Mode::Summary, phase);
		Require(snapshot.status == gpu_memory::Status::Ready && !snapshot.contexts.empty(),
			std::string("missing memory snapshot at ") + phase + " " + snapshot.reason);
		return snapshot;
	}

	gpu_memory::Context const& Slot(gpu_memory::Snapshot const& snapshot, uint64_t slot)
	{
		auto result = std::find_if(snapshot.contexts.begin(), snapshot.contexts.end(),
			[&](auto const& context) { return context.slot == slot; });
		Require(result != snapshot.contexts.end(), "missing previously observed memory slot");
		return *result;
	}

	gpu_memory::Context const& NewCycle(gpu_memory::Snapshot const& before, gpu_memory::Snapshot const& after)
	{
		gpu_memory::Context const* result = nullptr;
		for (auto const& context : after.contexts)
		{
			if (context.current.sequence == Slot(before, context.slot).current.sequence) continue;
			Require(result == nullptr, "one submission started more than one memory cycle");
			result = &context;
		}
		Require(result && result->current.sequence, "submission did not start a memory cycle");
		return *result;
	}

	struct AllocationTotals
	{
		uint64_t count = 0, bytes = 0;
		bool operator==(AllocationTotals const&) const = default;
	};

	AllocationTotals Allocations(gpu_memory::Snapshot const& snapshot, uint64_t slot)
	{
		AllocationTotals result;
		auto const name = "slot-" + std::to_string(slot);
		bool found = false;
		for (auto const& domain : snapshot.domains)
		{
			if (domain.allocator != name) continue;
			found = true;
			result.count += domain.allocations;
			result.bytes += domain.allocated;
		}
		Require(found, "slot staging allocator missing from snapshot");
		return result;
	}

	bool SameUploadCycle(gpu_memory::Cycle const& lhs, gpu_memory::Cycle const& rhs)
	{
		return lhs.sequence == rhs.sequence && lhs.requests == rhs.requests && lhs.payload == rhs.payload
			&& lhs.occupied == rhs.occupied && lhs.pagesUsed == rhs.pagesUsed
			&& lhs.createdPages == rhs.createdPages && lhs.reusedPages == rhs.reusedPages
			&& lhs.temporaryRequests == rhs.temporaryRequests && lhs.temporaryRequested == rhs.temporaryRequested
			&& lhs.temporaryBytes == rhs.temporaryBytes;
	}

	GPUCompletionSet OnlyPoint(GPUCompletionSet const& points, EGPUQueueType queue)
	{
		GPUCompletionSet selected;
		selected.owner = points.owner;
		selected.generation = points.generation;
		selected.Add({queue, points.Value(queue)});
		Require(!selected.Empty(), "missing required physical queue point");
		return selected;
	}

	void CheckSuccess(GraphSubmissionResult const& result, uint32_t mask, char const* phase)
	{
		Require(result.status == GraphStatus::Success && result.error == GraphError::None
			&& result.deferred && result.submissions && result.submittedMask == mask
			&& result.signaledMask == mask, std::string("unexpected submission at ") + phase
			+ " status=" + std::to_string(int(result.status)) + " error=" + std::to_string(int(result.error))
			+ " submitted=" + std::to_string(result.submittedMask) + " signaled=" + std::to_string(result.signaledMask));
	}

	bool NoWork(GraphSubmissionResult const& result)
	{
		return !result.submissions && !result.submittedMask && !result.signaledMask
			&& !result.completedMask && result.points.Empty() && !result.presentAttempts && !result.presentSuccesses;
	}

	struct Probe
	{
		CRenderBackend& backend;
		TaskScheduler* scheduler;

		GraphSubmissionResult Submit(Graph const& graph)
		{
			return ExecuteGraphDeferred(backend, scheduler, graph);
		}

		void Wait(GPUCompletionSet const& points, char const* phase)
		{
			auto const status = WaitGraphPoints(backend, points, waitNs);
			Require(!points.Empty() && status == GPUWaitStatus::Complete, std::string(phase)
				+ " did not complete, wait status=" + std::to_string(int(status)));
		}

		BufferHandle Buffer(size_t size, EBufferUsageFlags extra = EBufferUsage::eDataDst)
		{
			auto buffer = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(size / 4, 4),
				EBufferUsage::eStructuredBuffer | EBufferUsage::eDataSrc | extra);
			Require(bool(buffer), "could not allocate probe destination");
			return BufferHandle(buffer);
		}

		void Read(BufferHandle const& target, std::span<uint8_t const> expected, char const* phase)
		{
			std::vector<uint8_t> actual(expected.size());
			auto token = backend.Readback(target, actual);
			Require(bool(token), std::string("could not read ") + phase);
			token->Wait();
			auto const mismatch = std::mismatch(expected.begin(), expected.end(), actual.begin());
			Require(token->IsReady() && mismatch.first == expected.end(), std::string(phase)
				+ " byte mismatch at " + std::to_string(mismatch.first - expected.begin()));
		}

		Graph Write(BufferHandle const& target, std::span<uint8_t const> bytes, size_t offset = 0)
		{
			auto graph = backend.CreateRecordingGraph();
			graph->ScheduleData(target, bytes.data(), bytes.size(), offset);
			return graph;
		}

		uint64_t AddCompute(Graph const& graph, BufferHandle const& output)
		{
			auto params = backend.CreateShaderStruct(CANAME("GraphKernelParams"));
			Require(params && params->Parameters() && params->Parameters()->Layout(), "missing GraphKernelParams layout");
			params->SetBuffer(CANAME("outputVertices"), output).SetValue(CANAME("shift"), 0.125f);
			auto batch = ComputeBatch::New(true);
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphKernels") }, "leftKernel", 3, 1, 1,
				{{CANAME("kernelParams"), params}});
			graph->Comp(batch);
			return params->Parameters()->Layout().Root().size;
		}

		void Initialize(BufferHandle const& target, std::span<uint8_t const> old)
		{
			auto graph = Write(target, old.first(pageBytes));
			graph->ScheduleData(target, old.data() + pageBytes, old.size() - pageBytes, pageBytes);
			auto const result = Submit(graph);
			CheckSuccess(result, static_cast<uint32_t>(direct), "initialize");
			Wait(result.points, "initialize");
			Read(target, old, "initial sentinel");
		}
	};

	std::vector<uint8_t> Pattern(size_t count, size_t seed)
	{
		std::vector<uint8_t> bytes(count);
		for (size_t i = 0; i < count; ++i)
			bytes[i] = static_cast<uint8_t>(seed + 31 * i + 17 * (i / 251));
		return bytes;
	}

	void CheckMixed(gpu_memory::Context const& context, uint64_t constantBytes)
	{
		auto const& cycle = context.current;
		auto const sharedBytes = constantBytes + firstBytes + secondBytes;
		Require(sharedBytes <= pageBytes && cycle.requests == 3 + uint64_t(constantBytes != 0)
			&& cycle.payload == sharedBytes + largeBytes && cycle.pagesUsed == 1 && cycle.occupied == sharedBytes
			&& cycle.createdPages + cycle.reusedPages == cycle.pagesUsed && cycle.temporaryRequests == 1
			&& cycle.temporaryRequested == largeBytes && context.temporaryBytes >= largeBytes
			&& context.temporaryBytes == cycle.temporaryBytes,
			"expected two packed buffer writes and one physically retained oversize allocation");
	}

	void RunGate(Probe& probe, GateAction gateAction, EGPUQueueType blocked)
	{
		auto target = probe.Buffer(targetBytes);
		auto const old = Pattern(targetBytes, 17);
		probe.Initialize(target, old);

		auto const output = probe.Buffer(9 * sizeof(float), EBufferUsage::eUnorderedAccess);
		auto const pressureOutput = probe.Buffer(9 * sizeof(float), EBufferUsage::eUnorderedAccess);
		auto pressureCompute = probe.backend.CreateRecordingGraph();
		auto const constantBytes = probe.AddCompute(pressureCompute, pressureOutput);
		auto const beforeWarmup = Capture(probe.backend, "gate.warmup.before");
		auto const warmup = probe.Submit(pressureCompute);
		CheckSuccess(warmup, static_cast<uint32_t>(compute), "compute-only warmup");
		probe.Wait(warmup.points, "compute-only warmup");
		auto const afterWarmup = Capture(probe.backend, "gate.warmup.after");
		auto const shaderCycle = NewCycle(beforeWarmup, afterWarmup).current;
		Require(constantBytes >= sizeof(float) && shaderCycle.requests == 1 && shaderCycle.pagesUsed == 1
			&& shaderCycle.payload == constantBytes && shaderCycle.occupied == constantBytes
			&& shaderCycle.temporaryRequests == 0, "unexpected staging in shader control");

		auto const pressureBuffer = probe.Buffer(16);
		auto const pressureBytes = Pattern(16, 211);
		auto const pressure = blocked == compute ? probe.Write(pressureBuffer, pressureBytes) : pressureCompute;
		auto first = Pattern(firstBytes, 71);
		auto second = Pattern(secondBytes, 123);
		auto large = Pattern(largeBytes, 181);
		auto expected = old;
		std::copy(first.begin(), first.end(), expected.begin() + firstOffset);
		std::copy(second.begin(), second.end(), expected.begin() + secondOffset);
		std::copy(large.begin(), large.end(), expected.begin() + largeOffset);
		auto graph = probe.Write(target, first, firstOffset);
		graph->ScheduleData(target, second.data(), second.size(), secondOffset, false);
		graph->ScheduleData(target, large.data(), large.size(), largeOffset, false);
		Require(probe.AddCompute(graph, output) == constantBytes, "gated shader layout changed");

		QueueGate gate{probe.backend, gateAction};
		gate.Arm(blocked);
		auto const work = probe.Submit(graph);
		graph.reset();
		std::fill(second.begin(), second.end(), 0xEE);
		std::fill(large.begin(), large.end(), 0xEE);
		CheckSuccess(work, static_cast<uint32_t>(direct) | static_cast<uint32_t>(compute), "gated mixed graph");
		auto const freeQueue = blocked == compute ? direct : compute;
		auto const blockedPoint = OnlyPoint(work.points, blocked);
		probe.Wait(OnlyPoint(work.points, freeQueue), "ungated point");
		Require(WaitGraphPoints(probe.backend, blockedPoint, 0) == GPUWaitStatus::Pending,
			"gate did not leave its physical point pending after the other queue finished");
		auto const submitted = Capture(probe.backend, "gate.submitted");
		auto const& held = NewCycle(afterWarmup, submitted);
		CheckMixed(held, constantBytes);
		Require(held.state == "submitted", "blocked slot already appeared retired");
		auto const heldAllocations = Allocations(submitted, held.slot);
		Require(heldAllocations.count == held.pages + 1 && heldAllocations.bytes == held.capacity + held.temporaryBytes,
			"the held slot allocator does not contain its staging pages and oversize source");

		auto previous = submitted;
		std::set<uint64_t> pressureSlots;
		for (size_t i = 0; i < deferredSlots; ++i)
		{
			auto const result = probe.Submit(pressure);
			CheckSuccess(result, static_cast<uint32_t>(freeQueue), "independent pressure graph");
			probe.Wait(result.points, "independent pressure graph");
			auto const snapshot = Capture(probe.backend, "gate.pressure");
			auto const& used = NewCycle(previous, snapshot);
			auto const& stillHeld = Slot(snapshot, held.slot);
			Require(used.slot != held.slot && stillHeld.state == "submitted"
				&& SameUploadCycle(stillHeld.current, held.current) && SameUploadCycle(stillHeld.previous, held.previous)
				&& stillHeld.pages == held.pages && stillHeld.temporaryBytes == held.temporaryBytes
				&& Allocations(snapshot, held.slot) == heldAllocations
				&& WaitGraphPoints(probe.backend, blockedPoint, 0) == GPUWaitStatus::Pending && !gate.timedOut,
				"pending slot or its upload source changed under pressure");
			pressureSlots.insert(used.slot);
			previous = snapshot;
		}
		Require(pressureSlots.size() == deferredSlots - 1, "pressure did not reach all other deferred slots");
		Require(gate.Open() && !gate.timedOut, "queue watchdog opened the gate");
		probe.Wait(work.points, "both original points after opening gate");
		gate.Release();

		probe.Read(target, expected, "gated uploads and sentinel gaps");
		std::array<float, 9> const vertices{-0.375f, -0.25f, 0.5f, 0.125f, -0.25f, 0.5f, -0.125f, 0.25f, 0.5f};
		probe.Read(output, {reinterpret_cast<uint8_t const*>(vertices.data()), sizeof(vertices)}, "gated compute output");

		previous = Capture(probe.backend, "gate.before-reuse");
		for (size_t i = 0; i < deferredSlots; ++i)
		{
			auto const result = probe.Submit(probe.Write(pressureBuffer, pressureBytes));
			CheckSuccess(result, static_cast<uint32_t>(direct), "retired slot reuse");
			probe.Wait(result.points, "retired slot reuse");
			auto const snapshot = Capture(probe.backend, "gate.reused");
			auto const& reused = NewCycle(previous, snapshot);
			if (reused.slot == held.slot)
			{
				auto const currentAllocations = Allocations(snapshot, held.slot);
				Require(SameUploadCycle(reused.previous, held.current) && reused.current.requests == 1
					&& reused.current.payload == pressureBytes.size() && reused.current.occupied == pressureBytes.size()
					&& reused.current.pagesUsed == 1 && reused.current.createdPages == 0 && reused.current.reusedPages == 1
					&& reused.pages == held.pages && !reused.current.temporaryRequests && !reused.temporaryBytes
					&& currentAllocations.count + 1 == heldAllocations.count
					&& currentAllocations.bytes + held.temporaryBytes == heldAllocations.bytes,
					"retired slot did not preserve previous, reuse its page, and return its temporary allocation");
				probe.Read(pressureBuffer, pressureBytes, "reused slot write");
				std::cout << "[upload-probe] PASS " << (blocked == compute ? "compute" : "direct")
					<< " slot=" << held.slot << " blockedPoint=" << blockedPoint.Value(blocked)
					<< " otherCompletedPoint=" << work.points.Value(freeQueue)
					<< " otherSlots=" << pressureSlots.size() << " pressureGraphs=" << deferredSlots
					<< " previous=" << reused.previous.sequence << " current=" << reused.current.sequence
					<< " reusedPages=" << reused.current.reusedPages << " returnedBytes=" << held.temporaryBytes
					<< " uploadReadback=1 computeReadback=1 reuseReadback=1" << std::endl;
				return;
			}
			previous = snapshot;
		}
		Require(false, "completed original slot was never reused");
	}

	void RunSignal(Probe& probe, void (*arm)())
	{
		Require(arm != nullptr, "missing signal failure export");
		auto target = probe.Buffer(targetBytes);
		auto const first = Pattern(firstBytes, 71);
		auto const second = Pattern(secondBytes, 123);
		auto const large = Pattern(largeBytes, 181);
		auto graph = probe.Write(target, first, firstOffset);
		graph->ScheduleData(target, second.data(), second.size(), secondOffset);
		graph->ScheduleData(target, large.data(), large.size(), largeOffset);
		auto const before = Capture(probe.backend, "signal.before");
		arm();
		auto const failed = probe.Submit(graph);
		graph.reset();
		Require(failed.status == GraphStatus::Partial && failed.error == GraphError::Signal
			&& failed.submissions && failed.submittedMask == static_cast<uint32_t>(direct)
			&& !failed.signaledMask && !failed.completedMask && failed.points.Empty(),
			"signal failure published a false point or did not report a submitted prefix");
		auto const after = Capture(probe.backend, "signal.partial");
		auto const& held = NewCycle(before, after);
		CheckMixed(held, 0);
		Require(held.state == "unknown", "unsignaled slot lost quarantine");
		auto const retry = probe.Submit(probe.Write(target, first, firstOffset));
		Require(retry.status == GraphStatus::Rejected && retry.error == GraphError::Signal && NoWork(retry),
			"submission reused a backend quarantined by signal failure");
		auto const rejected = Capture(probe.backend, "signal.rejected");
		auto const& stillHeld = Slot(rejected, held.slot);
		Require(stillHeld.state == "unknown" && stillHeld.temporaryBytes == held.temporaryBytes
			&& SameUploadCycle(stillHeld.current, held.current)
			&& Allocations(rejected, held.slot) == Allocations(after, held.slot),
			"quarantined slot resources changed after the rejected submission");
		target = BufferHandle{};
		probe.backend.Release();
		std::cout << "[upload-probe] PASS signal slot=" << held.slot << " submitted=" << failed.submittedMask
			<< " signaled=" << failed.signaledMask << " temporaryBytes=" << held.temporaryBytes
			<< " unknown=1 rejected=1 retrySubmissions=" << retry.submissions << std::endl;
	}

	void RunRecordingFailure(Probe& probe, BufferHandle const& target, std::vector<uint8_t>& old,
		std::string_view scenario, UploadFailure fault, unsigned action,
		std::span<uint8_t const> second, uint64_t offset)
	{
		auto const first = Pattern(firstBytes, size_t{old[firstOffset]} + 1);
		auto graph = probe.Write(target, first, firstOffset);
		graph->ScheduleData(target, second.data(), second.size(), offset, false);
		auto const before = Capture(probe.backend, "recording.before");
		if (action) Require(fault && fault(action), "could not arm upload failure");
		auto const failed = probe.Submit(graph);
		bool const hit = action && fault(3);
		graph.reset();
		Require(!action || hit, "requested upload fault was never reached");
		Require(failed.status == GraphStatus::Failed && failed.error == GraphError::Recording && NoWork(failed),
			"recording failure submitted work or published a completion point");
		auto const after = Capture(probe.backend, "recording.failed");
		auto const& cycle = NewCycle(before, after).current;
		auto const reservedBytes = firstBytes + (action == 2 ? secondBytes : 0);
		Require(cycle.requests == (action == 2 ? 2u : 1u) && cycle.payload == reservedBytes
			&& cycle.occupied == reservedBytes && cycle.pagesUsed == 1 && !cycle.temporaryRequests,
			"recording failure did not preserve the first recorded write and reject the expected second operation");
		probe.Read(target, old, "original sentinel after recording failure");
		auto const retryBytes = Pattern(secondBytes, size_t{old[secondOffset]} + 1);
		auto retryGraph = probe.Write(target, first, firstOffset);
		retryGraph->ScheduleData(target, retryBytes.data(), retryBytes.size(), secondOffset);
		auto const retry = probe.Submit(retryGraph);
		CheckSuccess(retry, static_cast<uint32_t>(direct), "recording retry");
		probe.Wait(retry.points, "recording retry");
		std::copy(first.begin(), first.end(), old.begin() + firstOffset);
		std::copy(retryBytes.begin(), retryBytes.end(), old.begin() + secondOffset);
		probe.Read(target, old, "successful retry and untouched sentinel gaps");
		std::cout << "[upload-probe] recording scenario=" << scenario << " hit=" << hit
			<< " status=Failed error=Recording submitted=" << failed.submissions << " reservedBytes=" << reservedBytes
			<< " oldReadback=1 retryReadback=1" << std::endl;
	}
}

static void TestUploadPageProbe(TestContext& ctx)
{
	using namespace upload_page_probe;
	Require(ctx.backendName == "d3d12", "D3D12 backend required");
	auto const mode = EnvTextA("CASCADED_UPLOAD_CASE");
	auto const module = GetModuleHandleA("D3D12RenderBackend.dll");
	Require(module != nullptr, "D3D12 probe module not loaded");
	auto scheduler = ctx.pThreadManager->NewScheduler();
	Probe probe{*ctx.pGPUBackend, scheduler.get()};
	if (mode == "direct" || mode == "compute")
	{
		RunGate(probe, reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate")),
			mode == "direct" ? direct : compute);
		return;
	}
	if (mode == "signal")
	{
		RunSignal(probe, reinterpret_cast<void (*)()>(GetProcAddress(module, "FailNextGraphHandoffForTest")));
		return;
	}

	Require(mode == "create" || mode == "map" || mode == "invalid", "unrecognized CASCADED_UPLOAD_CASE");
	auto const target = probe.Buffer(targetBytes);
	auto old = Pattern(targetBytes, 17);
	probe.Initialize(target, old);
	if (mode == "invalid")
	{
		auto const second = Pattern(secondBytes, 123);
		RunRecordingFailure(probe, target, old, "zero-length", nullptr, 0, {second.data(), size_t{0}}, secondOffset);
		RunRecordingFailure(probe, target, old, "target-offset-overflow", nullptr, 0, second, UINT64_MAX - 3);
	}
	else
	{
		auto const fault = reinterpret_cast<UploadFailure>(GetProcAddress(module, "TestUploadFailure"));
		bool const create = mode == "create";
		auto const second = Pattern(create ? largeBytes : secondBytes, 123);
		RunRecordingFailure(probe, target, old, mode, fault, create ? 1u : 2u, second, secondOffset);
	}
	std::cout << "[upload-probe] PASS " << mode << " failedSubmissions=0 oldReadback=1 retryReadback=1"
		<< (mode == "invalid" ? " zeroLength=1 destinationOverflow=1" : " faultHit=1") << std::endl;
}
#endif
