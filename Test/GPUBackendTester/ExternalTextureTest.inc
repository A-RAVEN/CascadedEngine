	void TestExternalTextureTransfer(TestContext& ctx)
	{
		auto require = [](bool ok, std::string const& detail) {
			if (!ok) throw std::runtime_error("TestExternalTextureTransfer: " + detail);
		};
		auto checkHr = [&](HRESULT status, char const* operation) {
			require(SUCCEEDED(status), std::string(operation) + " HRESULT=" + std::to_string(static_cast<uint32_t>(status)));
		};
		require(!GetModuleHandleW(L"CefWebView.dll") && !GetModuleHandleW(L"libcef.dll"),
			"standalone texture test unexpectedly loaded a browser module");
		std::cout << "[external-texture] browser modules absent" << std::endl;
		auto& backend = *ctx.pGPUBackend;
		gpu_memory_test::Sample(backend, "external.baseline");
		auto info = QueryExternalTextures(backend);
		std::cout << "[external-texture] supported=" << info.supported << " vendor=" << info.vendorId
			<< " device=" << info.deviceId << " luid=" << info.adapterLuid << std::endl;
		require(info.supported, "external texture import unavailable");
		require(info.adapterLuid != 0, "supported backend did not identify its adapter");

		winrt::com_ptr<IDXGIFactory1> factory;
		checkHr(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.put_void()), "CreateDXGIFactory1");
		winrt::com_ptr<IDXGIAdapter1> adapter;
		for (UINT index = 0;; ++index)
		{
			winrt::com_ptr<IDXGIAdapter1> candidate;
			auto hr = factory->EnumAdapters1(index, candidate.put());
			if (hr == DXGI_ERROR_NOT_FOUND) break;
			checkHr(hr, "EnumAdapters1");
			DXGI_ADAPTER_DESC1 desc{};
			checkHr(candidate->GetDesc1(&desc), "GetDesc1");
			auto const luid = (uint64_t(static_cast<uint32_t>(desc.AdapterLuid.HighPart)) << 32) | desc.AdapterLuid.LowPart;
			if (luid != info.adapterLuid) continue;
			require(desc.VendorId == info.vendorId && desc.DeviceId == info.deviceId, "selected adapter IDs do not match");
			adapter = std::move(candidate);
			break;
		}
		require(bool(adapter), "backend adapter was not enumerated by DXGI");

		winrt::com_ptr<ID3D11Device> device;
		winrt::com_ptr<ID3D11DeviceContext> context;
		checkHr(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
			nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put()), "D3D11CreateDevice");
		constexpr UINT size = 64;
		constexpr auto format = ETextureFormat::E_R8G8B8A8_UNORM;
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = desc.Height = size;
		desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
		winrt::com_ptr<ID3D11Texture2D> texture;
		checkHr(device->CreateTexture2D(&desc, nullptr, texture.put()), "CreateTexture2D external");
		struct SharedHandle
		{
			HANDLE value = nullptr;
			~SharedHandle() { if (value) CloseHandle(value); }
		} shared;
		checkHr(texture.as<IDXGIResource1>()->CreateSharedHandle(nullptr,
			DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &shared.value), "CreateSharedHandle");
		require(shared.value != nullptr, "CreateSharedHandle returned an empty handle");
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = desc.MiscFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		winrt::com_ptr<ID3D11Texture2D> staging;
		checkHr(device->CreateTexture2D(&desc, nullptr, staging.put()), "CreateTexture2D source readback");
		auto mutex = texture.as<IDXGIKeyedMutex>();
		auto pattern = [=](uint8_t seed) {
			std::vector<uint8_t> bytes(size * size * 4);
			for (UINT y = 0; y < size; ++y)
				for (UINT x = 0; x < size; ++x)
				{
					auto const index = 4 * (y * size + x);
					bytes[index] = static_cast<uint8_t>(seed + x / 8);
					bytes[index + 1] = static_cast<uint8_t>(seed + y / 8);
					bytes[index + 2] = static_cast<uint8_t>(x ^ y);
					bytes[index + 3] = seed;
				}
			return bytes;
		};
		auto writeSource = [&](uint8_t seed) {
			auto bytes = pattern(seed);
			require(mutex->AcquireSync(0, 1000) == S_OK, "D3D11 source producer could not acquire its keyed mutex");
			struct ReleaseKey
			{
				IDXGIKeyedMutex* mutex;
				~ReleaseKey() { mutex->ReleaseSync(0); }
			} release{mutex.get()};
			std::vector<uint8_t> native(bytes.size());
			context->UpdateSubresource(texture.get(), 0, nullptr, bytes.data(), size * 4, 0);
			context->CopyResource(staging.get(), texture.get());
			context->Flush();
			D3D11_MAPPED_SUBRESOURCE mapped{};
			auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			HRESULT mappedStatus;
			do
			{
				mappedStatus = context->Map(staging.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
				if (mappedStatus != DXGI_ERROR_WAS_STILL_DRAWING) break;
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			} while (std::chrono::steady_clock::now() < deadline);
			checkHr(mappedStatus, "Map actual D3D11 source bytes");
			for (UINT row = 0; row < size; ++row)
				std::memcpy(native.data() + row * size * 4, static_cast<uint8_t const*>(mapped.pData) + row * mapped.RowPitch, size * 4);
			context->Unmap(staging.get(), 0);
			require(native == bytes, "D3D11 producer did not store its expected pattern");
			return native;
		};
		ExternalTextureSource source{};
		source.handle = reinterpret_cast<uintptr_t>(shared.value);
		source.adapterLuid = info.adapterLuid;
		source.width = source.height = size;
		source.format = format;
		auto destination = backend.CreateGPUTexture(GPUTextureDescriptor::Create(size, size, format),
			ETextureAccessType::eTransferDst | ETextureAccessType::eTransferSrc | ETextureAccessType::eSampled);
		require(bool(destination), "could not allocate destination");
		ImageHandle target(destination);
		auto scheduler = ctx.pThreadManager->NewScheduler();
		auto submit = [&](castl::shared_ptr<GPUGraph> const& graph, char const* label) {
			auto result = ExecuteGraphTracked(backend, scheduler.get(), graph);
			std::cout << "[external-texture] " << label << " status=" << static_cast<int>(result.status)
				<< " error=" << static_cast<int>(result.error) << " submitted=" << result.submissions
				<< " queues=" << result.submittedMask << " completed=" << result.completedMask << std::endl;
			return result;
		};
		auto reject = [&](castl::shared_ptr<GPUGraph> const& graph, char const* label) {
			auto result = submit(graph, label);
			require(result.status == GraphStatus::Rejected && result.error == GraphError::Validation
				&& !result.submissions && result.points.Empty(), std::string(label) + " did not reject before submission");
		};
		auto readback = [&](ImageHandle const& image) {
			bool ok = false;
			auto pixels = ReadbackRGBA(ctx, image, size, size, &ok);
			require(ok, "engine texture readback failed");
			return pixels;
		};

		auto native = writeSource(75);
		auto completedGraph = castl::make_shared<GPUGraph>();
		{
			ExternalTextureBorrow borrow(source);
			auto region = castl::make_shared<TextureRegionReadback>();
			region->x = 7;
			region->y = 13;
			region->width = 41;
			region->bytes.resize(size_t(region->width) * 4);
			CopyExternalTexture(*completedGraph, borrow, target, region);
			gpu_memory_test::Sample(backend, "external.before-copy");
			require(submit(completedGraph, "pure copy").IsComplete(), "pure copy returned without completion proof");
			gpu_memory_test::Sample(backend, "external.first-copy-completed");
			require(region->ready && region->bytes.size() == region->width * 4
				&& std::equal(region->bytes.begin(), region->bytes.end(), native.begin() + (region->y * size + region->x) * 4),
				"graph region readback differs from the actual D3D11 source row");
			require(readback(target) == native, "pure copy differs from the actual D3D11 source");
			gpu_memory_test::Sample(backend, "external.readback-completed");
			reject(completedGraph, "duplicate live borrow");
		}
		gpu_memory_test::Sample(backend, "external.released");
		reject(completedGraph, "replay after return");

		auto expired = castl::make_shared<GPUGraph>();
		{
			ExternalTextureBorrow borrow(source);
			CopyExternalTexture(*expired, borrow, target);
		}
		reject(expired, "never submitted expired borrow");
		for (auto field : {0, 1, 2, 3, 4})
		{
			auto invalid = source;
			if (field == 0) ++invalid.width;
			if (field == 1) invalid.adapterLuid ^= uint64_t{1} << 63;
			if (field == 2) invalid.format = ETextureFormat::E_B8G8R8A8_UNORM;
			if (field == 3) invalid.adapterLuid = 0;
			if (field == 4) invalid.handle = 0;
			ExternalTextureBorrow borrow(invalid);
			auto graph = castl::make_shared<GPUGraph>();
			CopyExternalTexture(*graph, borrow, target);
			reject(graph, "invalid source description");
		}
		{
			auto sampled = backend.CreateGPUTexture(GPUTextureDescriptor::Create(size, size, format),
				ETextureAccessType::eSampled);
			require(bool(sampled), "missing sampled-only negative-control target");
			ExternalTextureBorrow borrow(source);
			auto graph = castl::make_shared<GPUGraph>();
			CopyExternalTexture(*graph, borrow, ImageHandle(sampled));
			reject(graph, "missing transfer destination usage");
		}
		// The destination deliberately agrees with the lie. Only inspection of
		// the actual shared resource can reject this pair.
		for (bool wrongSize : {true, false})
		{
			auto invalid = source;
			if (wrongSize) invalid.width = size / 2;
			else invalid.format = ETextureFormat::E_B8G8R8A8_UNORM;
			auto matching = backend.CreateGPUTexture(
				GPUTextureDescriptor::Create(invalid.width, size, invalid.format),
				ETextureAccessType::eTransferDst | ETextureAccessType::eSampled);
			require(bool(matching), "missing matching negative-control target");
			ExternalTextureBorrow borrow(invalid);
			auto graph = castl::make_shared<GPUGraph>();
			CopyExternalTexture(*graph, borrow, ImageHandle(matching));
			reject(graph, wrongSize ? "actual width mismatch" : "actual format mismatch");
			ExternalTextureBorrow probe(invalid);
			auto read = castl::make_shared<GPUGraph>();
			auto row = castl::make_shared<TextureRegionReadback>();
			row->width = 1;
			row->bytes.resize(4);
			CopyExternalTexture(*read, probe, ImageHandle{}, row);
			reject(read, "invalid readback-only description");
			require(!row->ready, "invalid readback marked ready");
		}
		require(readback(target) == native, "rejected transfer changed the destination");

		auto params = backend.CreateShaderStruct(CANAME("SamplingTextureData"));
		require(bool(params), "missing texture-sampling fixture");
		params->SetImage(CANAME("testTexture"), destination);
		params->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());
		struct Vertex { float position[3]; float uv[2]; };
		std::array<Vertex, 3> const vertices{{
			{{-0.5f,-0.5f,0.5f},{0,0}}, {{0.5f,-0.5f,0.5f},{0,0}}, {{0,0.5f,0.5f},{0,0}}
		}};
		auto layout = VertexInputsDescriptor::Create(sizeof(Vertex), {
			VertexAttribute::Create(offsetof(Vertex, position), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
			VertexAttribute::Create(offsetof(Vertex, uv), VertexInputFormat::eR32G32_SFloat, CANAME("TEXCOORD"))
		}, false);
		BufferHandle vertexBuffer(CANAME("ExternalTextureTransferVertices"));
		auto recordDraw = [&](GPUGraph& graph, ImageHandle const& output) {
			graph.Rast(RenderPass::New(output, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0,1,0,1)))
				.SetShaderInfo({ CAPATH("Shaders/Test/TestTriangleWithTextureSampling") })
				.SetParam(CANAME("textureData"), params)
				.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
					.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertexBuffer).Draw(3))));
		};
		auto draw = [&](ImageHandle const& output) {
			auto graph = castl::make_shared<GPUGraph>();
			graph->AllocAndUploadBuffer(vertexBuffer, vertices);
			recordDraw(*graph, output);
			return graph;
		};
		auto requireCenter = [&](ImageHandle const& image, uint8_t seed, char const* label) {
			require(CenterPixelRGBA(readback(image), size, size) == std::array<uint8_t, 4>{0,0,seed,255},
				std::string(label) + " sampled the wrong texture revision");
		};
		std::array<ImageHandle, 3> mixedOutputs{CreateCaptureRT(ctx, size, size),
			CreateCaptureRT(ctx, size, size), CreateCaptureRT(ctx, size, size)};
		writeSource(123);
		{
			ExternalTextureBorrow borrow(source);
			auto graph = castl::make_shared<GPUGraph>();
			graph->AllocAndUploadBuffer(vertexBuffer, vertices);
			graph->ScheduleData(target, pattern(31));
			recordDraw(*graph, mixedOutputs[0]);
			CopyExternalTexture(*graph, borrow, target);
			recordDraw(*graph, mixedOutputs[1]);
			graph->ScheduleData(target, pattern(207));
			recordDraw(*graph, mixedOutputs[2]);
			require(submit(graph, "upload draw copy draw upload draw").IsComplete(),
				"mixed graph returned before borrowed copy completed");
		}
		requireCenter(mixedOutputs[0], 31, "pre-copy draw");
		requireCenter(mixedOutputs[1], 123, "post-copy draw");
		requireCenter(mixedOutputs[2], 207, "post-upload draw");

		auto before = CreateCaptureRT(ctx, size, size);
		auto after = CreateCaptureRT(ctx, size, size);
		native = writeSource(172);
