namespace vulkan_staging_test
{
	using Bytes = std::vector<uint8_t>;
	using Sizes = std::vector<uint32_t>;
	constexpr uint32_t MiB = 1u << 20;

	void Require(bool ok, std::string const& reason)
	{
		if (!ok) throw std::runtime_error("TestVulkanStaging: " + reason);
	}

	void Inventory(gpu_memory::Snapshot const& snapshot, std::string_view stage, uint32_t step)
	{
		Require(snapshot.status == gpu_memory::Status::Ready, "memory statistics unavailable");
		uint64_t count = 0, allocated = 0, requested = 0, created = 0, released = 0;
		for (auto const& group : snapshot.groups)
			if (group.purpose == gpu_memory::Purpose::Upload)
			{
				count += group.allocations;
				allocated += group.allocated;
				requested += group.requested;
			}
		for (auto const& event : snapshot.events)
			if (event.purpose == gpu_memory::Purpose::Upload)
			{
				created += event.created;
				released += event.released;
			}
		std::cout << "[vtest] inventory=" << stage << " step=" << step << " allocations=" << count
			<< " allocated=" << allocated << " requested=" << requested << " created=" << created
			<< " released=" << released << " slots=" << snapshot.contexts.size() << std::endl;
		for (auto const& slot : snapshot.contexts)
		{
			auto const& c = slot.current;
			std::cout << "[vtest] slot=" << slot.slot << " step=" << step << " stage=" << stage
				<< " sequence=" << c.sequence << " state=" << slot.state << " pages=" << slot.pages
				<< " storageRetired=" << unsigned(slot.storageRetired)
				<< " capacity=" << slot.capacity << " temporaryBytes=" << slot.temporaryBytes
				<< " requests=" << c.requests << " payload=" << c.payload << " occupied=" << c.occupied
				<< " pagesUsed=" << c.pagesUsed << " createdPages=" << c.createdPages << " reusedPages=" << c.reusedPages
				<< " temporaryRequests=" << c.temporaryRequests << " temporaryRequested=" << c.temporaryRequested
				<< " cycleTemporaryBytes=" << c.temporaryBytes << std::endl;
		}
	}

	template<class Handle>
	void Read(CRenderBackend& backend, Handle const& target, Bytes const& expected)
	{
		Bytes actual(expected.size(), 0xD3);
		auto token = backend.Readback(target, actual);
		Require(bool(token), "readback rejected");
		token->Wait();
		Require(token->IsReady(), "readback incomplete");
		auto const mismatch = std::mismatch(expected.begin(), expected.end(), actual.begin());
		Require(mismatch.first == expected.end(), "readback mismatch at " +
			std::to_string(mismatch.first - expected.begin()));
	}

	template<class Scheduler, class Verify>
	void Execute(CRenderBackend& backend, Scheduler* scheduler, uint32_t step,
		castl::shared_ptr<GPUGraph>& graph, Verify verify)
	{
		auto const start = graph_probe::Now();
		auto const result = ExecuteGraphDeferred(backend, scheduler, graph);
		auto const submitNs = graph_probe::Now() - start;
		Require(result.status == GraphStatus::Success && result.error == GraphError::None &&
			result.submissions && !result.presentAttempts && (!result.points.Empty() || result.IsComplete()), "submit failed");
		Inventory(QueryGPUMemory(backend, gpu_memory::Mode::Summary, "vstage.submitted"), "submitted", step);
		graph.reset();
		auto const waitStart = graph_probe::Now();
		auto const status = WaitGraphPoints(backend, result.points, 10'000'000'000ull);
		auto const waitNs = graph_probe::Now() - waitStart;
		Require(status == GPUWaitStatus::Complete, "GPU wait failed");
		Inventory(QueryGPUMemory(backend, gpu_memory::Mode::Summary, "vstage.completed"), "completed", step);
		auto const verified = verify();
		std::cout << "[vtest] end=" << step << " submits=" << result.submissions << " mask=" << result.submittedMask
			<< " signaled=" << result.signaledMask << " submitNs=" << submitNs << " waitNs=" << waitNs
			<< " verified=" << verified << std::endl;
	}

	template<class Scheduler>
	void Upload(CRenderBackend& backend, Scheduler* scheduler, uint32_t step, Sizes const& sizes)
	{
		size_t total = 0;
		for (auto bytes : sizes) total += bytes;
		Require(total && total % 4 == 0, "invalid target extent");
		auto resource = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(total / 4, 4),
			EBufferUsage::eDataSrc | EBufferUsage::eDataDst);
		Require(bool(resource), "missing destination");
		BufferHandle const target(resource);
		Bytes expected(total);
		auto graph = backend.CreateRecordingGraph();
		size_t offset = 0;
		uint64_t hash = 14695981039346656037ull;
		for (uint32_t i = 0; i < sizes.size(); ++i)
		{
			uint32_t pattern = 0x9e3779b9u * (i + 1) + 0x85ebca6bu * (step + 1);
			for (size_t j = 0; j < sizes[i]; ++j)
			{
				pattern = pattern * 1664525u + 1013904223u;
				auto byte = uint8_t(pattern >> 24);
				expected[offset + j] = byte;
				hash = (hash ^ byte) * 1099511628211ull;
			}
			graph->ScheduleData(target, expected.data() + offset, sizes[i], offset, false);
			offset += sizes[i];
		}
		std::cout << "[vtest] begin=" << step << " writes=" << sizes.size() << " payload=" << total
			<< " hash=" << hash << std::endl;
		Execute(backend, scheduler, step, graph, [&] {
			Read(backend, target, expected);
			return expected.size();
		});
	}

