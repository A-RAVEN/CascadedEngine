// Opt-in extension of TestViewportGraphs. Keep file I/O and pixel verification
// outside the sampled ticks. The host owns the actual game window.
void ProfileViewport(TestContext& ctx, cs_script::IScriptHost* host, bool mesh)
{
    using namespace graphics_backend;
    bool const window = EnvTextA("CASCADED_SUBMISSION_WINDOW") == "1";
    bool const trace = EnvTextA("CASCADED_SUBMISSION_PROBE") == "on";
    auto check = [](bool ok, std::string const& detail) {
        if (ok) return;
        std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", detail.c_str());
        throw std::runtime_error(detail);
    };
    auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
    auto install = reinterpret_cast<graph_probe::Install>(GetProcAddress(module, "InstallGraphSubmissionProbe"));
    check(install != nullptr, "missing CPU probe entry");
    auto const path = EnvTextA("CASCADED_SUBMISSION_PATH");
    bool const benchmark = !path.empty();
    struct SubmissionControl
    {
        using Set = void (*)(bool);
        Set set = nullptr;
        ~SubmissionControl() { if (set) set(false); }
    } control;
    if (benchmark)
    {
        check(!trace && (path == "batch" || path == "merged"), "invalid submission benchmark");
        control.set = reinterpret_cast<SubmissionControl::Set>(GetProcAddress(module, "SetBatchSubmissionControl"));
        check(control.set != nullptr, "missing Vulkan submission control");
        control.set(path == "batch");
    }
    struct AnnotationScope
    {
        graph_probe::InstallAnnotations attach = nullptr;
        ~AnnotationScope() { if (attach) attach(nullptr); }
    } annotations;
    if (EnvTextA("CASCADED_NSIGHT") == "1")
    {
#ifdef CA_TESTER_NVTX
        annotations.attach = reinterpret_cast<graph_probe::InstallAnnotations>(
            GetProcAddress(module, "InstallGraphAnnotations"));
        check(annotations.attach != nullptr, "Vulkan graph annotations missing");
        annotations.attach([](const char* stage) noexcept {
            if (stage) nvtxRangePushA(stage);
            else nvtxRangePop();
        });
#else
        check(false, "reconfigure GPUBackendTester with NVTX 3 headers");
#endif
    }
    castl::shared_ptr<IWindow> parent;
    if (window && !mesh)
    {
        parent = ctx.pWindowSystem->NewWindow(320, 240, "Submission test host", false).lock();
        check(bool(parent), "missing host window");
        host->SetInterfaceInstance(1, kWindowInstanceName, parent.get());
        host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
    }

    struct Event { int frame; DWORD thread; const char* name; int64_t start, end; uintptr_t identity; };
    struct Buffer { std::vector<Event> events; int frame = 0; bool overflow = false; } buffer;
    buffer.events.reserve(16384);
    static thread_local Buffer* active = nullptr;
    active = &buffer;
    struct Reset
    {
        graph_probe::Install install;
        ~Reset() { install(nullptr); active = nullptr; }
    } reset{install};
    graph_probe::Sink collect = [](const char* name, int64_t start, int64_t end, const void* graph) noexcept {
        if (active->events.size() == active->events.capacity()) { active->overflow = true; return; }
        active->events.push_back({active->frame, GetCurrentThreadId(), name, start, end, reinterpret_cast<uintptr_t>(graph)});
    };
    auto tick = [&](const char* kind, bool attached) {
        CA_PROFILE_SCOPE("Viewport.Tick");
        CA_PROFILE_COUNTER("Viewport.Frame", buffer.frame);
        CA_PROFILE_FRAME("Viewport");
        if (mesh) SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", buffer.frame ? "cached" : "create");
        if (window) ctx.pWindowSystem->UpdateSystem();
        install(attached ? collect : nullptr);
#ifdef CA_TESTER_NVTX
        if (annotations.attach) nvtxRangePushA(kind);
#endif
        auto start = graph_probe::Now();
        int rc = host->Tick(.016);
        collect(kind, start, graph_probe::Now(), nullptr);
#ifdef CA_TESTER_NVTX
        if (annotations.attach) nvtxRangePop();
#endif
        install(nullptr);
        check(rc > 0, host->LastError());
        ++buffer.frame;
    };
    auto state = [&]() {
        HostProbeReadings value;
        check(ReadHostProbeReadings("test_output/TestViewportGraphs.log", "project-output", &value), "missing project probe");
        check(value.I64("execution") == 1 && value.I64("present") == int(window), "wrong execution or presentation count");
        return value;
    };

    SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", "320x240");
    tick("first", trace);
    auto first = state();
    // Initial setup can submit another raster graph. Match the actual game
    // graph reported by the managed host before assigning the main label.
    for (auto& event : buffer.events)
        if (std::string_view(event.name) == "main" && event.identity != first.U64("graphSelf"))
            event.name = "initialization";
    check(first.Get("size") == "320x240", "unexpected initial size " + first.Get("size"));
    int const warmup = benchmark ? 300 : 5;
    int const samples = benchmark ? 1000 : 31;
    for (int i = 0; i < warmup; ++i) tick("warmup", trace);
    bool const interleave = EnvTextA("CASCADED_SUBMISSION_INTERLEAVE") == "1";
    if (interleave)
    {
        check(control.set && !annotations.attach, "interleaving requires an untraced Vulkan benchmark");
        // Reverse the starting path across processes. A separate audit warms
        // each block after the switch and is never part of the measured data.
        for (int block = 0; block < 80; ++block)
        {
            bool const edge = block % 4 == 0 || block % 4 == 3;
            bool const batch = edge == (path == "batch");
            control.set(batch);
            tick("blockAudit", true);
            for (int frame = 0; frame < 25; ++frame)
                tick(batch ? "batchTick" : "mergedTick", false);
        }
        control.set(path == "batch");
    }
    else
    {
        for (int i = 0; i < samples; ++i) tick("steady", trace);
    }
    auto last = state();
    check(last.I64("renderFrames") == first.I64("renderFrames") + warmup + (interleave ? 80 * 26 : samples), "dropped render frame");

    // Capture a separate verification frame in both modes.
    std::vector<uint8_t> pixels;
    std::unique_ptr<IReadbackToken> read;
    GPUTextureDescriptor desc{};
    if (window)
    {
        auto image = ResolveProbeObjects(last).windowImage;
        check(image.IsValid(), "missing game backbuffer");
        desc = image.GetWindowHandle()->GetBackbufferDescriptor();
        pixels.resize(size_t(desc.width) * desc.height * 4);
        read = ctx.pGPUBackend->Readback(image, pixels);
        check(bool(read), "window capture rejected");
    }
    tick("capture", trace);
    auto captured = state();
    if (!window)
    {
        auto* tex = reinterpret_cast<GPUTexture*>(static_cast<uintptr_t>(captured.U64("captureSelf")));
        check(tex != nullptr, "missing offscreen capture");
        desc = tex->GetDescriptor();
        pixels.resize(size_t(desc.width) * desc.height * 4);
        read = ctx.pGPUBackend->Readback(ImageHandle(castl::shared_ptr<GPUTexture>(tex, [](GPUTexture*) {})), pixels);
    }
    check(read && desc.width == 320 && desc.height == 240, "invalid capture");
    read->Wait();
    bool bgra = desc.format == ETextureFormat::E_B8G8R8A8_UNORM;
    bool green = EnvTextA("CASCADED_TEST_VIEWPORT_PROJECT") == "TwoPass2D";
    check(pixels[green ? 1 : bgra ? 0 : 2] == 255 && pixels[3] == 255, "unexpected background");
    tick("audit", true);
    // Compare adjacent ticks in the same process after all stable samples and
    // capture. Reverse the order on alternate pairs to balance drift.
    for (int pair = 0; pair < 32; ++pair)
    {
        bool firstOn = pair % 2 == 0;
        tick(firstOn ? "pairedOn" : "pairedOff", firstOn);
        tick(firstOn ? "pairedOff" : "pairedOn", !firstOn);
    }
    check(state().I64("renderFrames") == captured.I64("renderFrames") + 65, "dropped paired frame");
    if (window)
    {
        HWND game = FindInputTestGameWindow();
        RECT outer{}, client{};
        check(game && GetWindowRect(game, &outer) && GetClientRect(game, &client), "missing game window");
        check(SetWindowPos(game, nullptr, 0, 0, outer.right - outer.left - client.right + 240,
            outer.bottom - outer.top - client.bottom + 240, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != 0,
            "resize failed");
    }
    else SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", "240x240");
    tick("resize", trace);
    auto transition = state();
    auto checkResized = [&](HostProbeReadings const& reading, char const* phase) {
        check(reading.Get("size") == "240x240", std::string(phase) + " target size " + reading.Get("size"));
        if (window)
        {
            auto image = ResolveProbeObjects(reading).windowImage;
            check(image.IsValid(), std::string(phase) + " missing presentation attachment");
            auto const& descriptor = image.GetWindowHandle()->GetBackbufferDescriptor();
            check(descriptor.width == 240 && descriptor.height == 240,
                  std::string(phase) + " actual backbuffer size " + std::to_string(descriptor.width)
                      + "x" + std::to_string(descriptor.height));
        }
    };
    checkResized(transition, "resize");
    tick("settle", trace);
    auto resized = state();
    checkResized(resized, "settle");
    check(!buffer.overflow, "CPU trace overflow");
    std::ostringstream output;
    for (auto& e : buffer.events)
        output << "[cpu-event] " << e.frame << ',' << e.thread << ',' << e.name << ',' << e.start << ',' << e.end << '\n';
    output << "[cpu-resize] " << transition.Get("size") << " " << resized.Get("size") << '\n';
    output << "[cpu-pixels] " << Fnv1aBytes(pixels) << '\n';
    std::cout << output.str() << std::flush;
}
