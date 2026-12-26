namespace cache_framebuffer_test
{
	using Graph = castl::shared_ptr<GPUGraph>;
	using Color = std::array<uint8_t, 4>;
	using graph_allocation_test::Require;

	Color Tint(unsigned step, unsigned slot)
	{
		// Red is unchanged by the existing sampling fixture shader.
		return {static_cast<uint8_t>(20 + (step * 37 + slot * 89) % 217), 0, 0, 255};
	}

	void Pair(GPUGraph& graph, ImageHandle const& first, ImageHandle const& second, unsigned step)
	{
		auto pass = RenderPass::New(castl::vector<ImageHandle>{first, second});
		for (unsigned i = 0; i < 2; ++i)
			pass.SetAttachmentConfig(i, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(
				Tint(step, i)[0] / 255.0f, 0.f, 0.f, 1.f)));
		graph.Rast(pass);
	}

	void Verify(graph_allocation_test::Fixture& fixture, ImageHandle const& target, unsigned w, unsigned h,
		unsigned step, unsigned slot)
	{
		auto const pixels = fixture.Read(target, w, h);
		Color const color = Tint(step, slot);
		Require(pixels.size() == size_t(w) * h * 4, "incorrect framebuffer readback extent");
		uint64_t hash = 14695981039346656037ull;
		for (size_t i = 0; i < pixels.size(); ++i)
		{
			Require(pixels[i] == color[i % 4], "framebuffer output mismatch at byte " + std::to_string(i));
			hash = (hash ^ pixels[i]) * 1099511628211ull;
		}
		std::cout << "[fb-cache] verify=" << step << " slot=" << slot << " bytes=" << pixels.size()
			<< " red=" << unsigned(color[0]) << " hash=" << hash << std::endl;
	}

	void Complete(graph_allocation_test::Fixture& f, Graph const& graph, unsigned step)
	{
		auto r = ExecuteGraphTracked(f.backend, f.scheduler, graph);
		Require(r.status == GraphStatus::Success && r.IsComplete() && !r.deferred && r.submissions
			&& !r.Failed() && !r.presentAttempts, "expected completed synchronous offscreen raster");
		std::cout << "[fb-cache] step=" << step << " graph=" << reinterpret_cast<uintptr_t>(graph.get())
			<< " submits=" << r.submissions << std::endl;
	}

	void Window(graph_allocation_test::Fixture& f)
	{
		constexpr unsigned w = 61, h = 43;
		auto a = CreateCaptureRT(f.ctx, w, h), d = CreateCaptureRT(f.ctx, w, h);
		auto external = [&](unsigned step) {
			auto graph = f.backend.CreateRecordingGraph();
			Pair(*graph, a, d, step);
			Complete(f, graph, step);
			Verify(f, a, w, h, step, 0);
			Verify(f, d, w, h, step, 1);
		};
		external(0);
		external(1);
		auto system = f.ctx.pWindowSystem;
		auto window = system->NewWindow(263, 193, "Framebuffer lifetime", false, false).lock();
		Require(bool(window), "missing native window");
		system->UpdateSystem();
		auto surface = f.backend.GetWindowHandle(window);
		Require(surface && surface->IsValid(), "missing swapchain");
		auto present = [&](unsigned step, bool capture) {
			ImageHandle back(surface);
			auto const before = surface->GetBackbufferDescriptor();
			// The rebuild happens during submission. Arm a readback only once the
			// descriptor is known to describe the generation actually presented.
			std::vector<uint8_t> pixels(capture ? GetImageByteSize(before.width, before.height, before.format) : 0, 0xb4);
			auto token = capture ? f.backend.Readback(back, pixels) : nullptr;
			Require(!capture || (token && !token->IsReady()), "missing pending swapchain readback");
			auto graph = f.backend.CreateRecordingGraph();
			uint8_t const red = uint8_t(32 + step * 29);
			graph->Rast(RenderPass::New(back, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(red/255.f, 0, 0, 1))))
				.Present(back);
			auto result = ExecuteGraphTracked(f.backend, f.scheduler, graph);
			Require(result.status == GraphStatus::Success && result.IsComplete() && !result.deferred && result.submissions &&
				result.presentAttempts == 1 && result.presentSuccesses == 1, "swapchain raster presentation");
			auto const after = surface->GetBackbufferDescriptor();
			uint64_t hash = 14695981039346656037ull;
			if (capture)
			{
				token->Wait();
				bool const bgra = after.format == ETextureFormat::E_B8G8R8A8_UNORM;
				Require(token->IsReady() && (bgra || after.format == ETextureFormat::E_R8G8B8A8_UNORM) &&
					before.width == after.width && before.height == after.height &&
					pixels.size() == size_t(after.width) * after.height * 4, "swapchain readback extent/format");
				for (size_t i = 0; i < pixels.size(); i += 4)
				{
					if (bgra) std::swap(pixels[i], pixels[i + 2]);
					Require(pixels[i] == red && !pixels[i + 1] && !pixels[i + 2] && pixels[i + 3] == 255,
						"swapchain full-image mismatch");
					for (size_t j = 0; j < 4; ++j) hash = (hash ^ pixels[i+j]) * 1099511628211ull;
				}
			}
			std::cout << "[fb-wsi] frame=" << step << " graph=" << reinterpret_cast<uintptr_t>(graph.get())
				<< " width=" << after.width << " height=" << after.height << " presents=" << result.presentSuccesses
				<< " bytes=" << pixels.size() << " red=" << unsigned(red) << " hash=" << hash << std::endl;
			return after;
		};
		auto old = present(0, true);
		int initialW = 0, initialH = 0, currentW = 0, currentH = 0;
		window->GetWindowSize(initialW, initialH);
		window->SetWindowSize(initialW + 52, initialH + 38);
		auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		do
		{
			system->UpdateSystem();
			window->GetWindowSize(currentW, currentH);
			if (currentW != initialW && currentH != initialH) break;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} while (std::chrono::steady_clock::now() < deadline);
		Require(currentW != initialW && currentH != initialH, "native resize did not take effect");
		auto now = present(1, false);
		Require(old.width != now.width && old.height != now.height, "swapchain extent did not change");
		auto checked = present(2, true);
		Require(checked.width == now.width && checked.height == now.height, "unexpected second resize");
		external(2);
		castl::weak_ptr<WindowHandle> lifetime(surface);
		surface.reset();
		Require(lifetime.expired(), "swapchain handle still owned before release check");
		window->CloseWindow();
		system->UpdateSystem();
		external(3);
	}