#ifndef NDEBUG
		using GateAction = bool (*)(CRenderBackend*, int) noexcept;
		auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
		auto gateAction = reinterpret_cast<GateAction>(GetProcAddress(module, "TestGraphQueueGate"));
		require(gateAction != nullptr, "missing native queue gate");
		struct QueueGate
		{
			CRenderBackend& backend;
			GateAction action;
			std::thread worker;
			std::atomic<bool> early{false};
			std::atomic<bool> opening{false};
			std::atomic<bool> signaled{false};
			bool armed = false;

			bool Arm(int queue)
			{
				armed = action(&backend, queue);
				if (!armed) return false;
				worker = std::thread([this] {
					auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(750);
					while (!early.load() && std::chrono::steady_clock::now() < end)
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					opening.store(true);
					signaled.store(action(&backend, 1));
				});
				return true;
			}

			bool Drain()
			{
				if (!armed) return true;
				early.store(true);
				if (worker.joinable()) worker.join();
				else if (!opening.exchange(true)) signaled.store(action(&backend, 1));
				if (!signaled.load()) return false;
				backend.WaitIdle();
				if (!action(&backend, 2)) return false;
				armed = false;
				return true;
			}

			~QueueGate() { try { Drain(); } catch (...) {} }
		};
		QueueGate readerGate{backend, gateAction};
		bool const gatedReader = readerGate.Arm(0);
