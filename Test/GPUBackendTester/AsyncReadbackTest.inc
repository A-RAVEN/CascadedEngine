namespace async_readback_test
{
	using graph_allocation_test::Require;

	static void RunAsyncReadback(TestContext& ctx)
	{
		auto& backend = *ctx.pGPUBackend;
		auto scheduler = ctx.pThreadManager->NewScheduler();
		bool const vulkan = ctx.backendName == "vulkan";
		auto module = GetModuleHandleA(vulkan ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");

		constexpr uint32_t W = 64, H = 64;
		constexpr uint32_t Words = 16;
		constexpr uint64_t ImageBytes = W * H * 4ull;
		constexpr uint64_t BufBytes = Words * sizeof(uint32_t);

		auto makeTex = [&] {
			auto tex = backend.CreateGPUTexture(
				GPUTextureDescriptor::Create(W, H, ETextureFormat::E_R8G8B8A8_UNORM),
				ETextureAccessType::eRT | ETextureAccessType::eSampled | ETextureAccessType::eTransferSrc);
			Require(bool(tex), "failed to create external texture for async readback");
			return tex;
		};
		auto makeBuf = [&] {
			auto buf = backend.CreateGPUBuffer(
				GPUBufferDescriptor::Create(Words, sizeof(uint32_t)),
				EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
			Require(bool(buf), "failed to create external buffer for async readback");
			return buf;
		};
		auto submitClear = [&](ImageHandle const& target, float r, float g, float b, float a) {
			auto graph = castl::make_shared<GPUGraph>();
			graph->Rast(RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(r, g, b, a))));
			auto res = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			Require(res.status == GraphStatus::Success && res.error == GraphError::None && res.submissions > 0,
				"clear graph failed");
			return res;
		};
		auto submitUpload = [&](BufferHandle const& target, std::array<uint32_t, Words> const& data) {
			auto graph = castl::make_shared<GPUGraph>();
			graph->ScheduleData(target, data.data(), sizeof(data), 0, true);
			auto res = ExecuteGraphDeferred(backend, scheduler.get(), graph);
			Require(res.status == GraphStatus::Success && res.error == GraphError::None && res.submissions > 0,
				"upload graph failed");
			return res;
		};

		// 1. Gated queue non-blocking async submission check (when queue gate is available: Debug / probe builds)
		// Note: Vulkan's TestGraphQueueGate relies on timeline semaphores, so skip only when timeline is explicitly disabled.
		using GateAction = bool (*)(CRenderBackend*, int) noexcept;
		auto gateAction = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
		if (gateAction != nullptr && !(vulkan && EnvTextA("CASCADED_TEST_DISABLE_TIMELINE") == "1"))
		{
			auto tex = makeTex();
			auto buf = makeBuf();
			std::array<uint32_t, Words> initialWords{};
			for (uint32_t i = 0; i < Words; ++i) initialWords[i] = 1000u + i * 7u;
			auto rClear = submitClear(ImageHandle(tex), 17.0f / 255.0f, 113.0f / 255.0f, 211.0f / 255.0f, 1.0f);
			auto rUpload = submitUpload(BufferHandle(buf), initialWords);
			if (!rClear.points.Empty())
				Require(WaitGraphPoints(backend, rClear.points, 10'000'000'000ull) == GPUWaitStatus::Complete, "setup clear wait failed");
			if (!rUpload.points.Empty())
				Require(WaitGraphPoints(backend, rUpload.points, 10'000'000'000ull) == GPUWaitStatus::Complete, "setup upload wait failed");

			struct ScopedGate
			{
				CRenderBackend& backend;
				GateAction action;
				std::atomic<bool> releaseReq{false};
				std::atomic<bool> opened{false};
				std::atomic<bool> deadlineHit{false};
				bool armed = false;
				std::thread watchdog;

				void Arm()
				{
					armed = action(&backend, 0);
					Require(armed, "could not arm Direct queue gate");
					auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
					watchdog = std::thread([this, limit] {
						while (!releaseReq.load() && std::chrono::steady_clock::now() < limit)
							std::this_thread::sleep_for(std::chrono::milliseconds(1));
						deadlineHit.store(!releaseReq.load());
						opened.store(action(&backend, 1));
					});
				}
				void Open()
				{
					releaseReq.store(true);
					if (watchdog.joinable()) watchdog.join();
					Require(opened.load(), "failed to release Direct queue gate");
				}
				~ScopedGate()
				{
					if (!armed) return;
					releaseReq.store(true);
					if (watchdog.joinable()) watchdog.join();
					if (!opened.load()) opened.store(action(&backend, 1));
					try
					{
						backend.WaitIdle();
						action(&backend, 2);
					}
					catch (...) {}
				}
			};

			std::vector<uint8_t> imgDst(ImageBytes, 0xA5);
			std::vector<uint8_t> bufDst(BufBytes, 0xA5);
			std::unique_ptr<IReadbackToken> imgTok;
			std::unique_ptr<IReadbackToken> bufTok;
			bool deadlineBeforeReturn = false;
			bool imgReadyWhileGated = true;
			bool bufReadyWhileGated = true;
			bool imgUntouched = false;
			bool bufUntouched = false;
			{
				ScopedGate gate{backend, gateAction};
				gate.Arm();
				imgTok = backend.Readback(ImageHandle(tex), imgDst);
				bufTok = backend.Readback(BufferHandle(buf), bufDst);
				deadlineBeforeReturn = gate.deadlineHit.load();
				if (imgTok) imgReadyWhileGated = imgTok->IsReady();
				if (bufTok) bufReadyWhileGated = bufTok->IsReady();
				imgUntouched = std::all_of(imgDst.begin(), imgDst.end(), [](uint8_t v) { return v == 0xA5; });
				bufUntouched = std::all_of(bufDst.begin(), bufDst.end(), [](uint8_t v) { return v == 0xA5; });
				gate.Open();
			}
			Require(bool(imgTok) && bool(bufTok), "gated Readback returned null token");
			Require(!deadlineBeforeReturn, "Readback blocked synchronously on the gated GPU queue");
			Require(!imgReadyWhileGated && !bufReadyWhileGated,
				"Readback token reported IsReady()==true while GPU queue was still gated");
			Require(imgUntouched && bufUntouched,
				"Readback overwrote caller dst before queue was released / Wait() called");

			// Poll non-blocking IsReady() after gate opened
			auto pollDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			while ((!imgTok->IsReady() || !bufTok->IsReady()) && std::chrono::steady_clock::now() < pollDeadline)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			Require(imgTok->IsReady() && bufTok->IsReady(),
				"async readback tokens did not transition IsReady() to true after gate opened");

			imgTok->Wait();
			bufTok->Wait();
			Require(imgTok->IsReady() && bufTok->IsReady(), "tokens not ready after Wait()");
			auto center = CenterPixelRGBA(imgDst, W, H);
			Require(center == std::array<uint8_t, 4>{17, 113, 211, 255}, "gated image readback pixel mismatch");
			std::array<uint32_t, Words> actualWords{};
			std::memcpy(actualWords.data(), bufDst.data(), BufBytes);
			Require(actualWords == initialWords, "gated buffer readback bytes mismatch");
			// Idempotent Wait() and Reset()
			imgTok->Wait();
			bufTok->Wait();
			imgTok->Reset();
			bufTok->Reset();
			imgTok->Reset();
			bufTok->Reset();
			std::cout << "[async-readback] gated_nonblocking=PASS" << std::endl;
		}

		// 2. Overwrite-while-in-flight snapshot isolation + caller dropping source handles before Wait()
		{
			auto tex = makeTex();
			auto buf = makeBuf();
			std::array<uint32_t, Words> v1Words{}, v2Words{};
			for (uint32_t i = 0; i < Words; ++i)
			{
				v1Words[i] = 2000u + i * 13u;
				v2Words[i] = 9000u + i * 19u;
			}

			// Submit v1 without WaitIdle(), immediately issue async Readback
			submitClear(ImageHandle(tex), 20.0f / 255.0f, 40.0f / 255.0f, 200.0f / 255.0f, 1.0f);
			submitUpload(BufferHandle(buf), v1Words);

			std::vector<uint8_t> imgV1(ImageBytes, 0x33);
			std::vector<uint8_t> bufV1(BufBytes, 0x33);
			auto imgTokV1 = backend.Readback(ImageHandle(tex), imgV1);
			auto bufTokV1 = backend.Readback(BufferHandle(buf), bufV1);
			Require(bool(imgTokV1) && bool(bufTokV1), "v1 async Readback returned null");

			// Immediately submit v2 overwrites BEFORE waiting on v1 readbacks!
			submitClear(ImageHandle(tex), 240.0f / 255.0f, 10.0f / 255.0f, 10.0f / 255.0f, 1.0f);
			submitUpload(BufferHandle(buf), v2Words);

			// Ephemeral resources dropped by caller before Wait()
			auto ephTex = makeTex();
			auto ephBuf = makeBuf();
			castl::weak_ptr<GPUTexture> ephTexWeak(ephTex);
			castl::weak_ptr<GPUBuffer> ephBufWeak(ephBuf);
			std::array<uint32_t, Words> ephWords{};
			for (uint32_t i = 0; i < Words; ++i) ephWords[i] = 4400u + i;
			submitClear(ImageHandle(ephTex), 12.0f / 255.0f, 222.0f / 255.0f, 88.0f / 255.0f, 1.0f);
			submitUpload(BufferHandle(ephBuf), ephWords);

			std::vector<uint8_t> ephImgDst(ImageBytes, 0x77);
			std::vector<uint8_t> ephBufDst(BufBytes, 0x77);
			auto ephImgTok = backend.Readback(ImageHandle(ephTex), ephImgDst);
			auto ephBufTok = backend.Readback(BufferHandle(ephBuf), ephBufDst);
			Require(bool(ephImgTok) && bool(ephBufTok), "ephemeral async Readback returned null");
			ephTex.reset();
			ephBuf.reset();

			// Wait on v1 and ephemeral tokens
			imgTokV1->Wait();
			bufTokV1->Wait();
			ephImgTok->Wait();
			ephBufTok->Wait();
			Require(imgTokV1->IsReady() && bufTokV1->IsReady() && ephImgTok->IsReady() && ephBufTok->IsReady(),
				"snapshot/ephemeral tokens not ready after Wait()");

			Require(CenterPixelRGBA(imgV1, W, H) == std::array<uint8_t, 4>{20, 40, 200, 255},
				"v1 image readback was polluted by subsequent overwrite graph");
			std::array<uint32_t, Words> gotV1{};
			std::memcpy(gotV1.data(), bufV1.data(), BufBytes);
			Require(gotV1 == v1Words, "v1 buffer readback was polluted by subsequent overwrite graph");

			Require(CenterPixelRGBA(ephImgDst, W, H) == std::array<uint8_t, 4>{12, 222, 88, 255},
				"ephemeral image readback pixel mismatch");
			std::array<uint32_t, Words> gotEph{};
			std::memcpy(gotEph.data(), ephBufDst.data(), BufBytes);
			Require(gotEph == ephWords, "ephemeral buffer readback mismatch");

			ephImgTok.reset();
			ephBufTok.reset();
			backend.WaitIdle();
			Require(ephTexWeak.expired() && ephBufWeak.expired(),
				"ephemeral source resources remained retained after Wait + WaitIdle");

			// Confirm v2 overwrites took effect cleanly
			std::vector<uint8_t> imgV2(ImageBytes, 0);
			std::vector<uint8_t> bufV2(BufBytes, 0);
			auto imgTokV2 = backend.Readback(ImageHandle(tex), imgV2);
			auto bufTokV2 = backend.Readback(BufferHandle(buf), bufV2);
			Require(bool(imgTokV2) && bool(bufTokV2), "v2 Readback returned null");
			imgTokV2->Wait();
			bufTokV2->Wait();
			Require(CenterPixelRGBA(imgV2, W, H) == std::array<uint8_t, 4>{240, 10, 10, 255}, "v2 image mismatch");
			std::array<uint32_t, Words> gotV2{};
			std::memcpy(gotV2.data(), bufV2.data(), BufBytes);
			Require(gotV2 == v2Words, "v2 buffer mismatch");
			std::cout << "[async-readback] overwrite_and_ephemeral=PASS" << std::endl;
		}

		// 3. Reset() and destructor without Wait() (must drain cleanly and not corrupt/crash)
		{
			auto tex = makeTex();
			auto buf = makeBuf();
			std::array<uint32_t, Words> words{};
			words.fill(0x12345678u);
			submitClear(ImageHandle(tex), 0.25f, 0.5f, 0.75f, 1.0f);
			submitUpload(BufferHandle(buf), words);

			std::vector<uint8_t> dst1(ImageBytes, 0x5A);
			std::vector<uint8_t> dst2(BufBytes, 0x5A);
			auto t1 = backend.Readback(ImageHandle(tex), dst1);
			auto t2 = backend.Readback(BufferHandle(buf), dst2);
			Require(bool(t1) && bool(t2), "reset-without-wait Readback returned null");
			t1->Reset();
			t2->Reset();
			Require(!t1->IsReady() && !t2->IsReady(), "Reset() before Wait() must leave IsReady()==false");
			Require(std::all_of(dst1.begin(), dst1.end(), [](uint8_t v) { return v == 0x5A; }) &&
				std::all_of(dst2.begin(), dst2.end(), [](uint8_t v) { return v == 0x5A; }),
				"Reset() without Wait() unexpectedly wrote caller dst");

			// Destroy tokens directly without Wait() or Reset()
			{
				std::vector<uint8_t> dst3(ImageBytes, 0x6B);
				std::vector<uint8_t> dst4(BufBytes, 0x6B);
				auto t3 = backend.Readback(ImageHandle(tex), dst3);
				auto t4 = backend.Readback(BufferHandle(buf), dst4);
				Require(bool(t3) && bool(t4), "dtor-without-wait Readback returned null");
			}
			std::cout << "[async-readback] reset_and_dtor_without_wait=PASS" << std::endl;
		}

		// 4. Cross-queue compute write -> Readback(buffer) without CPU WaitIdle()
		{
			auto srcBuf = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, sizeof(uint32_t)),
				EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
			auto dstBuf = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, sizeof(uint32_t)),
				EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
			Require(bool(srcBuf) && bool(dstBuf), "failed to create cross-queue compute buffers");

			std::array<uint32_t, 4> const seed{11, 22, 33, 44};
			auto initGraph = castl::make_shared<GPUGraph>();
			initGraph->ScheduleData(BufferHandle(srcBuf), seed.data(), sizeof(seed), 0, true);
			auto rInit = ExecuteGraphDeferred(backend, scheduler.get(), initGraph);
			Require(rInit.status == GraphStatus::Success, "cross-queue init upload failed");

			auto params = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
			Require(bool(params), "missing GraphSyncParams");
			params->SetBuffer(CANAME("inputValues"), BufferHandle(srcBuf));
			params->SetBuffer(CANAME("outputValues"), BufferHandle(dstBuf));
			params->SetValue(CANAME("increment"), 100u);
			ShaderStructDic blocks;
			blocks[CANAME("syncParams")] = params;
			auto compGraph = castl::make_shared<GPUGraph>();
			auto batch = ComputeBatch::New(true);
			batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncKernel", 4, 1, 1, blocks);
			compGraph->Comp(batch);
			auto rComp = ExecuteGraphDeferred(backend, scheduler.get(), compGraph);
			Require(rComp.status == GraphStatus::Success, "cross-queue compute dispatch failed");

			// Vulkan device-local readback requires graphics queue ownership, so transfer ownership to Direct if Vulkan
			if (vulkan)
			{
				auto mirror = backend.CreateGPUBuffer(GPUBufferDescriptor::Create(4, sizeof(uint32_t)),
					EBufferUsage::eDataSrc | EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer | EBufferUsage::eUnorderedAccess);
				auto p2 = backend.CreateShaderStruct(CANAME("GraphSyncParams"));
				p2->SetBuffer(CANAME("inputValues"), BufferHandle(dstBuf));
				p2->SetBuffer(CANAME("outputValues"), BufferHandle(mirror));
				p2->SetValue(CANAME("increment"), 0u);
				ShaderStructDic b2;
				b2[CANAME("syncParams")] = p2;
				auto g2 = castl::make_shared<GPUGraph>();
				auto cb2 = ComputeBatch::New(false);
				cb2.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncKernel", 4, 1, 1, b2);
				g2->Comp(cb2);
				Require(ExecuteGraphDeferred(backend, scheduler.get(), g2).status == GraphStatus::Success,
					"vulkan return-to-direct transfer failed");
				dstBuf = mirror;
			}

			std::array<uint32_t, 4> actual{};
			auto tok = backend.Readback(BufferHandle(dstBuf),
				std::span<uint8_t>(reinterpret_cast<uint8_t*>(actual.data()), sizeof(actual)));
			Require(bool(tok), "cross-queue compute buffer Readback returned null");
			tok->Wait();
			Require(tok->IsReady() && actual == std::array<uint32_t, 4>{111, 122, 133, 144},
				"cross-queue compute buffer readback mismatch");
			std::cout << "[async-readback] cross_queue_compute=PASS" << std::endl;
		}

		// 5. Optional backend Release() while in-flight readback tokens are still alive (isolated shutdown submode)
		if (EnvTextA("CASCADED_ASYNC_READBACK_SHUTDOWN") == "1")
		{
			auto tex = makeTex();
			auto buf = makeBuf();
			std::array<uint32_t, Words> words{};
			words.fill(0xCAFEBABEu);
			submitClear(ImageHandle(tex), 0.1f, 0.2f, 0.3f, 1.0f);
			submitUpload(BufferHandle(buf), words);
			std::vector<uint8_t> imgDst(ImageBytes, 0xEE);
			std::vector<uint8_t> bufDst(BufBytes, 0xEE);
			auto tImg = backend.Readback(ImageHandle(tex), imgDst);
			auto tBuf = backend.Readback(BufferHandle(buf), bufDst);
			Require(bool(tImg) && bool(tBuf), "shutdown-submode Readback returned null");
			tex.reset();
			buf.reset();
			// Release backend BEFORE tokens are waited or destroyed!
			backend.Release();
			tImg->Wait();
			tBuf->Wait();
			tImg->Reset();
			tBuf->Reset();
			tImg.reset();
			tBuf.reset();
			std::cout << "[async-readback] backend_release_with_inflight_tokens=PASS" << std::endl;
		}
	}
}

void TestAsyncReadback(TestContext& ctx)
{
	async_readback_test::RunAsyncReadback(ctx);
}