	template<class Scheduler>
	void Zero(TestContext& ctx, CRenderBackend& backend, Scheduler* scheduler)
	{
		auto const rt = CreateCaptureRT(ctx, 4, 4);
		auto graph = backend.CreateRecordingGraph();
		graph->Rast(RenderPass::New(rt, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1, 0, 0, 1))));
		std::cout << "[vtest] begin=0 writes=0 payload=0 hash=14695981039346656037" << std::endl;
		Execute(backend, scheduler, 0, graph, [&] {
			Bytes red(GetImageByteSize(4, 4, ETextureFormat::E_R8G8B8A8_UNORM));
			for (size_t i = 0; i < red.size(); i += 4) red[i] = red[i + 3] = 255;
			Read(backend, rt, red);
			return red.size();
		});
	}

	template<class Scheduler>
	void Mixed(CRenderBackend& backend, Scheduler* scheduler)
	{
		auto graph = backend.CreateRecordingGraph();
		auto const desc = GPUBufferDescriptor::Create(20, 4);
		auto input = backend.CreateGPUBuffer(desc, EBufferUsage::eStructuredBuffer | EBufferUsage::eDataSrc | EBufferUsage::eDataDst);
		auto output = backend.CreateGPUBuffer(desc, EBufferUsage::eStructuredBuffer | EBufferUsage::eDataSrc | EBufferUsage::eUnorderedAccess);
		auto image = [&](uint32_t width, uint32_t height, ETextureFormat format) {
			auto texture = backend.CreateGPUTexture(GPUTextureDescriptor::Create(width, height, format),
				ETextureAccessType::eTransferSrc | ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
			Require(bool(texture), "missing mixed texture");
			return ImageHandle(texture);
		};
		Require(input && output, "missing mixed buffer");
		BufferHandle const src(input), dst(output);
		constexpr auto grey = ETextureFormat::E_R16_UNORM, color = ETextureFormat::E_R16G16B16A16_UNORM;
		auto const first = image(7, 3, grey);
		auto const second = image(5, 7, color);
		Bytes a(GetImageByteSize(7, 3, grey)), b(GetImageByteSize(5, 7, color));
		for (size_t i = 0; i < a.size(); ++i) a[i] = uint8_t(3 + 11 * i);
		for (size_t i = 0; i < b.size(); ++i) b[i] = uint8_t(5 + 37 * i);
		constexpr uint32_t increment = 73;
		Bytes words(desc.SizeInByte()), expected(words.size());
		for (uint32_t i = 0; i < words.size()/4; ++i)
		{
			uint32_t const value = 1000 + 29 * i, sum = value + increment;
			std::memcpy(words.data() + 4 * i, &value, 4);
			std::memcpy(expected.data() + 4 * i, &sum, 4);
		}
		graph->ScheduleData(first, a).ScheduleData(src, words).ScheduleData(second, b);
		auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
		Require(params && params->Parameters() && params->Parameters()->Layout(), "missing GraphSyncParams layout");
		auto const& layout = params->Parameters()->Layout();
		uint32_t constantBytes = 0;
		for (auto const& range : DescribeShaderBindings(*layout.layout))
			if (range.block == "syncParams" && range.kind == ShaderBindingKind::Constant)
			{
				Require(!constantBytes && range.count == 1, "expected one syncParams uniform binding");
				constantBytes = range.byteSize;
			}
		Require(constantBytes >= sizeof(increment) && constantBytes == layout.Root().size,
			"inconsistent reflected Vulkan constant extent");
		std::cout << "[vtest] constants=1 logical=" << sizeof(increment) << " root=" << layout.Root().size
			<< " binding=" << constantBytes << std::endl;
		params->SetBuffer(CANAME("inputValues"), src).SetBuffer(CANAME("outputValues"), dst)
			.SetValue(CANAME("increment"), increment);
		auto batch = ComputeBatch::New(false);
		batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncKernel", 20, 1, 1, {{CANAME("syncParams"), params}});
		graph->Comp(batch);

		uint64_t hash = 14695981039346656037ull;
		for (auto bytes : {&words, &a, &b})
			for (auto value : *bytes) hash = (hash ^ value) * 1099511628211ull;
		for (uint32_t i = 0; i < 4; ++i) hash = (hash ^ uint8_t(increment >> (8 * i))) * 1099511628211ull;
		std::cout << "[vtest] begin=0 writes=4 payload=" << words.size() + a.size() + b.size() + sizeof(increment)
			<< " hash=" << hash << std::endl;
		Execute(backend, scheduler, 0, graph, [&] {
			Read(backend, src, words);
			Read(backend, dst, expected);
			Read(backend, first, a);
			Read(backend, second, b);
			return words.size() + expected.size() + a.size() + b.size();
		});
	}
}

