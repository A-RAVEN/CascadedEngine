namespace graph_constants_test
{
	void Require(bool ok, std::string const& why)
	{
		if (!ok) throw std::runtime_error("TestGraphConstants: " + why);
	}

	// One independent output per dispatch. Zero vectors selects the original
	// GraphSyncParams fixture with its scalar increment and structured input.
	std::vector<uint32_t> Workload(std::string const& name)
	{
		if (name == "dense") return std::vector<uint32_t>(64, 0);
		if (name == "mixed")
		{
			std::vector<uint32_t> counts;
			for (unsigned i = 0; i < 11; ++i) counts.insert(counts.end(), {15, 16, 17});
			return counts;
		}
		if (name == "overflow") return std::vector<uint32_t>(133, 1024);
		if (name == "full") return std::vector<uint32_t>(2, 4096);
		throw std::invalid_argument("unknown CA_CONSTANT_CASE");
	}

	void PrepareShaders(std::filesystem::path const& source, std::filesystem::path const& shaders)
	{
		auto counts = Workload(EnvTextA("CA_CONSTANT_CASE"));
		std::sort(counts.begin(), counts.end());
		counts.erase(std::unique(counts.begin(), counts.end()), counts.end());
		for (auto count : counts)
		{
			if (!count) continue;
			std::ifstream body(source);
			Require(body.good(), "missing shader fixture");
			std::ofstream shader(shaders / ("TestGraphConstants" + std::to_string(count) + ".slang"));
			shader.exceptions(std::ios::failbit | std::ios::badbit);
			shader << "#define BLOCK_TYPE GraphConstants" << count << '\n'
				<< "#define VECTOR_COUNT " << count << '\n' << body.rdbuf();
			shader.close();
		}
	}

	struct Output
	{
		BufferHandle handle;
		uint32_t words, base, increment;
		void Verify(CRenderBackend& backend, uint32_t i) const
		{
			std::vector<uint32_t> actual(words, UINT32_MAX);
			auto token = backend.Readback(handle,
				{reinterpret_cast<uint8_t*>(actual.data()), actual.size() * sizeof(uint32_t)});
			Require(bool(token), "missing readback token");
			token->Wait();
			Require(token->IsReady(), "readback incomplete");
			uint64_t hash = 14695981039346656037ull;
			for (uint32_t j = 0; j < words; ++j)
			{
				auto const expected = base + j + increment;
				if (actual[j] != expected)
					throw std::runtime_error("dispatch " + std::to_string(i) + " word " + std::to_string(j) +
						" expected " + std::to_string(expected) + " got " + std::to_string(actual[j]));
				hash = (hash ^ actual[j]) * 1099511628211ull;
			}
			std::cout << "[const-test] output=" << i << " words=" << words << " hash=" << hash << '\n';
		}
	};

	Output AddDispatch(CRenderBackend& backend, GPUGraph& graph, ComputeBatch& batch,
		uint32_t round, uint32_t i, uint32_t vectors)
	{
		auto const suffix = std::to_string(vectors);
		auto const type = vectors ? "GraphConstants" + suffix : "GraphSyncParams";
		auto params = backend.CreateShaderStruct(cacore::NameHash(type.c_str()));
		Require(params && params->Parameters() && params->Parameters()->Layout(), "missing layout for " + type);
		auto const bytes = params->Parameters()->Layout().Root().size;
		Require(bytes == (vectors ? 16u * vectors : 4u), "unexpected reflection size for " + type);
		auto const desc = vectors ? GPUBufferDescriptor::Create(vectors, 16) : GPUBufferDescriptor::Create(20, 4);
		auto output = backend.CreateGPUBuffer(desc,
			EBufferUsage::eDataSrc | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
		Require(bool(output), "output allocation failed");
		Output result{BufferHandle(output), vectors ? 4u * vectors : 20u,
			round * 20'000'000u + i * 100'000u + 16u, vectors ? 0u : round * 1000u + 17u + i};
		params->SetBuffer(CANAME("outputValues"), result.handle);
		if (vectors)
		{
			for (uint32_t j = 0; j < vectors; ++j)
			{
				auto const x = result.base + j * 4;
				params->SetValue(CANAME("values"), std::array<uint32_t, 4>{x, x + 1, x + 2, x + 3}, j);
			}
			auto const path = "Shaders/Test/TestGraphConstants" + suffix;
			batch.Dispatch({cacore::PathHash(path.c_str())}, "copyConstants", vectors, 1, 1,
				{{CANAME("constantsBlock"), params}});
		}
		else
		{
			BufferHandle const input(cacore::NameHash(("buffer_" + std::to_string(i)).c_str()));
			std::vector<uint32_t> data(result.words);
			for (uint32_t j = 0; j < data.size(); ++j) data[j] = result.base + j;
			graph.AllocBuffer(input, desc).ScheduleData(input, data);
			params->SetBuffer(CANAME("inputValues"), input).SetValue(CANAME("increment"), result.increment);
			batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncKernel", result.words, 1, 1,
				{{CANAME("syncParams"), params}});
		}
		std::cout << "[const-test] dispatch=" << i << " bytes=" << bytes
			<< " input=" << (vectors ? 0 : result.words * sizeof(uint32_t)) << " words=" << result.words << '\n';
		return result;
	}

	gpu_memory::Context const& ChangedSlot(gpu_memory::Snapshot const& before, gpu_memory::Snapshot const& after)
	{
		Require(before.status == gpu_memory::Status::Ready && after.status == gpu_memory::Status::Ready &&
			before.instance == after.instance && before.generation == after.generation &&
			!before.contexts.empty() && before.contexts.size() == after.contexts.size(), "memory context unavailable");
		gpu_memory::Context const* changed = nullptr;
		for (auto const& slot : after.contexts)
		{
			auto old = std::find_if(before.contexts.begin(), before.contexts.end(),
				[&](auto const& context) { return context.slot == slot.slot; });
			Require(old != before.contexts.end(), "unknown slot");
			if (slot.current.sequence == old->current.sequence) continue;
			Require(!changed && slot.slot && slot.current.sequence > old->current.sequence, "unexpected slot sequence");
			changed = &slot;
		}
		Require(changed != nullptr, "no new graph cycle");
		auto const& c = changed->current;
		uint64_t allocations = 0, allocated = 0;
		for (auto const& domain : after.domains)
			if (domain.allocator == "slot-" + std::to_string(changed->slot))
			{
				allocations += domain.allocations;
				allocated += domain.allocated;
			}
		std::cout << "[const-test] slot=" << changed->slot << " sequence=" << c.sequence
			<< " allocations=" << allocations << " allocated=" << allocated
			<< " capacity=" << changed->capacity << " pages=" << changed->pages
			<< " temporaryBytes=" << c.temporaryBytes << " requests=" << c.requests << " payload=" << c.payload
			<< " occupied=" << c.occupied << " pagesUsed=" << c.pagesUsed << " createdPages=" << c.createdPages
			<< " reusedPages=" << c.reusedPages << " temporaryRequests=" << c.temporaryRequests
			<< " temporaryRequested=" << c.temporaryRequested << " aliasBindings=" << c.aliasBindings
			<< " aliasAllocations=" << c.aliasAllocations << " aliasBytes=" << c.aliasBytes
			<< " aliasVirtualBytes=" << c.aliasVirtualBytes << " aliasRequested=" << c.aliasRequested << std::endl;
		return *changed;
	}
}

void TestGraphConstants(TestContext& ctx)
{
	using namespace graph_constants_test;
	auto const name = EnvTextA("CA_CONSTANT_CASE");
	auto const fault = EnvTextA("CA_CONSTANT_FAULT");
	auto const counts = Workload(name);
	Require(ctx.backendName == "d3d12" && ctx.headlessFrames > 0, "requires offscreen D3D12");
	Require(fault.empty() || (name == "mixed" && (fault == "create" || fault == "map")), "invalid fault control");
#ifndef CA_SHADER_LIFETIME_PROBES
	Require(fault.empty() && !EnvFlagA("CA_CONSTANT_EXCLUSIVE"), "probe control on ordinary build");
#endif
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto const adapter = QueryExternalTextures(backend);
	Require(adapter.vendorId && adapter.adapterLuid, "missing adapter identity");
	std::cout << "[const-test] case=" << name << " vendor=" << adapter.vendorId << " device=" << adapter.deviceId
		<< " luid=" << adapter.adapterLuid << std::endl;
	bool fail = !fault.empty();
	uint64_t first = 0, failedSlot = 0, lastPoint = 0;
	uint32_t round = 0;
	for (;;)
	{
		std::cout << "[const-test] begin=" << round << " fault=" << unsigned(fail) << std::endl;
		auto graph = castl::make_shared<GPUGraph>();
		auto batch = ComputeBatch::New(false);
		std::vector<Output> outputs;
		for (uint32_t i = 0; i < counts.size(); ++i)
			outputs.push_back(AddDispatch(backend, *graph, batch, round, i, counts[i]));
		graph->Comp(batch);
		auto const before = QueryGPUMemory(backend, gpu_memory::Mode::Summary, "constants.before");
		auto const r = ExecuteGraphDeferred(backend, scheduler.get(), graph);
		std::cout << "[const-test] status=" << int(r.status) << " error=" << int(r.error)
			<< " submits=" << r.submissions << " mask=" << r.submittedMask << " signaled=" << r.signaledMask
			<< " completed=" << r.completedMask << " points=" << int(!r.points.Empty())
			<< " present=" << r.presentAttempts << std::endl;
		auto const after = QueryGPUMemory(backend, gpu_memory::Mode::Summary, "constants.after");
		auto const& slot = ChangedSlot(before, after);
		Require(!r.presentAttempts && !r.presentSuccesses, "unexpected presentation");
		if (fail)
		{
			Require(r.status == GraphStatus::Failed && r.error == GraphError::Recording && !r.submissions &&
				!r.submittedMask && !r.signaledMask && !r.completedMask && r.points.Empty(), "fault not isolated");
			failedSlot = slot.slot;
			std::cout << "[const-test] end=" << round << " fault=1" << std::endl;
			fail = false;
			continue;
		}
		auto const point = r.points.Value(EGPUQueueType::eDirect);
		Require(r.status == GraphStatus::Success && r.error == GraphError::None && r.submissions && r.deferred &&
			r.submittedMask == unsigned(EGPUQueueType::eDirect) && r.signaledMask == r.submittedMask &&
			point > lastPoint, "missing deferred Direct submission");
		lastPoint = point;
		Require(WaitGraphPoints(backend, r.points, 15'000'000'000ull) == GPUWaitStatus::Complete, "point wait failed");
		for (uint32_t i = 0; i < outputs.size(); ++i) outputs[i].Verify(backend, i);
		std::cout << "[const-test] end=" << round << " fault=0" << std::endl;
		if (slot.slot == failedSlot) failedSlot = 0;
		if (slot.slot == first)
		{
			Require(!failedSlot && slot.current.reusedPages, "missing failed-slot recovery or warm reuse");
			break;
		}
		if (!first) first = slot.slot;
		Require(++round <= before.contexts.size(), "did not return to initial slot");
	}
}
