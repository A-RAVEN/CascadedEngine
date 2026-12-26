namespace graph_blocks_test
{
	using graph_allocation_test::Require;

	std::array<unsigned, 6> ReadCase()
	{
		auto const text = EnvTextA("CASCADED_BLOCK_CASE");
		auto const* cursor = text.data();
		auto const* end = cursor + text.size();
		std::array<unsigned, 6> values{};
		for (size_t i = 0; i < values.size(); ++i)
		{
			auto const [next, error] = std::from_chars(cursor, end, values[i]);
			bool const last = i + 1 == values.size();
			Require(error == std::errc{} && (last ? next == end : next != end && *next == ','),
				"CASCADED_BLOCK_CASE requires width,height,count,sampled,rename,mode");
			cursor = last ? next : next + 1;
		}
		Require(values[0] && values[1] && values[2] && values[3] <= 1 && values[4] <= 1 && values[5] <= 4,
			"invalid graph block parameters");
		return values;
	}

	struct LargeBuffer
	{
		static constexpr uint32_t stride = 4 * sizeof(uint32_t);
		static constexpr uint32_t perMiB = (1u << 20) / stride;
		static constexpr uint32_t count = 513u * perMiB + 1;
		static constexpr std::array<uint32_t, 6> indices{
			0, 256u * perMiB - 1, 256u * perMiB, 512u * perMiB - 1, 512u * perMiB, count - 1};
		static constexpr uint32_t samples = uint32_t(indices.size());
		CRenderBackend& backend;
		BufferHandle data{CANAME("block-large-buffer")};
		BufferHandle result{};

		void Write(GPUGraph& graph) const
		{
			graph.AllocBuffer(data, GPUBufferDescriptor::Create(count, stride));
			auto params = backend.CreateShaderStruct(CANAME("BlockWriteParams"));
			Require(bool(params), "missing BlockWriteParams");
			params->SetBuffer(CANAME("destination"), data);
			ShaderStructDic blocks;
			blocks[CANAME("blockWrite")] = params;
			auto batch = ComputeBatch::New(false);
			batch.Dispatch({CAPATH("Shaders/Test/TestBlockWrite")}, "writeBlockSamples", samples, 1, 1, blocks);
			graph.Comp(batch);
		}

		void Read(GPUGraph& graph)
		{
			auto output = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(samples, stride),
				EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess | EBufferUsage::eDataSrc);
			Require(bool(output), "could not allocate block readback witness");
			result = BufferHandle(output);
			auto params = backend.CreateShaderStruct(CANAME("BlockReadParams"));
			Require(bool(params), "missing BlockReadParams");
			params->SetBuffer(CANAME("source"), data);
			params->SetBuffer(CANAME("result"), result);
			ShaderStructDic blocks;
			blocks[CANAME("blockRead")] = params;
			auto batch = ComputeBatch::New(false);
			batch.Dispatch({CAPATH("Shaders/Test/TestBlockRead")}, "readBlockSamples", samples, 1, 1, blocks);
			graph.Comp(batch);
		}

		void Verify() const
		{
			std::array<uint32_t, samples * 4> actual{};
			auto token = backend.Readback(result,
				std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), actual.size() * sizeof(uint32_t)));
			Require(bool(token), "block witness readback rejected");
			token->Wait();
			Require(token->IsReady(), "block witness readback incomplete");
			for (uint32_t i = 0; i < samples; ++i)
			{
				auto const index = indices[i];
				auto const* words = actual.data() + i * 4;
				std::cout << "[block-test] index=" << index << " x=" << words[0] << " y=" << words[1]
					<< " z=" << words[2] << " w=" << words[3] << std::endl;
				Require(words[0] == index && words[1] == ~index && words[2] == (index ^ 0x93c5f701u) &&
					words[3] == 0x51200001u + i, "unexpected uint4 at element " + std::to_string(index));
			}
			std::cout << "[block-test] bufferBytes=" << count * stride << " bufferWords=" << actual.size() << std::endl;
		}
	};
}

void TestGraphBlocks(TestContext& ctx)
{
	using namespace graph_allocation_test;
	auto const [width, height, count, sampled, rename, mode] = graph_blocks_test::ReadCase();
	bool const vk = ctx.backendName == "vulkan";
	Require(vk || ctx.backendName == "d3d12", "expected Vulkan or D3D12");
	Require(vk || mode != 3, "dedicated image injection requires Vulkan");
	std::cout << "[block-test] width=" << width << " height=" << height << " count=" << count
		<< " sampled=" << sampled << " rename=" << rename << " mode=" << mode << std::endl;
#ifdef CA_SHADER_LIFETIME_PROBES
	auto module = GetModuleHandleA(vk ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
	auto probe = reinterpret_cast<bool(*)(unsigned) noexcept>(GetProcAddress(module, "GraphBlockProbe"));
	Require(probe != nullptr, "missing graph block probe");
#else
	Require(mode == 0 || mode == 4, "controlled graph blocks require lifetime probes");
#endif
	auto scheduler = ctx.pThreadManager->NewScheduler();
	Fixture fixture{ctx, *ctx.pGPUBackend, scheduler.get()};
	auto graph = castl::make_shared<GPUGraph>();
	// Keep the buffer alive across both raster rounds and any sampling suffix.
	graph_blocks_test::LargeBuffer buffer{fixture.backend};
	if (mode == 4) buffer.Write(*graph);
	auto outputs = fixture.AddColor(graph, width, height, ETextureFormat::E_R32G32B32A32_SFLOAT,
		count, sampled != 0, rename != 0);
	if (mode == 4) buffer.Read(*graph);
	auto run = [&](unsigned control, GraphError expected) {
		std::cout << "[block-test] begin=" << control << std::endl;
#ifdef CA_SHADER_LIFETIME_PROBES
		Require(probe(control), "graph block classification mismatch");
#endif
		fixture.Submit(graph, expected, 0, true);
		if (expected == GraphError::None)
		{
			fixture.CheckColor(outputs);
			if (mode == 4) buffer.Verify();
		}
		std::cout << "[block-test] end=" << control << std::endl;
	};
	if (mode == 1 || mode == 2)
		run(mode, vk ? GraphError::Recording : GraphError::Acquire);
	run(mode == 3 ? 3 : 0, GraphError::None);
}
