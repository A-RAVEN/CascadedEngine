	void TestPhysicalBuffers(TestContext& ctx)
	{
		using Words = std::array<uint32_t, 4>;
		using Graph = castl::shared_ptr<GPUGraph>;
		constexpr auto direct = EGPUQueueType::eDirect;
		constexpr auto compute = EGPUQueueType::eCompute;
		constexpr uint64_t deadline = 10'000'000'000ull;
		auto const require = DeferredGraphTest::Require;
		require(ctx.backendName == "d3d12", "physical buffer probe requires D3D12");
		auto& backend = *ctx.pGPUBackend;
		auto const module = GetModuleHandleA("D3D12RenderBackend.dll");
		using Factory = bool (*)(CRenderBackend*, castl::shared_ptr<GPUBuffer>*, castl::shared_ptr<GPUBuffer>*) noexcept;
		using GateAction = bool (*)(CRenderBackend*, int) noexcept;
		auto const create = reinterpret_cast<Factory>(GetProcAddress(module, "TestPhysicalBuffersCreate"));
		auto const gateAction = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
		require(create && gateAction, "missing physical buffer probe exports");
		castl::shared_ptr<GPUBuffer> aBuffer, bBuffer;
		require(create(&backend, &aBuffer, &bBuffer) && aBuffer && bBuffer && aBuffer != bBuffer,
			"shared physical buffer factory failed");
		auto allocate = [&] {
			auto buffer = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, sizeof(uint32_t)),
				EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
			require(bool(buffer), "independent physical buffer allocation failed");
			return buffer;
		};
		auto const cBuffer = allocate();
		auto const dBuffer = allocate();
		BufferHandle const a(aBuffer), b(bBuffer), c(cBuffer), d(dBuffer);
		std::cout << "[gs-physical] objects A=" << reinterpret_cast<uintptr_t>(aBuffer.get())
			<< " B=" << reinterpret_cast<uintptr_t>(bBuffer.get())
			<< " C=" << reinterpret_cast<uintptr_t>(cBuffer.get())
			<< " D=" << reinterpret_cast<uintptr_t>(dBuffer.get()) << std::endl;

		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto make = [] { return castl::make_shared<GPUGraph>(); };
		auto params = [&](BufferHandle const& input, BufferHandle const& output, uint32_t increment) {
			auto block = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			require(bool(block), "missing GraphSyncParams");
			block->SetBuffer(CANAME("inputValues"), input);
			block->SetBuffer(CANAME("outputValues"), output);
			block->SetValue(CANAME("increment"), increment);
			return block;
		};
		auto dispatch = [&](ComputeBatch& batch, castl::shared_ptr<ShaderStruct> const& overrideBlock = {}) {
			ShaderStructDic overrides;
			if (overrideBlock) overrides[CANAME("syncParams")] = overrideBlock;
			batch.Dispatch({ CAPATH("Shaders/Test/TestGraphSync") }, "syncKernel", 4, 1, 1, overrides);
		};
		auto record = [&](GPUGraph& graph, bool async, BufferHandle const& input, BufferHandle const& output, uint32_t increment) {
			auto batch = ComputeBatch::New(async);
			batch.SetParam(CANAME("syncParams"), params(input, output, increment));
			dispatch(batch);
			graph.Comp(batch);
		};
		auto submit = [&](char const* phase, Graph const& graph, bool reject = false) {
			auto const result = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			std::cout << "[gs-physical] result=" << phase << " graph=" << reinterpret_cast<uintptr_t>(graph.get())
				<< " status=" << int(result.status) << " error=" << int(result.error)
				<< " submissions=" << result.submissions << " deferred=" << result.deferred
				<< " direct=" << result.points.Value(direct) << " compute=" << result.points.Value(compute)
				<< " submitted=" << result.submittedMask << " signaled=" << result.signaledMask
				<< " completed=" << result.completedMask << std::endl;
			require(!result.presentAttempts && !result.presentSuccesses, std::string(phase) + ": unexpected present");
			if (reject)
				require(result.status == GraphStatus::Rejected && result.error == GraphError::Validation &&
					!result.submissions && !result.submittedMask && !result.signaledMask && !result.completedMask &&
					result.points.Empty(), std::string(phase) + ": expected zero-submission Validation rejection");
			else
				require(result.status == GraphStatus::Success && result.error == GraphError::None &&
					result.submissions && result.deferred && !result.points.Empty(), std::string(phase) + ": submission failed");
			return result;
		};
		auto wait = [&](char const* phase, GPUCompletionSet const& points, uint64_t timeout, GPUWaitStatus expected) {
			require(!points.Empty(), std::string(phase) + ": completion points missing");
			auto const status = WaitGraphPoints(backend, points, timeout);
			std::cout << "[gs-physical] poll=" << phase << " status=" << int(status)
				<< " direct=" << points.Value(direct) << " compute=" << points.Value(compute) << std::endl;
			require(status == expected, std::string(phase) + ": unexpected completion status");
		};
		auto complete = [&](char const* phase, GraphSubmissionResult const& result) {
			wait(phase, result.points, deadline, GPUWaitStatus::Complete);
		};
		auto checkRead = [&](char const* phase, BufferHandle const& buffer, Words const& expected) {
			Words actual{};
			auto token = backend.Readback(buffer, std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)));
			require(bool(token), std::string(phase) + ": readback rejected");
			token->Wait();
			std::cout << "[gs-physical] readback=" << phase;
			for (auto value : actual) std::cout << ' ' << value;
			std::cout << std::endl;
			require(actual == expected, std::string(phase) + ": readback mismatch");
		};

		Words const initialA{11, 13, 17, 19}, initialB{23, 29, 31, 37};
		auto initial = make();
		initial->ScheduleData(a, initialA).ScheduleData(b, initialB);
		complete("initial", submit("initial", initial));

		std::array<uint32_t, 2> const patchA{101, 102}, patchB{201, 202};
		uint32_t const replacement = 301;
		auto patch = make();
		patch->ScheduleData(a, patchA.data(), sizeof(patchA), 8)
			.ScheduleData(b, patchB.data(), sizeof(patchB))
			.ScheduleData(a, &replacement, sizeof(replacement), 12);
		require(patch->GetDataTransfers().size() == 1, "partial writes must share one transfer pass");
		auto const patched = submit("partial", patch);
		require(patched.submissions == 1, "partial writes required extra submissions");
		complete("partial", patched);
		checkRead("partial_A", a, {11, 13, 101, 301});
		checkRead("partial_B", b, {201, 202, 31, 37});

		// Observe both consumers of the initial copy-to-SRV transition before gating Compute.
		auto prepare = make();
		record(*prepare, false, b, c, 0);
		record(*prepare, true, a, d, 0);
		complete("prepare", submit("prepare", prepare));
		auto readers = make();
		// The only cross-queue reader uses A, while the subsequent Direct copy overwrites B.
		record(*readers, false, b, c, 100);
		record(*readers, true, a, d, 1000);
		Words const overwritten{401, 402, 403, 404};
		auto overwrite = make();
		overwrite->ScheduleData(b, overwritten);

		struct ComputeGate
		{
			CRenderBackend& backend;
			GateAction action;
			std::atomic<bool> releaseRequested{false};
			std::thread watchdog;
			bool armed = false;
			bool released = false;
			bool timedOut = false;

			void Arm()
			{
				armed = action(&backend, 3);
				DeferredGraphTest::Require(armed, "could not arm Compute gate");
				auto const limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
				watchdog = std::thread([this, limit] {
					while (!releaseRequested.load() && std::chrono::steady_clock::now() < limit)
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					timedOut = !releaseRequested.load();
					released = action(&backend, 1);
				});
			}

			void Open()
			{
				releaseRequested.store(true);
				watchdog.join();
				DeferredGraphTest::Require(released && !timedOut, "Compute gate missed its release deadline");
			}

			void Close()
			{
				DeferredGraphTest::Require(action(&backend, 2), "could not destroy the completed Compute gate");
				armed = false;
			}

			~ComputeGate()
			{
				if (!armed) return;
				releaseRequested.store(true);
				if (watchdog.joinable()) watchdog.join();
				if (!released) released = action(&backend, 1);
				try
				{
					if (released) { backend.WaitIdle(); action(&backend, 2); }
				}
				catch (...) {}
			}
		} gate{backend, gateAction};
		gate.Arm();
		auto const readResult = submit("readers", readers);
		auto const overwriteResult = submit("overwrite", overwrite);
		auto queuePoints = [](GPUCompletionSet all, EGPUQueueType queue) {
			GPUCompletionSet point{all.owner, all.generation};
			point.Add({queue, all.Value(queue)});
			return point;
		};
		wait("direct_reader", queuePoints(readResult.points, direct), 2'000'000'000ull, GPUWaitStatus::Complete);
		wait("compute_reader", queuePoints(readResult.points, compute), 0, GPUWaitStatus::Pending);
		wait("direct_overwrite", queuePoints(overwriteResult.points, direct), 0, GPUWaitStatus::Pending);
		gate.Open();
		complete("readers", readResult);
		complete("overwrite", overwriteResult);
		gate.Close();
		checkRead("readers_C", c, {301, 302, 131, 137});
		checkRead("readers_D", d, {1011, 1013, 1101, 1301});
		checkRead("overwrite_B", b, overwritten);

		// The second Dispatch overrides the Pass root and makes its own read/write bindings conflict.
		auto conflict = make();
		auto rejected = ComputeBatch::New();
		rejected.SetParam(CANAME("syncParams"), params(a, c, 900));
		dispatch(rejected);
		dispatch(rejected, params(a, b, 901));
		conflict->Comp(rejected);
		submit("conflict", conflict, true);
		checkRead("rejected_A", a, {11, 13, 101, 301});
		checkRead("rejected_B", b, overwritten);
		checkRead("rejected_C", c, {301, 302, 131, 137});

		// Both overrides remove the inherited conflict. A read and B write use consecutive Dispatches.
		auto ordered = make();
		auto legal = ComputeBatch::New();
		legal.SetParam(CANAME("syncParams"), params(a, b, 999));
		dispatch(legal, params(a, c, 5));
		dispatch(legal, params(d, b, 7));
		ordered->Comp(legal);
		ImageHandle clearTarget = CreateCaptureRT(ctx, 64, 64);
		BufferHandle unused(CANAME("UnusedEmptyBatchColor"));
		auto color = backend.CreateShaderStruct(CANAME("StructuredColor"));
		require(bool(color), "missing StructuredColor");
		auto stride = color->GetBufferStride(CANAME("colorStructuredBuffer"));
		require(stride > 0, "missing StructuredColor stride");
		ordered->AllocBuffer(unused, GPUBufferDescriptor::Create(1, stride));
		color->SetBuffer(CANAME("colorStructuredBuffer"), unused);
		auto stream = VertexInputsDescriptor::Create(12, {
			VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")) }, false);
		ordered->Rast(RenderPass::New(clearTarget, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(1,0,1,1)))
			.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithStructuredBufferColor") })
			.SetParam(CANAME("structuredColorBlock"), color)
			.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), stream)));
		auto const& batches = ordered->GetRenderPasses().back().GetDrawCallBatches();
		require(batches.size() == 1 && batches.front().m_DrawCalls.empty(), "expected one empty batch");
		complete("ordered", submit("ordered", ordered));
		bool ok = false;
		auto pixels = ReadbackRGBA(ctx, clearTarget, 64, 64, &ok);
		require(ok && pixels.size() == 64 * 64 * 4, "empty draw clear readback failed");
		for (size_t i = 0; i < pixels.size(); ++i)
			require(pixels[i] == (i % 4 == 1 ? 0 : 255), "empty batch skipped attachment clear");
		std::cout << "[gs-physical] empty_batch=1 draws=0 clear_pixels=4096 rgba=255,0,255,255" << std::endl;
		checkRead("ordered_A", a, {11, 13, 101, 301});
		checkRead("ordered_C", c, {16, 18, 106, 306});
		checkRead("ordered_B", b, {1018, 1020, 1108, 1308});
	}
