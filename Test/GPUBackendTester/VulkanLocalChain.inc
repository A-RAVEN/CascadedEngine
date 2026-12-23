	void TestVulkanLocalChain(TestContext& ctx)
	{
		constexpr uint32_t words = 65536;
		constexpr uint32_t groupSize = 64;
		constexpr uint32_t increment = 17;
		auto const require = DeferredGraphTest::Require;
		require(ctx.backendName == "vulkan", "local buffer chain requires Vulkan");

		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto const desc = GPUBufferDescriptor::Create(words, sizeof(uint32_t));
		auto const allocate = [&] {
			auto buffer = backend.CreateGPUBuffer(desc, EBufferUsage::eDataSrc | EBufferUsage::eDataDst |
				EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
			require(bool(buffer), "local buffer chain external allocation failed");
			return BufferHandle(buffer);
		};
		auto const wrapper = [](BufferHandle const& handle) {
			return reinterpret_cast<uintptr_t>(handle.GetExternalManagedBuffer().get());
		};
		auto const input = allocate();
		BufferHandle const a(CANAME("VulkanLocalChainA"));
		BufferHandle const b(CANAME("VulkanLocalChainB"));
		BufferHandle const c(CANAME("VulkanLocalChainC"));
		std::array<BufferHandle, 3> const outputs{allocate(), allocate(), allocate()};
		std::vector<uint32_t> seed(words);
		for (uint32_t word = 0; word < words; ++word)
			seed[word] = 0x51000000u + 3 * word;

		auto graph = castl::make_shared<GPUGraph>();
		graph->ScheduleData(input, seed);
		for (auto const& buffer : {a, b, c})
			graph->AllocBuffer(buffer, desc);
		auto record = [&](BufferHandle const& source, BufferHandle const& target) {
			auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			require(bool(params), "missing GraphSyncParams");
			params->SetBuffer(CANAME("inputValues"), source);
			params->SetBuffer(CANAME("outputValues"), target);
			params->SetValue(CANAME("increment"), increment);
			ShaderStructDic blocks;
			blocks[CANAME("syncParams")] = params;
			auto batch = ComputeBatch::New(false);
			batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncAliasKernel", words / groupSize, 1, 1, blocks);
			graph->Comp(batch);
		};
		record(input, a);
		record(a, b);
		record(a, outputs[0]);
		record(b, c);
		record(b, outputs[1]);
		record(c, outputs[2]);

		std::cout << "[gs-local-chain] input wrapper=" << wrapper(input) << std::endl;
		auto const result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
		std::cout << "[gs-local-chain] submit status=" << int(result.status) << " error=" << int(result.error)
			<< " submissions=" << result.submissions << " deferred=" << result.deferred << std::endl;
		require(result.status == GraphStatus::Success && !result.Failed() && result.submissions &&
			!result.presentAttempts, "local buffer chain graph failed");
		if (result.deferred)
			require(!result.points.Empty(), "local buffer chain graph has no completion point");
		auto const completion = result.deferred ? WaitGraphPoints(backend, result.points, 10'000'000'000ull) :
			(result.IsComplete() ? GPUWaitStatus::Complete : GPUWaitStatus::Failed);
		std::cout << "[gs-local-chain] complete status=" << int(completion) << std::endl;
		require(completion == GPUWaitStatus::Complete, "local buffer chain graph did not complete");

		size_t totalMismatches = 0;
		std::vector<uint32_t> actual(words);
		for (size_t output = 0; output < outputs.size(); ++output)
		{
			std::fill(actual.begin(), actual.end(), 0);
			auto const name = char('A' + output);
			auto bytes = std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), words * sizeof(uint32_t));
			auto token = backend.Readback(outputs[output], bytes);
			require(bool(token), "local buffer chain readback rejected");
			token->Wait();
			require(token->IsReady(), "local buffer chain readback did not complete");
			std::ofstream raw(std::string("vk-local-chain-") + name + ".bin", std::ios::binary);
			raw.write(reinterpret_cast<char const*>(bytes.data()), bytes.size());
			raw.close();
			require(bool(raw), "local buffer chain witness capture failed");

			size_t mismatches = 0;
			auto const delta = increment * static_cast<uint32_t>(output + 2);
			for (size_t word = 0; word < words; ++word)
			{
				auto const expected = seed[word] + delta;
				if (actual[word] == expected) continue;
				if (!mismatches)
					std::cout << "[gs-local-chain] firstMismatch output=" << name << " word=" << word
						<< " expected=" << expected << " actual=" << actual[word] << '\n';
				++mismatches;
			}
			totalMismatches += mismatches;
			std::cout << "[gs-local-chain] readback output=" << name << " wrapper=" << wrapper(outputs[output])
				<< " words=" << words << " mismatches=" << mismatches << std::endl;
		}
		require(totalMismatches == 0, "local buffer chain readback mismatch");
	}