void TestVulkanStaging(TestContext& ctx)
{
	using namespace vulkan_staging_test;
	auto const name = EnvTextA("CA_VSTAGE_CASE");
	Require(ctx.backendName == "vulkan" && ctx.headlessFrames > 0, "requires offscreen Vulkan");
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	auto const adapter = QueryExternalTextures(backend);
	Require(adapter.vendorId && adapter.adapterLuid, "missing adapter identity");
	std::cout << "[vtest] case=" << name << " vendor=" << adapter.vendorId << " device=" << adapter.deviceId
		<< " luid=" << adapter.adapterLuid << std::endl;
	Inventory(QueryGPUMemory(backend, gpu_memory::Mode::Summary, "vstage.cold"), "cold", 0);
	if (name == "trajectory")
	{
		for (uint32_t i = 0; i < 14; ++i)
		{
			bool const burst = i == 4 || i == 5 || i >= 12;
			Upload(backend, scheduler.get(), i, burst ? Sizes(4, 20 * MiB) : Sizes{80});
		}
	}
	else if (name == "shrink")
	{
		for (uint32_t i = 0; i < 14; ++i)
			Upload(backend, scheduler.get(), i, Sizes{i < 4 || i >= 12 ? 512u * 1024u : 80u});
	}
	else if (name == "zero") Zero(ctx, backend, scheduler.get());
	else if (name == "mixed") Mixed(backend, scheduler.get());
	else
	{
		Sizes sizes;
		if (name == "copy80") sizes.assign(1000, 80);
		else if (name == "copy256") sizes.assign(1000, 256);
		else if (name == "copy1028") sizes.assign(1000, 1028);
		else if (name == "copyMix")
			for (unsigned i = 0; i < 250; ++i) sizes.insert(sizes.end(), {80, 256, 1028, 124});
		else if (name == "below") sizes = {64 * MiB - 4};
		else if (name == "exact") sizes = {64 * MiB};
		else if (name == "above") sizes = {64 * MiB + 4};
		else if (name == "edge") sizes = {65532, 4, 4};
		else if (name == "spill")
		{
			sizes.assign(4, MiB);
			sizes.insert(sizes.end(), 40, 1024);
		}
		else throw std::runtime_error("unknown CA_VSTAGE_CASE");
		Upload(backend, scheduler.get(), 0, sizes);
	}
}
