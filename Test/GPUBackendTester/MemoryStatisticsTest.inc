	class MemoryGraphObservation
	{
		struct Metric { uint64_t count = 0, ns = 0; };
		static constexpr std::array<std::string_view, 12> names{
			"dispatch", "queueWait", "batchWait", "contextWait", "slotWait", "drainWait", "idleWait", "idle",
			"deferredSubmit", "record", "allocatorReset", "aliasBoundary"
		};
		std::array<Metric, names.size()> metrics{};
		graph_probe::Install install = nullptr;
		inline static thread_local MemoryGraphObservation* active = nullptr;

		static void Record(char const* stage, int64_t start, int64_t end, void const*) noexcept
		{
			auto const found = std::find(names.begin(), names.end(), std::string_view(stage));
			if (found == names.end()) return;
			auto& metric = active->metrics[found - names.begin()];
			++metric.count;
			metric.ns += static_cast<uint64_t>(end - start);
		}

	public:
		explicit MemoryGraphObservation(TestContext& ctx)
		{
			auto const report = std::getenv("CASCADED_GPU_MEMORY_REPORT");
			if (!report || !*report) return;
			auto const module = GetModuleHandleA(ctx.backendName == "vulkan" ?
				"VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
			install = reinterpret_cast<graph_probe::Install>(GetProcAddress(module, "InstallGraphSubmissionProbe"));
			if (!install) throw std::runtime_error("missing GPU memory test submission probe");
		}

		template<class Work>
		decltype(auto) Observe(Work&& work)
		{
			if (!install) return std::forward<Work>(work)();
			struct ClearProbe
			{
				graph_probe::Install install;
				~ClearProbe() { install(nullptr); active = nullptr; }
			} clear{install};
			active = this;
			install(Record);
			return std::forward<Work>(work)();
		}

		void Print(std::string_view phase) const
		{
			if (!install) return;
			std::cout << "[gpu-memory-graph] phase=" << phase;
			for (size_t i = 0; i < names.size(); ++i)
				std::cout << ' ' << names[i] << '=' << metrics[i].count << ' ' << names[i] << "Ns=" << metrics[i].ns;
			std::cout << std::endl;
		}
	};

	class MemoryStatisticsGraphFixture
	{
		struct Vertex { float xyz[3]; float uv[2]; };
		std::array<Vertex, 3> const vertices{{
			{{-1,-1,0.5f},{0,0}}, {{3,-1,0.5f},{0,0}}, {{-1,3,0.5f},{0,0}}
		}};
		VertexInputsDescriptor const layout = VertexInputsDescriptor::Create(sizeof(Vertex), {
			VertexAttribute::Create(offsetof(Vertex, xyz), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(Vertex, uv), VertexInputFormat::eR32G32_SFloat, CANAME("TEXCOORD")) }, false);
		BufferHandle const vertexBuffer{CANAME("MemoryStatisticsVertices")};
		TestContext& ctx;
		char const* testName;

	public:
		static constexpr uint32_t size = 64;
		static constexpr auto format = ETextureFormat::E_R8G8B8A8_UNORM;
		static constexpr size_t imageCount = 4;
		using AliasOutputs = std::array<ImageHandle, imageCount>;

		// The blit preserves red and scales green and blue by 0.1 on every pass.
		static constexpr std::array<std::array<uint8_t, 4>, imageCount> aliasPixels{{
			{197, 22, 16, 255}, {197, 2, 2, 255}, {197, 0, 0, 255}, {197, 0, 0, 255}
		}};

		MemoryStatisticsGraphFixture(TestContext& ctx, char const* testName) : ctx(ctx), testName(testName) {}

		void Require(bool pass, std::string const& detail) const
		{
			if (!pass) throw std::runtime_error(std::string(testName) + ": " + detail);
		}

		castl::shared_ptr<GPUGraph> MakeGraph() const
		{
			auto graph = castl::make_shared<GPUGraph>();
			graph->AllocAndUploadBuffer(vertexBuffer, vertices);
			return graph;
		}

		void Draw(GPUGraph& graph, ImageHandle const& src, ImageHandle const& dst,
			GPUTextureView const& view, cacore::PathHash const& shader) const
		{
			auto params = ctx.pGPUBackend->CreateShaderStruct(CANAME("SamplingTextureData"));
			Require(bool(params), "missing offscreen sampling shader parameters");
			params->SetImage(CANAME("testTexture"), src, view);
			params->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());
			graph.Rast(RenderPass::New(dst, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,1,0,1)))
				.SetShaderInfo({ shader })
				.SetParam(CANAME("textureData"), params)
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertexBuffer).Draw(vertices.size()))));
		}

		castl::shared_ptr<GPUGraph> MakeAliasGraph(AliasOutputs const& outputs) const
		{
			// The blit dependencies keep each intermediate live for two batches. Images
			// two hops apart can overlap in memory, and each has its own readback target.
			std::array<ImageHandle, imageCount> const localImages{ImageHandle(CANAME("MemoryAlias0")),
				ImageHandle(CANAME("MemoryAlias1")), ImageHandle(CANAME("MemoryAlias2")), ImageHandle(CANAME("MemoryAlias3"))};
			auto graph = MakeGraph();
			for (auto const& image : localImages)
				graph->AllocImage(image, GPUTextureDescriptor::Create(size, size, format));
			graph->Rast(RenderPass::New(localImages[0], AttachmentConfig::Clear(
				GraphicsClearValue::ClearColor(197 / 255.f, 220 / 255.f, 160 / 255.f, 1))));
			auto const view = GPUTextureView::CreateDefaultForRenderTarget();
			auto const blit = CAPATH("Shaders/Test/TestBlitToScreenPass");
			for (size_t i = 0; i < localImages.size(); ++i)
			{
				Draw(*graph, localImages[i], outputs[i], view, blit);
				if (i + 1 < localImages.size()) Draw(*graph, localImages[i], localImages[i + 1], view, blit);
			}
			return graph;
		}

		void VerifyPixels(ImageHandle const& image, std::array<uint8_t, 4> const& expected, std::string const& label) const
		{
			bool ok = false;
			auto const rgba = ReadbackRGBA(ctx, image, size, size, &ok);
			Require(ok && rgba.size() == GetImageByteSize(size, size, format), label + " readback failed");
			for (size_t i = 0; i < rgba.size(); i += expected.size())
				if (!std::equal(expected.begin(), expected.end(), rgba.begin() + i))
					throw std::runtime_error(label + " mismatch at pixel " + std::to_string(i / expected.size()));
		}
	};

	void TestGPUMemoryStatistics(TestContext& ctx)
	{
		auto& backend = *ctx.pGPUBackend;
		auto const require = [](bool pass, std::string const& detail) {
			if (!pass) throw std::runtime_error("TestGPUMemoryStatistics: " + detail);
		};
		auto const compareDirectBuffers = [&](size_t objects, uint64_t elements, std::string const& name) {
			constexpr auto usage = EBufferUsage::eStructuredBuffer | EBufferUsage::eDataDst | EBufferUsage::eDataSrc;
			auto const desc = GPUBufferDescriptor::Create(elements, 4);
			gpu_memory_test::Sample(backend, name + ".baseline");
			std::vector<castl::shared_ptr<GPUBuffer>> buffers;
			std::set<GPUBuffer const*> identities;
			buffers.reserve(objects);
			for (size_t i = 0; i < objects; ++i)
			{
				auto buffer = backend.CreateGPUBuffer(desc, usage);
				require(buffer && buffer->GetDescriptor() == desc && ResourceOwnership(*buffer).Usage() == usage,
					name + " buffer descriptor or usage changed at index " + std::to_string(i));
				require(identities.insert(buffer.get()).second, name + " returned a duplicate buffer object");
				buffers.push_back(std::move(buffer));
			}
			require(buffers.size() == objects && desc.SizeInByte() * objects == 80000,
				name + " did not hold the expected 80,000 requested bytes");
			gpu_memory_test::Sample(backend, name + ".held");
			gpu_memory_test::Sample(backend, name + ".summary", false);
			castl::weak_ptr<GPUBuffer> last(buffers.back());
			buffers.clear();
			require(last.expired(), name + " buffer remains held after caller release");
			gpu_memory_test::Sample(backend, name + ".released");
			backend.WaitIdle();
			gpu_memory_test::Sample(backend, name + ".drained");
		};
		compareDirectBuffers(1000, 20, "small");
		compareDirectBuffers(1, 20000, "large");

		MemoryStatisticsGraphFixture const fixture(ctx, "TestGPUMemoryStatistics");
		constexpr auto size = MemoryStatisticsGraphFixture::size;
		constexpr auto format = MemoryStatisticsGraphFixture::format;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto const submit = [&](castl::shared_ptr<GPUGraph> const& graph, std::string const& label) {
			auto const result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			require(result.status == GraphStatus::Success && result.submissions && !result.presentAttempts
				&& (!result.points.Empty() || result.IsComplete()),
				label + " did not submit offscreen work");
			return result;
		};

		{
			MemoryStatisticsGraphFixture::AliasOutputs outputs;
			for (auto& output : outputs) output = CreateCaptureRT(ctx, size, size);
			gpu_memory_test::Sample(backend, "alias.baseline");
			auto graph = fixture.MakeAliasGraph(outputs);
			MemoryGraphObservation observation(ctx);
			auto const result = observation.Observe([&] { return submit(graph, "alias graph"); });
			observation.Print("alias.submitted");
			gpu_memory_test::Sample(backend, "alias.submitted");
			graph.reset();
			require(WaitGraphPoints(backend, result.points, 10'000'000'000ull) == GPUWaitStatus::Complete,
				"alias graph completion failed");
			gpu_memory_test::Sample(backend, "alias.completed");
			for (size_t i = 0; i < outputs.size(); ++i)
				fixture.VerifyPixels(outputs[i], fixture.aliasPixels[i], "alias output " + std::to_string(i));
			backend.WaitIdle();
			gpu_memory_test::Sample(backend, "alias.drained");
			std::cout << "[gpu-memory] alias outputs=4 all pixels verified" << std::endl;
		}

		{
			std::array<ImageHandle, 2> outputs{CreateCaptureRT(ctx, size, size), CreateCaptureRT(ctx, size, size)};
			gpu_memory_test::Sample(backend, "shared.baseline");
			auto texture = backend.CreateGPUTexture(GPUTextureDescriptor::Create(size, size, format),
				ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
			require(bool(texture), "missing shared texture");
			castl::weak_ptr<GPUTexture> witness(texture);
			gpu_memory_test::Sample(backend, "shared.held");
			std::array<uint8_t, 2> const expected{73, 201};
			GPUCompletionSet completion;
			bool lastSubmissionDeferred = false;
			for (size_t i = 0; i < outputs.size(); ++i)
			{
				auto graph = fixture.MakeGraph();
				ImageHandle const src(texture);
				std::vector<uint8_t> data(static_cast<size_t>(GetImageByteSize(size, size, format)), 11);
				for (size_t offset = i ? 0 : 3; offset < data.size(); offset += 4) data[offset] = expected[i];
				graph->ScheduleData(src, data);
				auto const swizzle = i ? GPUTextureSwizzle::SingleChannel(EColorChannel::eR) : GPUTextureSwizzle::Create();
				fixture.Draw(*graph, src, outputs[i], GPUTextureView::CreateDefaultForSampling(format, swizzle),
					CAPATH("Shaders/Test/TestTriangleWithTextureSampling"));
				auto const result = submit(graph, "shared texture graph " + std::to_string(i));
				completion.Merge(result.points);
				lastSubmissionDeferred = result.deferred;
				gpu_memory_test::Sample(backend, i ? "shared.second-submitted" : "shared.first-submitted");
			}
			texture.reset();
			gpu_memory_test::Sample(backend, "shared.released");
			if (lastSubmissionDeferred)
				require(!witness.expired(), "deferred graph lost its shared texture before collection");
			require(WaitGraphPoints(backend, completion, 10'000'000'000ull) == GPUWaitStatus::Complete,
				"shared graph completion failed");
			gpu_memory_test::Sample(backend, "shared.completed");
			backend.WaitIdle();
			require(witness.expired(), "shared texture remained retained after drain");
			gpu_memory_test::Sample(backend, "shared.drained");
			for (size_t i = 0; i < outputs.size(); ++i)
				fixture.VerifyPixels(outputs[i], {0, 0, expected[i], 255}, "shared texture view " + std::to_string(i));
			std::cout << "[gpu-memory] shared texture outputs=2 all pixels verified" << std::endl;
		}
	}

	void TestVulkanPlacement(TestContext& ctx)
	{
		MemoryStatisticsGraphFixture const fixture(ctx, "TestVulkanPlacement");
		fixture.Require(ctx.backendName == "vulkan", "requires the Vulkan backend");
		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto const configured = std::getenv("CASCADED_VK_PLACEMENT");
		std::string_view const mode = configured && *configured ? configured : "normal";
		constexpr std::array<std::string_view, 6> modes{"normal", "create", "commit", "standalone", "virtual", "bind"};
		fixture.Require(std::find(modes.begin(), modes.end(), mode) != modes.end(),
			"CASCADED_VK_PLACEMENT must be normal, create, commit, standalone, virtual or bind");
		if (mode != "normal")
		{
			bool available = false;
#if defined(CA_SHADER_LIFETIME_PROBES)
			auto const* trace = std::getenv("CASCADED_GS_TRACE");
			available = trace && std::string_view(trace) == "1";
#endif
			if (!available)
			{
				std::snprintf(g_errorDetail, sizeof(g_errorDetail),
					"TestVulkanPlacement: controlled mode requires lifetime probes and CASCADED_GS_TRACE=1");
				throw std::runtime_error("VK_PROBE_OFF");
			}
		}

		for (size_t graphIndex : {1u, 2u})
		{
			auto const label = "placement." + std::to_string(graphIndex);
			bool const expectFailure = graphIndex == 1 && (mode == "virtual" || mode == "bind");
			MemoryStatisticsGraphFixture::AliasOutputs outputs;
			for (auto& output : outputs)
			{
				output = CreateCaptureRT(ctx, fixture.size, fixture.size);
				fixture.Require(bool(output.GetExternalManagedTexture()), label + " could not create an external output");
			}

			gpu_memory_test::Sample(backend, label + ".baseline");
			auto graph = fixture.MakeAliasGraph(outputs);
			auto const result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			auto const status = " status=" + std::to_string(int(result.status))
				+ " error=" + std::to_string(int(result.error)) + " submits=" + std::to_string(result.submissions);
			gpu_memory_test::Sample(backend, label + (result.status == GraphStatus::Success ? ".submitted" : ".failed"));
			graph.reset();

			fixture.Require(!result.presentAttempts && !result.presentSuccesses, label + " attempted presentation" + status);
			size_t verifiedOutputs = 0;
			if (expectFailure)
			{
				fixture.Require(result.status == GraphStatus::Failed && result.error == GraphError::Recording
					&& !result.submissions && result.points.Empty() && !result.submittedMask
					&& !result.signaledMask && !result.completedMask, label + " did not abort before submission" + status);
			}
			else
			{
				fixture.Require(result.status == GraphStatus::Success && result.error == GraphError::None
					&& result.submissions == 1 && (!result.points.Empty() || result.IsComplete()),
					label + " did not submit the offscreen graph" + status);
				fixture.Require(WaitGraphPoints(backend, result.points, 10'000'000'000ull) == GPUWaitStatus::Complete,
					label + " graph completion failed");
				for (size_t i = 0; i < outputs.size(); ++i)
				{
					fixture.VerifyPixels(outputs[i], fixture.aliasPixels[i], label + " output " + std::to_string(i));
					++verifiedOutputs;
					std::cout << "[placement-pixels] graph=" << graphIndex << " output=" << i
						<< " pixels=" << fixture.size * fixture.size << std::endl;
				}
			}
			backend.WaitIdle();
			gpu_memory_test::Sample(backend, label + ".drained");
			std::cout << "[placement] graph=" << graphIndex << status << " pixels=" << verifiedOutputs << std::endl;
		}
	}

	void TestGPUMemoryUploads(TestContext& ctx)
	{
		if (ctx.backendName == "vulkan") std::cout << "[gpu-memory] vulkanStagingFormat=2" << std::endl;
		auto& backend = *ctx.pGPUBackend;
		auto const require = [](bool pass, std::string const& detail) {
			if (!pass) throw std::runtime_error("TestGPUMemoryUploads: " + detail);
		};
		auto const configured = std::getenv("CASCADED_GPU_MEMORY_WRITES");
		std::string_view const countText = configured && *configured ? configured : "1000";
		constexpr std::array counts{31u, 32u, 33u, 64u, 100u, 1000u};
		auto const match = std::find_if(counts.begin(), counts.end(), [&](auto n) { return countText == std::to_string(n); });
		require(match != counts.end(), "CASCADED_GPU_MEMORY_WRITES must be 31, 32, 33, 64, 100 or 1000");
		auto const writes = *match;
		constexpr size_t writeBytes = 80;
		constexpr size_t maxCycles = 8;

		auto const baseline = gpu_memory_test::Sample(backend, "uploads.baseline", false);
		bool const collectCycles = baseline.status == gpu_memory::Status::Ready;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto destination = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(writes * (writeBytes / 4), 4),
			EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer);
		require(bool(destination), "could not create upload destination");
		BufferHandle const target(destination);
		uint64_t coldSlot = 0;
		uint64_t lastSequence = 0;
		bool reusedColdSlot = false;
		for (size_t cycle = 0; cycle < maxCycles && !reusedColdSlot; ++cycle)
		{
			auto const phase = "uploads." + std::to_string(cycle);
			std::vector<uint8_t> expected(writes * writeBytes);
			for (size_t i = 0; i < writes; ++i)
			{
				auto const offset = writeBytes * i;
				for (size_t byte = 0; byte < writeBytes; ++byte)
					expected[offset + byte] = static_cast<uint8_t>(13 * i + 59 * cycle + 31 * byte);
				// Two index bytes and the cycle byte distinguish every write, even after wraparound in the payload.
				expected[offset] = static_cast<uint8_t>(i);
				expected[offset + 1] = static_cast<uint8_t>(i >> 8);
				expected[offset + 2] = static_cast<uint8_t>(cycle);
			}
			std::vector<uint8_t> source(expected);
			auto graph = castl::make_shared<GPUGraph>();
			for (size_t i = 0; i < writes; ++i)
			{
				auto const offset = writeBytes * i;
				graph->ScheduleData(target, source.data() + offset, writeBytes, offset, false);
			}
			MemoryGraphObservation observation(ctx);
			auto const result = observation.Observe([&] { return ExecuteGraphDeferred(backend, scheduler.get(), graph); });
			observation.Print(phase + ".submitted");
			require(result.status == GraphStatus::Success && result.submissions && !result.presentAttempts
				&& (!result.points.Empty() || result.IsComplete()),
				phase + " did not submit offscreen uploads");
			auto const submitted = gpu_memory_test::Sample(backend, phase + ".submitted");
			graph.reset();
			std::fill(source.begin(), source.end(), 0xFA);
			std::vector<uint8_t>().swap(source);
			gpu_memory_test::Sample(backend, phase + ".released");
			// Fence completion does not collect the context. Readback follows both snapshots.
			auto const waitStarted = graph_probe::Now();
			auto const waitStatus = WaitGraphPoints(backend, result.points, 10'000'000'000ull);
			auto const completionWaitNs = graph_probe::Now() - waitStarted;
			require(waitStatus == GPUWaitStatus::Complete, phase + " GPU completion failed");
			gpu_memory_test::Sample(backend, phase + ".completed");
			std::vector<uint8_t> actual(expected.size());
			gpu_memory_test::Sample(backend, phase + ".before-readback");
			auto token = backend.Readback(target, actual);
			require(bool(token), phase + " readback rejected");
			token->Wait();
			require(token->IsReady(), phase + " readback failed");
			if (auto const mismatch = std::mismatch(expected.begin(), expected.end(), actual.begin()); mismatch.first != expected.end())
				throw std::runtime_error(phase + " mismatch at byte " + std::to_string(mismatch.first - expected.begin()));
			token.reset();
			uint64_t slot = 0;
			uint64_t sequence = lastSequence;
			if (collectCycles)
			{
				for (auto const& context : submitted.contexts)
					for (auto const* summary : {&context.current, &context.previous})
						if (summary->requests == writes && summary->payload == expected.size() && summary->sequence > sequence)
						{
							slot = context.slot;
							sequence = summary->sequence;
						}
				require(slot != 0, phase + " did not capture a new upload cycle");
				lastSequence = sequence;
				if (!coldSlot) coldSlot = slot;
				else reusedColdSlot = slot == coldSlot;
			}
			std::cout << "[gpu-memory] uploads cycle=" << cycle << " writes=" << writes
				<< " verifiedBytes=" << actual.size() << " slot=" << slot << " sequence=" << sequence
				<< " completionWait=1 completionWaitNs=" << completionWaitNs << std::endl;
		}
		if (collectCycles) require(reusedColdSlot, "cold upload slot was never reused");
		backend.WaitIdle();
		gpu_memory_test::Sample(backend, "uploads.drained");
	}
