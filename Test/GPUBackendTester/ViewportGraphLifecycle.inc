// This test has its own game assembly. A callback-side acknowledgement is
// required even for failures: an unrelated exception must not count as a pass.
void TestViewportGraphLifecycle(TestContext& ctx)
{
    using namespace graphics_backend;
    constexpr char log[] = "test_output/TestViewportGraphLifecycle.log";
    struct Reset
    {
        ~Reset()
        {
            for (auto name : {"CASCADED_PIPELINE_PROBE", "CASCADED_VIEWPORT_ACTION",
                              "CASCADED_VIEWPORT_OBSERVED", "CASCADED_TEST_SCENE_SIZE"})
                SetEnvironmentVariableA(name, nullptr);
        }
    } reset;
    auto require = [](bool ok, std::string const& message) {
        if (ok) return;
        std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s", message.c_str());
        throw std::runtime_error(message);
    };
    auto value = [](char const* name) {
        char buffer[128]{};
        auto length = GetEnvironmentVariableA(name, buffer, sizeof(buffer));
        return length < sizeof(buffer) ? std::string(buffer, length) : std::string();
    };
    bool const legacy = value("CASCADED_VIEWPORT_LEGACY") == "1";
    SetEnvironmentVariableA("CASCADED_PIPELINE_PROBE", "1");
    auto* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    require(host && host->IsAvailable(), "Missing lifecycle game host");
    castl::shared_ptr<IWindow> window;
    if (!ctx.quiet)
    {
        window = ctx.pWindowSystem->NewWindow(160, 120, "Viewport lifecycle test host").lock();
        require(window != nullptr, "Missing lifecycle test window");
        host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
        host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, ctx.pWindowSystem);
    }

    int frames = 0;
    auto tick = [&](std::string const& action, std::string const& observed, int passes, char const* size) {
        SetEnvironmentVariableA("CASCADED_VIEWPORT_ACTION", action.c_str());
        SetEnvironmentVariableA("CASCADED_VIEWPORT_OBSERVED", nullptr);
        SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", size);
        host->Tick(.016);
        HostProbeReadings state;
        require(ReadHostProbeReadings(log, "project-output", &state), action + ": no host readings");
        std::string got = value("CASCADED_VIEWPORT_OBSERVED");
        require(got == observed, action + ": expected [" + observed + "] got [" + got + "]");
        if (passes > 0) ++frames;
        require(state.I64("renderFrames") == frames, action + ": wrong successful frame count");
        if (size && std::string_view(size) == "0x0") return state;
        if (size) require(state.Get("size") == size, action + ": wrong viewport size");
        require(state.Has("execution") && state.I64("execution") == (passes > 0 ? 1 : 0),
                action + ": unexpected project executions " + state.Get("execution"));
        require(state.Has("present") && state.I64("present") == (ctx.quiet ? 0 : 1),
                action + ": unexpected window presents " + state.Get("present"));
        require(state.Has("liveBorrowed") && state.I64("liveBorrowed") <= (legacy ? 0 : 1),
                action + ": leaked borrowed graphs " + state.Get("liveBorrowed"));
        if (passes > 0)
        {
            auto* graph = ResolveProbeObjects(state).graph;
            require(graph && graph->GetRenderPasses().size() == static_cast<size_t>(passes) &&
                graph->GetFinalizePass().m_PresentBackBuffers.empty(), action + ": invalid project graph");
        }
        if (!ctx.quiet)
        {
            auto* output = reinterpret_cast<GPUGraph*>(static_cast<uintptr_t>(state.U64("presentGraphSelf")));
            require(output && output->GetFinalizePass().m_PresentBackBuffers.size() == 1,
                    action + ": expected one host presentation attachment");
        }
        return state;
    };

    // Queue the window readback before the next Present. For a quiet run the
    // offscreen capture can instead be read immediately after the callback.
    auto initial = tick("draw", legacy ? "explicit" : "draw", 1, ctx.quiet ? "64x64" : nullptr);
    if (!legacy)
        require(LogContains(log, "viewport-return-guard passed"), "Missing host-side return guard acknowledgement");
    auto windowImage = ResolveProbeObjects(initial).windowImage;
    require(ctx.quiet || windowImage.IsValid(), "Missing window image");
    auto check = [&](std::string action, int passes, std::string observed = {}, char const* size = "64x64") {
        if (observed.empty()) observed = action;
        std::vector<uint8_t> rgba;
        std::unique_ptr<IReadbackToken> read;
        GPUTextureDescriptor desc{};
        if (!ctx.quiet)
        {
            desc = windowImage.GetWindowHandle()->GetBackbufferDescriptor();
            rgba.resize(size_t(desc.width) * desc.height * 4);
            read = ctx.pGPUBackend->Readback(windowImage, rgba);
        }
        auto state = tick(action, observed, passes, ctx.quiet ? size : nullptr);
        if (ctx.quiet)
        {
            auto* texture = reinterpret_cast<GPUTexture*>(static_cast<uintptr_t>(state.U64("captureSelf")));
            require(texture != nullptr, action + ": missing capture");
            desc = texture->GetDescriptor();
            rgba.resize(size_t(desc.width) * desc.height * 4);
            read = ctx.pGPUBackend->Readback(ImageHandle(castl::shared_ptr<GPUTexture>(texture, [](GPUTexture*) {})), rgba);
        }
        require(read != nullptr && !rgba.empty(), action + ": readback rejected");
        read->Wait();
        bool const bgra = desc.format == ETextureFormat::E_B8G8R8A8_UNORM;
        for (auto pos : {size_t(0), (size_t(desc.height / 2) * desc.width + desc.width / 2) * 4})
        {
            require(rgba[pos + (bgra ? 2 : 0)] == 0 && rgba[pos + 1] == 0 &&
                    rgba[pos + (bgra ? 0 : 2)] == (passes > 0 ? 255 : 0) && rgba[pos + 3] == 255,
                    action + ": expected " + (passes > 0 ? "blue output" : "black fallback"));
        }
        std::cout << "[viewport-lifecycle] action=" << action << " observed=" << observed
                  << " execution=" << state.Get("execution") << " present=" << state.Get("present")
                  << " size=" << state.Get("size") << " pixels=" << (passes > 0 ? "blue" : "black") << '\n';
    };
    if (legacy)
    {
        check("draw", 1, "explicit");
        return;
    }

    check("draw", 1);
    check("multi", 2);
    for (auto action : {"skip", "partial", "empty", "unwritten", "discard"}) check(action, 0);
    check("draw", 1);
    for (auto action : {"expired-color", "cached-pass", "expired-graph", "expired-upload", "expired-execute", "nested",
                        "owned-capture", "fields", "fields-rast", "dispose", "dispose-device", "expired-device",
                        "present", "caught-present", "execute", "clear", "mix"})
        check(action, 0, std::string(action) + "-rejected");
    check("owned", 1, "owned-1");
    check("caught-expired", 0, "caught-expired-rejected");
    if (ctx.quiet)
    {
        tick("zero", "", 0, "0x0");
        check("resized", 0, "resized-rejected", "96x48");
    }
    else check("parameter", 0, "parameter-rejected");
    check("owned", 1, "owned-2");
    check("draw", 1);
    if (!ctx.quiet)
    {
        constexpr int width = 192, height = 144;
        HWND game = FindInputTestGameWindow();
        RECT outer{}, client{};
        require(game && GetWindowRect(game, &outer) && GetClientRect(game, &client), "Missing viewport resize window");
        require(SetWindowPos(game, nullptr, 0, 0, outer.right - outer.left - client.right + width,
            outer.bottom - outer.top - client.bottom + height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != 0,
            "Viewport window resize failed");
        for (auto phase : {"first", "stable"})
        {
            ctx.pWindowSystem->UpdateSystem();
            auto state = tick("draw", "draw", 1, nullptr);
            require(state.Get("size") == "192x144", std::string(phase) + ": viewport target did not resize");
            auto image = ResolveProbeObjects(state).windowImage;
            require(image.IsValid(), std::string(phase) + ": missing resized backbuffer");
            auto const& descriptor = image.GetWindowHandle()->GetBackbufferDescriptor();
            require(descriptor.width == width && descriptor.height == height,
                    std::string(phase) + ": actual backbuffer did not resize");
            std::cout << "[viewport-resize] phase=" << phase << " size=" << state.Get("size") << '\n';
        }
    }
}