#endif
		auto oldReader = ExecuteGraphDeferred(backend, scheduler.get(), draw(before));
		require(oldReader.status == GraphStatus::Success && oldReader.submissions > 0, "prior reader did not submit");
#ifndef NDEBUG
		if (gatedReader)
			require(!readerGate.opening.load() && !oldReader.points.Empty()
				&& WaitGraphPoints(backend, oldReader.points, 0) == GPUWaitStatus::Pending,
				"prior reader did not remain pending behind the graphics gate");
#endif
		{
			ExternalTextureBorrow borrow(source);
			auto graph = castl::make_shared<GPUGraph>();
			CopyExternalTexture(*graph, borrow, target);
			require(submit(graph, "same handle new borrow").IsComplete(), "fresh borrow of the same handle did not complete");
		}
#ifndef NDEBUG
		if (gatedReader)
			require(readerGate.opening.load(), "borrowed copy completed while its previous reader was held");
		require(readerGate.Drain(), "graphics gate could not safely drain");
		std::cout << "[external-texture] prior reader gate=" << gatedReader << std::endl;
#endif
		auto nextReader = ExecuteGraphDeferred(backend, scheduler.get(), draw(after));
		require(nextReader.status == GraphStatus::Success && nextReader.submissions > 0, "later reader did not submit");
		requireCenter(before, 207, "previous reader");
		requireCenter(after, 172, "later reader");
		require(readback(target) == native, "same-handle transfer differs from its new D3D11 source bytes");
		castl::weak_ptr<GPUTexture> destinationWitness;
		{
			ExternalTextureBorrow borrow(source);
			auto graph = castl::make_shared<GPUGraph>();
			auto owned = backend.CreateGPUTexture(GPUTextureDescriptor::Create(size, size, format),
				ETextureAccessType::eTransferDst);
			require(bool(owned), "could not allocate separately owned target");
			destinationWitness = owned;
			CopyExternalTexture(*graph, borrow, ImageHandle(owned));
			owned.reset();
			require(!destinationWitness.expired(), "copy recording lost its target's last strong reference");
			require(submit(graph, "last target reference").IsComplete(), "graph-owned copy target did not complete");
		}
		backend.WaitIdle();
		require(destinationWitness.expired(), "copy target survived graph destruction and idle");

