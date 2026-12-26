// Same logical command stream in the ordinary and instrumented executables.
// The tester has no placement API. It observes completion through the graph contract.
struct ReplayStep
{
	std::string op;
	uint64_t id, a, b, c;
};
struct ReplayReceipt
{
	uint64_t start, end, object, directValue, computeValue, count, elapsed;
};
struct ReplayBuffer
{
	Buffer buffer;
	std::vector<uint32_t> words;
};

void Replay(TestContext& ctx)
{
	using U = uint64_t;
	auto now = []() -> U {
		return std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	};
	Require(ctx.backendName == "d3d12" && ctx.headlessFrames > 0, "D3D12 replay only");
	auto const path = _wgetenv(L"CASCADED_REPLAY_INPUT");
	Require(path != nullptr, "replay input missing");
	std::ifstream input{std::filesystem::path(path)};
	std::string magic, token;
	U count = 0;
	Require((input >> magic >> token >> count) && magic == "GM09v1" && count && count <= 100000, "replay header");
	std::vector<ReplayStep> steps(count);
	for (auto& s : steps)
		Require(bool(input >> s.op >> s.id >> s.a >> s.b >> s.c), "short stream");
	Require(!(input >> magic), "long stream");

	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto& backend = *ctx.pGPUBackend;
	Fixture const fixture{backend, scheduler.get()};
	auto const adapter = QueryExternalTextures(backend);
	Require(adapter.supported && adapter.adapterLuid && adapter.vendorId, "no adapter identity");
	GateAction action = nullptr;
	bool const detailed = EnvTextA("CASCADED_REPLAY_DETAIL") == "1";
#ifdef CA_SHADER_LIFETIME_PROBES
	auto module = GetModuleHandleA("D3D12RenderBackend.dll");
	using Info = U (*)(CRenderBackend*, GPUBuffer const*, unsigned) noexcept;
	auto info = reinterpret_cast<Info>(GetProcAddress(module, "TestPersistentBufferInfo"));
	Require(info && !info(&backend, nullptr, 1) &&
		info(&backend, nullptr, 0) == U(EnvTextA("CASCADED_D3D12_BUFFER_POOL") != "0"), "policy or tight alignment");
	action = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
	Require(action && !EnvTextA("CASCADED_BUFFER_RECEIPTS").empty(), "missing probe");
#else
	Require(!GetProcAddress(GetModuleHandleA("D3D12RenderBackend.dll"), "TestPersistentBufferInfo") &&
		!_wgetenv(L"CASCADED_BUFFER_GROUPS") && !_wgetenv(L"CASCADED_GS_SEGMENTS"), "ordinary replay isolation");
#endif
	std::unordered_map<U, ReplayBuffer> live;
	std::vector<ReplayReceipt> records(count);
	std::vector<uint32_t> bytes;
	std::vector<GPUCompletionSet> outstanding;
	Graph graph;
	std::unique_ptr<Gate> gate;
	auto recording = [&]() -> GPUGraph& {
		if (!graph) graph = backend.CreateRecordingGraph();
		return *graph;
	};
	// Absolute ticks use the same process-wide steady clock as the allocation receipts.
	for (size_t index = 0; index < count; ++index)
	{
		auto const& [op, id, a, b, c] = steps[index];
		auto& row = records[index];
		row.start = now();
		if (op == "new")
		{
			Require(a && b && b % 4 == 0 && b <= 2048 && a <= (1u<<20)/b && !live.contains(id), "bad shape");
			auto const usage = c == 34 ? inputUsage : c == 50 ? inputUsage | EBufferUsage::eDataSrc : outputUsage;
			Require(c == static_cast<EBufferUsageFlags::MaskType>(usage), "bad usage");
			auto& item = live[id];
			auto const start = now();
			item.buffer = backend.CreateGPUBuffer({a, b}, usage);
			row.elapsed = now() - start;
			Require(item.buffer && item.buffer->GetDescriptor() == GPUBufferDescriptor::Create(a,b) &&
				ResourceOwnership(*item.buffer).Usage() == usage, "actual layout");
			row.object = reinterpret_cast<uintptr_t>(item.buffer.get());
			item.words.resize(a*b/4);
		}
		else if (op == "write")
		{
			auto& item = live.at(id);
			Require(a < item.words.size() && b && b <= item.words.size()-a, "word range");
			for (U i=0; i<b; ++i) item.words[a+i] = uint32_t(c+i);
			recording().ScheduleData(BufferHandle(item.buffer), item.words.data()+a, b*4, a*4);
			row.object = reinterpret_cast<uintptr_t>(item.buffer.get());
			row.count = b;
		}
		else if (op == "read")
		{
			auto& src = live.at(id);
			auto& dst = live.at(a);
			Require(src.buffer->GetDescriptor().stride == sizeof(Record) &&
				dst.buffer->GetDescriptor().stride == sizeof(Record) && b < dst.words.size()/20, "shader layout");
			if (c)
			{
				Require(b == 0, "async target");
				fixture.CopyAsyncRecord(recording(), src.buffer, dst.buffer, "gatedReader");
			}
			else fixture.CopyRecord(recording(), false, src.buffer, dst.buffer, uint32_t(b), 0);
			for (U i=0; i<20; ++i) dst.words[b*20+i] = src.words[i] + (c ? 3000 : 0);
			row.object = reinterpret_cast<uintptr_t>(src.buffer.get());
			row.count = reinterpret_cast<uintptr_t>(dst.buffer.get());
		}
		else if (op == "submit")
		{
			Require(bool(graph), "empty graph");
			row.object = reinterpret_cast<uintptr_t>(graph.get());
			auto result = ExecuteGraphDeferred(backend, fixture.scheduler, graph);
			graph.reset();
			Require(result.status == GraphStatus::Success && result.error == GraphError::None && result.deferred &&
				result.submissions && result.submittedMask == result.signaledMask && !result.points.Empty() &&
				!result.presentAttempts && !result.presentSuccesses, "failed submission");
			row.count = result.submissions;
			row.directValue = result.points.Value(direct);
			row.computeValue = result.points.Value(compute);
			outstanding.push_back(result.points);
		}
		else if (op == "wait")
		{
			for (auto const& points : outstanding)
				Require(WaitGraphPoints(backend, points, deadline) == GPUWaitStatus::Complete, "incomplete graph");
			row.count = outstanding.size();
			outstanding.clear();
		}
		else if (op == "verify")
		{
			Require(!gate && outstanding.empty(), "readback in flight");
			auto& item = live.at(id);
			auto const offset = bytes.size();
			bytes.resize(offset+item.words.size());
			auto copy = backend.Readback(BufferHandle(item.buffer),
				{reinterpret_cast<uint8_t*>(bytes.data()+offset), item.words.size()*4});
			Require(bool(copy), "replay readback rejected");
			copy->Wait();
			Require(copy->IsReady() && std::equal(item.words.begin(), item.words.end(), bytes.begin()+offset),
				"word mismatch at event " + std::to_string(index));
			row.count = item.words.size();
			row.object = reinterpret_cast<uintptr_t>(item.buffer.get());
		}
		else if (op == "drop")
		{
			auto& item = live.at(id);
			row.object = reinterpret_cast<uintptr_t>(item.buffer.get());
			auto start = now();
			item.buffer.reset();
			row.elapsed = now()-start;
			live.erase(id);
		}
		else if (op == "idle") backend.WaitIdle();
		else if (op == "snap")
		{
			if (detailed) fixture.Sample("replay" + std::to_string(index));
		}
		else if (op == "arm")
		{
			Require(detailed && action && !gate, "missing queue gate");
			gate.reset(new Gate{backend, action});
			gate->Arm(id == 2 ? compute : direct);
		}
		else if (op == "poll")
		{
			Require(bool(gate), "poll outside gate");
			auto const status = WaitGraphPoints(backend, outstanding.at(id), a);
			Require(status == GPUWaitStatus::Pending || status == GPUWaitStatus::Complete ||
				(a && status == GPUWaitStatus::Timeout), "gate poll");
			row.count = status == GPUWaitStatus::Complete ? 2 : (status == GPUWaitStatus::Pending ? 1 : 3);
		}
		else if (op == "open") { Require(bool(gate), "gate open"); gate->Open(); }
		else if (op == "close") { Require(bool(gate), "gate close"); gate->Close(); gate.reset(); }
		else Require(op == "phase", "bad operation");
		row.end = now();
	}
	Require(!graph && !gate && live.empty() && outstanding.empty(), "unfinished replay");
	std::ofstream identity("adapter.txt");
	identity << adapter.supported << ' ' << adapter.vendorId << ' ' << adapter.deviceId << ' '
		<< adapter.adapterLuid << '\n';
	Require(bool(identity.flush()), "adapter receipt");
	std::ofstream log("replay.txt");
	log << token << ' ' << count << " 1000000000\n";
	for (size_t i=0; i<count; ++i)
	{
		auto const& r = records[i];
		auto const& s = steps[i];
		log << i << ' ' << s.op << ' ' << s.id << ' ' << s.a << ' ' << s.b << ' ' << s.c << ' '
			<< r.start << ' ' << r.end << ' ' << r.object << ' ' << r.directValue << ' ' << r.computeValue
			<< ' ' << r.count << ' ' << r.elapsed << ' ' << r.end-r.start << '\n';
	}
	std::ofstream data("words.bin", std::ios::binary);
	data.write(reinterpret_cast<char const*>(bytes.data()), bytes.size()*4);
	Require(log.flush() && data.flush(), "receipt write");
	std::cout << "[replay] complete " << token << " events=" << count << std::endl;
}