#ifdef CA_SHADER_LIFETIME_PROBES
	void Partial(graph_allocation_test::Fixture& f, HMODULE module, unsigned w, unsigned h)
	{
		auto arm = reinterpret_cast<void(*)()>(GetProcAddress(module, "FailAfterShaderSubmissionForTest"));
		shader_version_tests::Gate gate{f.backend,
			reinterpret_cast<shader_version_tests::Gate::Action>(GetProcAddress(module, "TestGraphQueueGate"))};
		Require(arm && gate.action, "missing accepted-prefix probe");
		auto graph = f.backend.CreateRecordingGraph();
		ImageHandle local(CANAME("FramebufferPrefixColor"));
		auto external = CreateCaptureRT(f.ctx, w, h);
		graph->AllocImage(local, GPUTextureDescriptor::Create(w, h, graph_allocation_test::rgba8));
		Pair(*graph, local, external, 1);
		auto params = f.backend.CreateShaderStruct(CANAME("GraphImageParams"));
		Require(bool(params), "missing suffix shader");
		params->SetImage(CANAME("destination"), local, GPUTextureView::Create(0, 1, 0, 1));
		auto batch = ComputeBatch::New(true);
		batch.Dispatch({CAPATH("Shaders/Test/TestGraphImage")}, "fillImage", w, h, 1, {{CANAME("imageParams"),params}});
		graph->Comp(batch);
		gate.Arm();
		arm();
		auto result = ExecuteGraphDeferred(f.backend, f.scheduler, graph);
		graph.reset();
		auto const direct = result.points.Value(EGPUQueueType::eDirect);
		Require(result.status == GraphStatus::Partial && result.error == GraphError::Submit && result.deferred
			&& result.submissions == 1 && result.submittedMask == result.signaledMask && direct
			&& !result.points.Value(EGPUQueueType::eCompute), "missing submitted raster prefix");
		Require(WaitGraphPoints(f.backend, result.points, 0) == GPUWaitStatus::Pending, "raster prefix not gated");
		std::cout << "[fb-cache] pending=1 direct=" << direct << std::endl;
		Require(gate.Open() && !gate.timedOut
			&& WaitGraphPoints(f.backend, result.points, 10'000'000'000ull) == GPUWaitStatus::Complete
			&& gate.Release(), "prefix did not finish");
		auto retry = f.backend.CreateRecordingGraph();
		retry->Rast(RenderPass::New(external, AttachmentConfig::Clear()));
		auto blocked = ExecuteGraphDeferred(f.backend, f.scheduler, retry);
		Require(blocked.status == GraphStatus::Rejected && blocked.error == result.error
			&& !blocked.submissions && blocked.points.Empty(), "partial backend not isolated");
		external = ImageHandle{};
		params.reset();
		retry.reset();
		f.backend.Release();
		std::cout << "[fb-cache] prefixComplete=1 quarantined=1" << std::endl;
	}
#endif
}

