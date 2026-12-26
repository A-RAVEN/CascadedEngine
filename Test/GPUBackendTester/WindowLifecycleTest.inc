namespace
{
    struct WindowProbeMode
    {
        static constexpr auto name = "CASCADED_CSHARP_WINDOW_PROBE";
        std::string previous;
        bool present;
        WindowProbeMode()
        {
            auto size = ::GetEnvironmentVariableA(name, nullptr, 0);
            present = size != 0;
            if (present)
            {
                previous.resize(size);
                previous.resize(::GetEnvironmentVariableA(name, previous.data(), size));
            }
            ::SetEnvironmentVariableA(name, "1");
        }
        ~WindowProbeMode() { ::SetEnvironmentVariableA(name, present ? previous.c_str() : nullptr); }
    };
}

// Standalone process: no previous script, registered surfaces or game session.
void TestWindowLifecycle(TestContext& ctx)
{
    auto* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    auto& observed = ctx.sceneWindows;
    observed.system = ctx.pWindowSystem;
    auto require = [](bool condition, char const* why) {
        if (!condition) throw std::runtime_error(why);
    };
    require(host && host->IsAvailable(), "missing managed host");
    require(!::GetEnvironmentVariableA(WindowProbeMode::name, nullptr, 0), "unexpected window probes");
    const int baseline = observed.GetWindowCount();
    require(host->Tick(0.016) == 1 && baseline == observed.GetWindowCount(), "unbound Tick");
    const std::string baselineError = host->LastError();

    auto first = ctx.pWindowSystem->NewWindow(430, 330, "Host A", false, false);
    auto window = first.lock();
    require(window != nullptr, "first window");
    host->SetInterfaceInstance(1, kWindowInstanceName, window.get());
    host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, &observed);
    auto tick = [&](char const* stage, int count) {
        int tickIndex = host->Tick(0.016);
        CA_LOG("[window-life] {} tick={} live={} scriptCreates={} monitor={} updates={}", stage, tickIndex,
               observed.GetWindowCount(), observed.creations, observed.monitorCalls, observed.updates);
        require(tickIndex > 1 && baselineError == host->LastError(), "managed Tick failed");
        require(observed.creations == 1 && observed.monitorCalls == 0 && observed.updates == 0 &&
                observed.GetWindowCount() == baseline + count, stage);
    };
    tick("first binding", 2);
    tick("steady", 2);
    // Hold the second instance before releasing the first so this tests an actual identity change.
    auto second = ctx.pWindowSystem->NewWindow(616, 394, "Host B", false, false).lock();
    require(second && second != window, "second window");
    window->CloseWindow();
    require(window->WindowShouldClose(), "not closing");
    window.reset();
    tick("closing", 3);
    ctx.pWindowSystem->UpdateSystem();
    require(first.expired(), "closed platform window still owned");
    tick("after collection", 2);
    fake_window::System replacement;
    host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, &replacement);
    tick("closed with new system", 2);
    host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, &observed);
    tick("continued", 2);
    host->SetInterfaceInstance(1, kWindowInstanceName, second.get());
    tick("rebind", 2);
    second->CloseWindow();
    second.reset();
    tick("second closing", 2);
    ctx.pWindowSystem->UpdateSystem();
    tick("script remains", 1);

    // A pre-existing native diagnostic must survive a failed managed bind.
    require(!host->GetInterfaceApiForTest(9999u, nullptr, 1u, 0u, nullptr, nullptr), "unexpected API");
    std::string native = host->LastError();
    require(native.find("未知接口编号") != std::string::npos, "missing native diagnostic");
    host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, nullptr);
    require(host->Tick(0.016) > 1, "partial binding");
    std::string managed = host->LastError();
    require(managed.find("取 IWindowSystem 函数表失败") != std::string::npos && managed == host->LastError(),
            "missing managed diagnostic");
    host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, &observed);
    require(host->Tick(0.016) > 1 && native == host->LastError() && native == host->LastError() &&
            observed.creations == 1 && observed.GetWindowCount() == baseline + 1, "lost native error or stale window");
    CA_LOG("[diagnostics] {} -> {} -> {}", native, managed, host->LastError());
}
