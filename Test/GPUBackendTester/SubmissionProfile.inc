// The H3 experiment uses process-isolated modes. Keep the measurement,
// capture, and changing-color validation ticks separately identifiable.
void ProfileViewportFrames(TestContext& ctx, cs_script::IScriptHost* host, bool mesh)
{
    using namespace graphics_backend;
    bool const window = EnvTextA("CASCADED_SUBMISSION_WINDOW") == "1";
    auto const mode = EnvTextA("CASCADED_VIEWPORT_FRAMES");
    auto check = [](bool ok, std::string const& detail) {
        if (ok) return;
        std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", detail.c_str());
        throw std::runtime_error(detail);
    };
    check(mode == "1" || mode == "2", "H3 requires an explicit logical frame count");
    auto module = GetModuleHandleA(ctx.backendName == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
    auto install = reinterpret_cast<graph_probe::Install>(GetProcAddress(module, "InstallGraphSubmissionProbe"));
    using BatchControl = void (*)(bool);
    using ReadLocalMemory = bool (*)(CRenderBackend*, uint64_t*);
    auto batchControl = reinterpret_cast<BatchControl>(GetProcAddress(module, "SetBatchSubmissionControl"));
    auto memory = reinterpret_cast<ReadLocalMemory>(GetProcAddress(module, "QueryViewportLocalMemory"));
    check(install && (ctx.backendName != "vulkan" || batchControl), "missing H3 backend diagnostics");
    if (batchControl) batchControl(false);

    castl::shared_ptr<IWindow> parent;
    if (window && !mesh)
    {
        parent = ctx.pWindowSystem->NewWindow(320, 240, "Viewport profile host", false).lock();
        check(bool(parent), "missing H3 host window");
        host->SetInterfaceInstance(1, kWindowInstanceName, parent.get());
        host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
    }

    struct Event { char const* name; int64_t start, end; uintptr_t identity; };
    struct CaptureState { std::vector<Event> events; bool overflow = false; } collector;
    collector.events.reserve(16384);
    static thread_local CaptureState* activeProfile = nullptr;
    activeProfile = &collector;
    struct Reset
    {
        graph_probe::Install install;
        ReadLocalMemory memory;
        ~Reset()
        {
            install(nullptr);
            if (memory) memory(nullptr, nullptr);
            activeProfile = nullptr;
            for (auto name : {"CASCADED_VIEWPORT_INPUT_MARKER", "CASCADED_VIEWPORT_VERIFY_COLOR",
                             "CASCADED_VIEWPORT_SCREENSHOT", "CASCADED_TEST_SCENE_SIZE"})
                SetEnvironmentVariableA(name, nullptr);
        }
    } reset{install, memory};
    graph_probe::Sink sink = [](char const* name, int64_t start, int64_t end, void const* identity) noexcept {
        if (activeProfile->events.size() == activeProfile->events.capacity())
        {
            activeProfile->overflow = true;
            return;
        }
        activeProfile->events.push_back({ name, start, end, reinterpret_cast<uintptr_t>(identity) });
    };
    struct Frame
    {
        char const* phase;
        size_t begin, end;
        int64_t input, start, finish;
        int64_t vram;
        uint64_t hash = 0;
        int backWidth = -1, backHeight = -1;
    };
    std::vector<Frame> frames;
    frames.reserve(48);
    auto tick = [&](char const* phase) {
        if (window) ctx.pWindowSystem->UpdateSystem();
        if (mesh) SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", frames.empty() ? "create" : "cached");
        auto const marker = std::to_string(frames.size() + 1);
        auto const input = graph_probe::Now();
        SetEnvironmentVariableA("CASCADED_VIEWPORT_INPUT_MARKER", marker.c_str());
        size_t const begin = collector.events.size();
        install(sink);
        auto const start = graph_probe::Now();
        int const rc = host->Tick(.016);
        auto const finish = graph_probe::Now();
        install(nullptr);
        check(rc > 0, host->LastError());
        uint64_t bytes = 0;
        auto const local = memory && memory(ctx.pGPUBackend, &bytes) ? static_cast<int64_t>(bytes) : -1;
        frames.push_back({ phase, begin, collector.events.size(), input, start, finish, local });
    };

    constexpr auto logPath = "test_output/TestViewportGraphs.log";
    auto state = [&]() {
        HostProbeReadings value;
        check(ReadHostProbeReadings(logPath, "project-output", &value), "missing H3 project output");
        return value;
    };
    auto setExtent = [&](int width, int height) {
        if (!window)
        {
            auto const size = std::to_string(width) + "x" + std::to_string(height);
            SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", size.c_str());
            return;
        }
        HWND game = FindInputTestGameWindow();
        RECT outer{}, client{};
        check(game && GetWindowRect(game, &outer) && GetClientRect(game, &client), "missing H3 game HWND");
        check(SetWindowPos(game, nullptr, 0, 0, outer.right - outer.left - client.right + width,
            outer.bottom - outer.top - client.bottom + height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != 0,
            "H3 window resize failed");
    };

    auto retainExtent = [&](HostProbeReadings const& reading) {
        if (!window) return;
        auto image = ResolveProbeObjects(reading).windowImage;
        check(image.IsValid(), "missing H3 presentation texture");
        auto const desc = image.GetWindowHandle()->GetBackbufferDescriptor();
        frames.back().backWidth = static_cast<int>(desc.width);
        frames.back().backHeight = static_cast<int>(desc.height);
    };

    using Pixel = std::array<uint8_t, 4>;
    auto capture = [&](char const* phase, Pixel expected, bool verify) {
        std::vector<uint8_t> pixels;
        std::unique_ptr<IReadbackToken> read;
        GPUTextureDescriptor desc{};
        if (window)
        {
            auto image = ResolveProbeObjects(state()).windowImage;
            check(image.IsValid(), "missing H3 capture swapchain");
            desc = image.GetWindowHandle()->GetBackbufferDescriptor();
            pixels.resize(size_t(desc.width) * desc.height * 4);
            read = ctx.pGPUBackend->Readback(image, pixels);
            check(bool(read), "H3 presentation capture registration failed");
        }

        SetEnvironmentVariableA("CASCADED_VIEWPORT_SCREENSHOT", "1");
        tick(phase);
        SetEnvironmentVariableA("CASCADED_VIEWPORT_SCREENSHOT", nullptr);
        if (!window)
        {
            auto const reading = state();
            auto* tex = reinterpret_cast<GPUTexture*>(static_cast<uintptr_t>(reading.U64("captureSelf")));
            check(tex != nullptr, "missing H3 offscreen capture");
            desc = tex->GetDescriptor();
            pixels.resize(size_t(desc.width) * desc.height * 4);
            read = ctx.pGPUBackend->Readback(ImageHandle(castl::shared_ptr<GPUTexture>(tex, [](GPUTexture*) {})), pixels);
        }
        check(read && desc.width == 320 && desc.height == 240, "wrong H3 capture dimensions");
        read->Wait();
        if (mode == "2")
        {
            auto done = reinterpret_cast<int (*)()>(GetProcAddress(GetModuleHandleA("CSharpHost.dll"), "FinishViewportCapture"));
            check(done && done() == 1, "missing screenshot reservation");
        }
        if (desc.format == ETextureFormat::E_B8G8R8A8_UNORM)
            for (size_t i = 0; i < pixels.size(); i += 4) std::swap(pixels[i], pixels[i + 2]);
        check(PixelAtRGBA(pixels, desc.width, desc.height, 2, 2) == expected, "H3 frame color or order mismatch");
        if (verify)
            check(PixelAtRGBA(pixels, desc.width, desc.height, desc.width/2, desc.height/2) == expected,
                  "H3 verification marker did not reach the displayed target");
        frames.back().hash = Fnv1aBytes(pixels);
        if (window)
        {
            frames.back().backWidth = static_cast<int>(desc.width);
            frames.back().backHeight = static_cast<int>(desc.height);
        }
    };

    SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", "320x240");
    tick("first");
    for (int i = 0; i < 5; ++i) tick("warmup");
    for (int i = 0; i < 31; ++i) tick("steady");
    bool const green = EnvTextA("CASCADED_TEST_VIEWPORT_PROJECT") == "TwoPass2D";
    capture("capture", green ? Pixel{0,255,0,255} : Pixel{0,0,255,255}, false);
    setExtent(240, 240);
    tick("resize");
    retainExtent(state());
    tick("settle");
    retainExtent(state());
    setExtent(320, 240);
    tick("recovery");
    retainExtent(state());

    struct Color { char const* marker; Pixel rgba; };
    constexpr Color colors[] = {
        {"255,0,0", {255,0,0,255}}, {"0,255,0", {0,255,0,255}}, {"0,0,255", {0,0,255,255}},
        {"255,255,0", {255,255,0,255}}, {"0,255,255", {0,255,255,255}}, {"255,0,255", {255,0,255,255}}
    };
    for (auto const& color : colors)
    {
        SetEnvironmentVariableA("CASCADED_VIEWPORT_VERIFY_COLOR", color.marker);
        capture("verify", color.rgba, true);
    }
    SetEnvironmentVariableA("CASCADED_VIEWPORT_VERIFY_COLOR", nullptr);
    check(!collector.overflow, "H3 CPU event buffer overflow");

    HostProbeReadings latest;
    std::vector<HostProbeReadings> history;
    check(ReadHostProbeReadings(logPath, "project-output", &latest, &history), "missing H3 per-frame output");
    std::ostringstream output;
    std::array<uint64_t, 2> versions{}, bindings{};
    for (size_t i = 0; i < frames.size(); ++i)
    {
        auto const marker = static_cast<int64_t>(i + 1);
        auto const reading = std::find_if(history.begin(), history.end(), [&](auto const& row) {
            return row.I64("inputMarker") == marker;
        });
        check(reading != history.end(), "H3 input marker did not reach its render frame " + std::to_string(marker));
        auto const& frame = frames[i];
        auto const get = [&](char const* key) { return reading->Has(key) ? reading->I64(key) : int64_t{-1}; };
        check(get("execution") == 1 && get("present") == int(window) && get("serial") == marker,
            "H3 frame submission or ordering mismatch");
        bool const restarted = std::string_view(frame.phase) == "resize" || std::string_view(frame.phase) == "recovery";
        if (restarted) { versions = {}; bindings = {}; }
        auto const slot = get("slot");
        check(slot >= 0 && slot < (mode == "2" ? 2 : 1), "invalid viewport slot");
        auto const texture = reading->U64("captureSelf");
        auto const binding = reading->U64("presentGraphSelf");
        check(texture && (!versions[slot] || versions[slot] == texture) && versions[1 - slot] != texture,
              "viewport output changed or aliased another slot");
        if (window)
            check(binding && (!bindings[slot] || bindings[slot] == binding) && bindings[1 - slot] != binding,
                  "presentation binding changed or aliased another slot");
        versions[slot] = texture;
        bindings[slot] = binding;
        auto const graph = reading->U64("graphSelf");
        size_t submissions = 0, presents = 0, successes = 0;
        int64_t dispatchTime = -1, presentTime = -1;
        int backWidth = frame.backWidth, backHeight = frame.backHeight;
        Event const* main = nullptr;
        for (size_t n = frame.begin; n < frame.end; ++n)
        {
            auto const& event = collector.events[n];
            auto const name = std::string_view(event.name);
            if (name == "main" && event.identity == graph) main = &event;
        }
        for (size_t n = frame.begin; n < frame.end; ++n)
        {
            auto const& event = collector.events[n];
            auto const name = std::string_view(event.name);
            if (name == "dispatch")
            {
                ++submissions;
                if (main && event.start >= main->start && event.end <= main->end)
                    dispatchTime = event.start;
            }
            else if (name == "presentRequest")
            {
                ++presents;
                presentTime = event.start;
            }
            else if (name == "presentSuccess") ++successes;
            else if (name == "backbufferExtent")
            {
                backWidth = static_cast<int>(event.identity >> 32);
                backHeight = static_cast<int>(event.identity & UINT32_MAX);
            }
            else if (name == "backendContext")
                output << "[viewport-context] frame=" << i << " index=" << (event.identity - 1) << '\n';
            auto const label = name == "main" && event.identity != graph ? "initialization" : event.name;
            output << "[cpu-event] " << i << ',' << GetCurrentThreadId() << ',' << label
                   << ',' << event.start << ',' << event.end << '\n';
        }
        output << "[cpu-event] " << i << ',' << GetCurrentThreadId() << ',' << frame.phase
               << ',' << frame.start << ',' << frame.finish << '\n';
        unsigned width = 0, height = 0;
        check(std::sscanf(reading->Get("size").c_str(), "%ux%u", &width, &height) == 2,
              "invalid H3 target extent");
        bool const resized = std::string_view(frame.phase) == "resize" || std::string_view(frame.phase) == "settle";
        check(width == (resized ? 240u : 320u) && height == 240, "H3 viewport used a stale resize extent");
        check(!window || (backWidth == static_cast<int>(width) && backHeight == static_cast<int>(height)),
            "H3 presented a backbuffer at the wrong extent");
        check(submissions > 0 && presents == size_t(window) && successes == size_t(window),
            "H3 native submission or present count mismatch");
        check(window ? presentTime >= frame.input : dispatchTime >= frame.input, "unmatched H3 input request");
        output << "[viewport-frame] frame=" << i << " phase=" << frame.phase
               << " tickNs=" << frame.finish - frame.start
               << " intervalNs=" << (i ? frame.start - frames[i - 1].start : -1)
               << " inputPresentNs=" << (presentTime >= frame.input ? presentTime - frame.input : -1)
               << " inputSubmitNs=" << (dispatchTime >= frame.input ? dispatchTime - frame.input : -1)
               << " vramBytes=" << frame.vram << " submissions=" << submissions
               << " present=" << presents << " presentSuccess=" << successes
               << " slot=" << get("slot") << " depth=" << get("depth") << " pending=" << get("pending")
               << " hostWaitNs=" << get("waitNs") << " serial=" << get("serial")
               << " width=" << width << " height=" << height << " backWidth=" << backWidth
               << " backHeight=" << backHeight << " hash=" << frame.hash << '\n';
    }
    std::cout << output.str() << std::flush;
}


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
    auto const idleOrder = EnvTextA("CASCADED_MAIN_IDLE_TRIAL");
    bool const idleTrial = !idleOrder.empty();
    auto observe = reinterpret_cast<MainIdleTrial::Install>(GetProcAddress(module, "InstallMainGraphObserver"));
    if (idleTrial)
    {
        // Exercise the same decision code for negative controls without GPU faults.
        GraphSubmissionResult complete;
        complete.status = GraphStatus::Success;
        complete.Submitted(EGPUQueueType::eDirect);
        complete.Completed(EGPUQueueType::eDirect);
        auto eligible = [&](GraphSubmissionResult result, size_t windows, bool extra) {
            MainIdleTrial trial;
            trial.candidate = true;
            MainIdleTrial::active = &trial;
            MainIdleTrial::observed = 0;
            MainIdleTrial::Observe(&trial, result, windows);
            if (extra) MainIdleTrial::Observe(nullptr, {}, 0);
            MainIdleTrial::active = nullptr;
            return trial.Decide(&trial);
        };
        check(eligible(complete, 1, false) && !eligible({}, 1, false) &&
              !eligible(complete, 2, false) && !eligible(complete, 1, true), "idle scope eligibility");
        auto mixed = complete;
        mixed.Submitted(EGPUQueueType::eCompute);
        mixed.Completed(EGPUQueueType::eCompute);
        check(!eligible(mixed, 1, false), "mixed queues must retain idle");
        complete.Fail(GraphError::Signal);
        check(!eligible(complete, 1, false), "failed submission must retain idle");
        check(!trace && !benchmark && (idleOrder == "ABBA" || idleOrder == "BAAB"), "invalid idle trial");
        check((ctx.backendName == "vulkan") == bool(observe), "wrong completion observer");
    }
    struct Decision { int frame, mode; char const* reason; };
    std::vector<Decision> decisions;
    auto tick = [&](const char* kind, bool attached, int mode = -1) {
        if (mesh) SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", buffer.frame ? "cached" : "create");
        if (window) ctx.pWindowSystem->UpdateSystem();
        install(attached ? collect : nullptr);
#ifdef CA_TESTER_NVTX
        if (annotations.attach) nvtxRangePushA(kind);
#endif
        MainIdleTrial trial;
        if (mode >= 0)
        {
            trial.candidate = mode == 1;
            if (!window) trial.reason = "offscreen";
            else if (!observe) trial.reason = "backend";
            MainIdleTrial::observed = 0;
            MainIdleTrial::active = &trial;
            if (observe) observe(&MainIdleTrial::Observe);
        }
        auto start = graph_probe::Now();
        int rc = host->Tick(.016);
        collect(kind, start, graph_probe::Now(), nullptr);
        if (mode >= 0)
        {
            if (observe) observe(nullptr);
            MainIdleTrial::active = nullptr;
            bool const expected = window && observe && mode == 1;
            check(expected == (std::string_view(trial.reason) == "skipped"), std::string("idle trial mismatch: ") + trial.reason);
            if (std::string_view(kind) != "capture")
                decisions.push_back({buffer.frame, mode, trial.reason});
        }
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
    if (idleTrial)
    {
        for (int block = 0; block < 8; ++block)
        {
            int mode = idleOrder[block % 4] == 'B';
            tick("blockAudit", true, mode);
            for (int frame = 0; frame < 16; ++frame) tick("steady", false, mode);
        }
    }
    else if (interleave)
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
    check(last.I64("renderFrames") == first.I64("renderFrames") + warmup + (idleTrial ? 8 * 17 : interleave ? 80 * 26 : samples), "dropped render frame");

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
    tick("capture", trace, idleTrial ? int(idleOrder[0] == 'B') : -1);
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
    // D3D12 checks the swapchain in ExecuteGraph, after the host picked its target.
    tick("settle", trace);
    auto resized = state();
    check(resized.Get("size") == "240x240", "resize not applied " + resized.Get("size"));
    check(!buffer.overflow, "CPU trace overflow");
    std::ostringstream output;
    for (auto& d : decisions)
        output << "[idle-trial] " << d.frame << ',' << d.mode << ',' << d.reason << '\n';
    for (auto& e : buffer.events)
        output << "[cpu-event] " << e.frame << ',' << e.thread << ',' << e.name << ',' << e.start << ',' << e.end << '\n';
    output << "[cpu-resize] " << transition.Get("size") << " " << resized.Get("size") << '\n';
    output << "[cpu-pixels] " << Fnv1aBytes(pixels) << '\n';
    std::cout << output.str() << std::flush;
}