#ifndef NDEBUG
		auto unrelated = castl::make_shared<GPUGraph>();
		auto computeParams = backend.CreateShaderStruct(CANAME("TestComputeBufferParams"));
		require(bool(computeParams), "missing independent compute shader parameters");
		BufferHandle scratch(CANAME("ExternalTextureGateScratch"));
		computeParams->SetBuffer(CANAME("RWVertexBuffer"), scratch);
		computeParams->SetValue(CANAME("time"), 0.0f);
		unrelated->AllocBuffer(scratch, GPUBufferDescriptor::Create(12, sizeof(float)))
			.Comp(ComputeBatch::New(true)
				.Dispatch(ComputeDispatch::Create({ CAPATH("Shaders/Test/TestComputeVertexBuffer") }, 1, 1, 1)
					.SetParam(CANAME("computeParams"), computeParams)));
		auto warm = ExecuteGraphDeferred(backend, scheduler.get(), unrelated);
		require(warm.status == GraphStatus::Success, "independent compute warmup failed");
		backend.WaitIdle();
		bool const hasCompute = warm.points.Value(EGPUQueueType::eCompute) != 0;
		QueueGate computeGate{backend, gateAction};
		if (hasCompute)
		{
			require(computeGate.Arm(3), "could not gate the independently submitted compute queue");
			auto pending = ExecuteGraphDeferred(backend, scheduler.get(), unrelated);
			require(pending.status == GraphStatus::Success && pending.points.Value(EGPUQueueType::eCompute)
				&& WaitGraphPoints(backend, pending.points, 0) == GPUWaitStatus::Pending,
				"unrelated compute graph did not submit to its held queue");
			{
				ExternalTextureBorrow borrow(source);
				auto graph = castl::make_shared<GPUGraph>();
				CopyExternalTexture(*graph, borrow, target);
				require(submit(graph, "copy alongside held compute").IsComplete(), "borrowed copy did not complete");
			}
			auto query = WaitGraphPoints(backend, pending.points, 0);
			std::cout << "[external-texture] independent gate still held=" << !computeGate.opening.load()
				<< " computeQuery=" << static_cast<int>(query) << std::endl;
			require(!computeGate.opening.load() && query == GPUWaitStatus::Pending,
				"borrowed copy waited for an unrelated compute graph");
			require(computeGate.Drain(), "compute gate could not safely drain");
			require(readback(target) == native, "independent-queue copy has wrong pixels");
		}
		else
		{
			std::cout << "[external-texture] independent compute unavailable; gated independence check skipped" << std::endl;
		}
		if (EnvTextA("CASCADED_TEST_FAIL_EXTERNAL_COPY") == "wait")
		{
			auto row = castl::make_shared<TextureRegionReadback>();
			row->width = 1;
			row->bytes.resize(4);
			{
				ExternalTextureBorrow borrow(source);
				auto graph = castl::make_shared<GPUGraph>();
				CopyExternalTexture(*graph, borrow, target, row);
				require(gateAction(&backend, 4), "cannot arm graph wait failure");
				auto failed = submit(graph, "copy after real dispatch with injected wait failure");
				require(failed.status == GraphStatus::Partial && failed.error == GraphError::Wait
					&& failed.submissions && !failed.points.Empty() && !row->ready,
					"wait failure lost submission evidence or published an unverified result");
				require(WaitGraphPoints(backend, failed.points, 0) == GPUWaitStatus::Complete,
					"borrow returned before recovery confirmed actual completion");
			}
			writeSource(221);
			ExternalTextureBorrow retryBorrow(source);
			auto retry = castl::make_shared<GPUGraph>();
			CopyExternalTexture(*retry, retryBorrow, target);
			auto blocked = submit(retry, "fresh borrow after wait failure");
			require(blocked.Failed() && !blocked.submissions && blocked.points.Empty(),
				"backend reused work after a failed wait");
		}
		if (ctx.backendName == "d3d12" && EnvTextA("CASCADED_TEST_FAIL_EXTERNAL_COPY") == "1")
		{
			auto arm = reinterpret_cast<void (*)()>(GetProcAddress(module, "FailNextGraphHandoffForTest"));
			require(arm != nullptr, "missing D3D12 graph signal failure injection");
			auto graph = castl::make_shared<GPUGraph>();
			{
				ExternalTextureBorrow borrow(source);
				CopyExternalTexture(*graph, borrow, target);
				arm();
				auto failed = submit(graph, "copy after real dispatch with injected signal failure");
				require(failed.status == GraphStatus::Partial && failed.error == GraphError::Signal
					&& failed.submissions > 0 && (failed.submittedMask & ~failed.signaledMask) != 0,
					"copy failure lost its submitted prefix or fabricated its signal");
			}
			// Reuse the native source immediately after the borrow is returned.
			writeSource(221);
			ExternalTextureBorrow retryBorrow(source);
			auto retry = castl::make_shared<GPUGraph>();
			CopyExternalTexture(*retry, retryBorrow, target);
			auto blocked = submit(retry, "fresh borrow after signal failure");
			require(blocked.Failed() && !blocked.submissions && blocked.points.Empty(),
				"backend replayed or reused quarantined copy work");
		}
		if (ctx.backendName == "vulkan" && EnvTextA("CASCADED_TEST_FAIL_EXTERNAL_COPY") == "1")
		{
			require(hasCompute, "Vulkan handoff failure needs an independent compute queue");
			auto arm = reinterpret_cast<void (*)()>(GetProcAddress(module, "FailNextGraphHandoffForTest"));
			require(arm != nullptr, "missing Vulkan graph handoff injection");
			auto buffer = backend.CreateGPUBuffer(EBufferUsage::eUnorderedAccess | EBufferUsage::eStructuredBuffer
				| EBufferUsage::eDataDst, 12, sizeof(float));
			require(bool(buffer), "missing handoff vertex buffer");
			auto producer = castl::make_shared<GPUGraph>();
			computeParams->SetBuffer(CANAME("RWVertexBuffer"), buffer);
			producer->Comp(ComputeBatch::New(true)
				.Dispatch(ComputeDispatch::Create({ CAPATH("Shaders/Test/TestComputeVertexBuffer") }, 1, 1, 1)
					.SetParam(CANAME("computeParams"), computeParams)));
			auto first = ExecuteGraphDeferred(backend, scheduler.get(), producer);
			auto const compute = EGPUQueueType::eCompute;
			require(first.status == GraphStatus::Success && first.points.Value(compute),
				"handoff producer did not submit to compute");
			{
				ExternalTextureBorrow borrow(source);
				auto graph = castl::make_shared<GPUGraph>();
				CopyExternalTexture(*graph, borrow, target);
				std::array<float, 12> const replacement{};
				graph->ScheduleData(BufferHandle(buffer), replacement);
				// The merged path prepares the ownership release before submitting
				// any direct commands. Split just this test to exercise a real,
				// already accepted copy before the later handoff fails.
				using SetBatchMode = void (*)(bool);
				auto split = reinterpret_cast<SetBatchMode>(GetProcAddress(module, "SetBatchSubmissionControl"));
				require(split != nullptr, "missing Vulkan batch submission control");
				struct RestoreBatchMode
				{
					SetBatchMode set;
					~RestoreBatchMode() { set(false); }
				} restore{split};
				split(true);
				arm();
				auto failed = submit(graph, "borrowed graph after injected Vulkan ownership handoff");
				require(failed.status == GraphStatus::Partial && failed.error == GraphError::Submit
					&& failed.points.Value(EGPUQueueType::eDirect)
					&& failed.points.Value(compute) > first.points.Value(compute),
					"borrowed graph lost the real copy and Vulkan ownership release prefix");
			}
			writeSource(221);
			ExternalTextureBorrow retryBorrow(source);
			auto retry = castl::make_shared<GPUGraph>();
			CopyExternalTexture(*retry, retryBorrow, target);
			auto blocked = submit(retry, "fresh borrow after incomplete ownership handoff");
			require(blocked.Failed() && !blocked.submissions && blocked.points.Empty(),
				"backend replayed or reused a partially submitted handoff");
		}
#endif
		std::cout << "[external-texture] pixels, scoped borrows, and graph ordering verified" << std::endl;
	}