void TestCacheFramebuffer(TestContext& ctx)
{
	using namespace cache_framebuffer_test;
	Require(ctx.backendName == "vulkan", "requires Vulkan");
	auto& backend = *ctx.pGPUBackend;
	auto scheduler = ctx.pThreadManager->NewScheduler();
	graph_allocation_test::Fixture f{ctx, backend, scheduler.get()};
	bool const variant = EnvTextA("CA_FRAMEBUFFER_VARIANT") == "1";
	unsigned const w = variant ? 83 : 47, h = variant ? 37 : 31;
	auto const mode = EnvTextA("CA_FRAMEBUFFER_MODE");
	std::cout << "[fb-cache] width=" << w << " height=" << h << " variant=" << variant
		<< " mode=" << mode << std::endl;
	if (mode == "window") { Window(f); return; }
#ifdef CA_SHADER_LIFETIME_PROBES
	auto module = GetModuleHandleA("VulkanRenderBackend.dll");
	if (mode == "prefix") { Partial(f, module, w, h); return; }
#endif
	Require(mode == "normal" || mode == "rollback", "invalid framebuffer scenario");
	auto a = CreateCaptureRT(ctx, w, h), b = CreateCaptureRT(ctx, w, h);
	auto c = CreateCaptureRT(ctx, w, h), d = CreateCaptureRT(ctx, w, h);
	auto runPair = [&](ImageHandle const& x, ImageHandle const& y, unsigned step) {
		auto graph = backend.CreateRecordingGraph();
		Pair(*graph, x, y, step);
		Complete(f, graph, step);
		Verify(f, x, w, h, step, 0);
		Verify(f, y, w, h, step, 1);
	};
	for (unsigned base : {0u, 3u})
	{
		runPair(a, b, base);
		runPair(b, c, base + 1);
		runPair(a, d, base + 2);
	}
#ifdef CA_SHADER_LIFETIME_PROBES
	if (mode == "rollback")
	{
		auto arm = reinterpret_cast<bool(*)(unsigned)>(GetProcAddress(module, "FailFramebufferCreationForTest"));
		auto graph = backend.CreateRecordingGraph();
		Pair(*graph, a, b, 6); // Cache hit.
		Pair(*graph, b, a, 7); // The scheduler may record either new combination first.
		Pair(*graph, c, d, 8);
		Require(arm && arm(2), "could not arm second framebuffer creation failure");
		auto failed = ExecuteGraphTracked(backend, scheduler.get(), graph);
		Require(failed.status == GraphStatus::Failed && failed.error == GraphError::Recording
			&& !failed.submissions && failed.points.Empty(), "recording fault submitted work");
		Verify(f, a, w, h, 5, 0);
		Verify(f, b, w, h, 4, 0);
		Verify(f, c, w, h, 4, 1);
		Verify(f, d, w, h, 5, 1);
		runPair(a,b,9);
		runPair(b,a,10);
		runPair(c,d,11);
		return;
	}
#endif
	Require(mode == "normal", "fault scenario requires probes");
	auto replacement = CreateCaptureRT(ctx, w, h);
	castl::weak_ptr<GPUTexture> old(b.GetExternalManagedTexture());
	b = ImageHandle{};
	Require(old.expired(), "the cache retained the old external attachment");
	runPair(a, d, 6);
	runPair(a, replacement, 7);
	runPair(replacement, c, 8);
	runPair(d, a, 9);
	for (unsigned i = 0; i != 4; ++i)
	{
		unsigned const step = 10 + i;
		bool const mixed = i % 2 != 0;
		auto graph = backend.CreateRecordingGraph();
		ImageHandle first(CANAME("LocalFirst")), second(CANAME("LocalSecond"));
		auto const desc = GPUTextureDescriptor::Create(w, h, graph_allocation_test::rgba8);
		graph->AllocImage(first, desc);
		if (mixed) second = replacement;
		else graph->AllocImage(second, desc);
		if (variant) std::swap(first, second);
		Pair(*graph, first, second, step);
		auto sample = [&](ImageHandle const& handle) {
			return handle.GetType() == ImageHandle::ImageType::Internal ? f.Sample(*graph, handle, w, h) : handle;
		};
		auto left = sample(first);
		auto right = sample(second);
		Complete(f, graph, step);
		Verify(f, left, w, h, step, 0);
		Verify(f, right, w, h, step, 1);
	}
}
