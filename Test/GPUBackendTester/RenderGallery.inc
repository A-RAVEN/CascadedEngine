// The same managed project serves the interactive game window and the offscreen probe.
namespace gallery
{
    void Require(bool valid, std::string const& message)
    {
        if (!valid) throw std::runtime_error("RenderGallery: " + message);
    }

    void Window(TestContext& ctx, cs_script::IScriptHost* host)
    {
        Require(EnvTextA("CASCADED_GALLERY_WINDOW") == "1" && EnvTextA("CASCADED_TEST_OFFSCREEN") != "1",
            "window preview needs explicit --window");
        auto system = ctx.pWindowSystem;
        auto anchor = system->NewWindow(960, 600, "Gallery host", false, false).lock();
        Require(bool(anchor), "could not create the host");
        host->SetInterfaceInstance(1, kWindowInstanceName, anchor.get());
        host->SetInterfaceInstance(2, kRealWindowSystemInstanceName, system);
        auto tick = [&] {
            if (host->Tick(.016) <= 0) throw std::runtime_error(host->LastError());
        };
        tick();
        Require(system->GetWindowCount() == 2, "missing game window");
        // The swapchain can still own a closed window until shutdown. Observe the
        // user's close request directly instead of waiting for its destruction.
        bool closing = false;
        system->SetWindowCloseCallback([&closing](cawindow::IWindow*) { closing = true; });
        struct CloseGuard
        {
            cawindow::IWindowSystem* system;
            ~CloseGuard() { system->SetWindowCloseCallback({}); }
        } guard{system};
        while (true)
        {
            system->UpdateSystem();
            if (closing || system->GetWindowCount() < 2 || anchor->WindowShouldClose()) break;
            tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        ctx.pGPUBackend->WaitIdle();
    }

    void CheckPass(RenderPass const& pass, std::string const& example)
    {
        auto const& batches = pass.GetDrawCallBatches();
        bool material = example == "material";
        Require(batches.size() == (material ? 2 : 1), "unexpected batch count");
        Require(pass.GetShaderStructs().size() == (example == "texture" ? 1 : 0), "pass parameters");
        for (auto const& batch : batches)
        {
            Require(batch.m_DrawCalls.size() == 1 && batch.shaderStructs.size() == (material ? 1 : 0),
                "unexpected draw or parameter count");
            auto const& draw = batch.m_DrawCalls.front();
            Require(!draw.GetDrawInfo().drawIndexed && draw.GetDrawInfo().vertexCount == (example == "triangle" ? 3 : 6)
                && draw.GetVertexBuffers().size() == 1, "unexpected geometry");
        }
        if (material)
        {
            auto const& a = batches.front();
            auto const& b = batches.back();
            Require(a.m_DrawCalls.front().GetVertexBuffers().at(CANAME("mesh")).GetName() ==
                b.m_DrawCalls.front().GetVertexBuffers().at(CANAME("mesh")).GetName(), "geometry not shared");
            Require(a.shaderStructs.at(CANAME("surface")) != b.shaderStructs.at(CANAME("surface")),
                "material parameters were aliased");
        }
    }

    void CheckImage(std::string const& example, std::vector<uint8_t> const& pixels, int w, int h)
    {
        auto sample = [&](int x, int y) { return PixelAtRGBA(pixels, w, h, x, y); };
        auto bg = sample(2, 2);
        Require(std::abs(int(bg[0]) - 10) <= 1 && std::abs(int(bg[1]) - 18) <= 1 &&
            std::abs(int(bg[2]) - 33) <= 1 && bg[3] == 255, "clear color");
        int x = w/2, y = h/2;
        if (example == "triangle")
        {
            auto center = sample(x, y);
            Require(center[0] > 130 && center[0] < 155 && center[1] > 100 && center[1] < 130 &&
                center[2] > 160 && center[2] < 190 && center[3] == 255, "interpolated center");
            auto left = sample(x - 110, y + 90), right = sample(x + 110, y + 90);
            Require(left[1] > 170 && right[2] > 200 && sample(x, y - 110)[0] > 200, "vertex colors");
        }
        else if (example == "texture")
        {
            auto texel = [&](int u, int v) { return sample(x - 150 + u * 20, y - 150 + v * 20); };
            using Pixel = std::array<uint8_t, 4>;
            Require(texel(7, 1) == Pixel{255, 139, 55, 255} && texel(6, 7) == Pixel{40, 238, 208, 255} &&
                texel(8, 8) == Pixel{11, 22, 48, 255} && texel(0, 15) == Pixel{68, 61, 155, 255},
                "texture orientation, upload or texel values");
        }
        else
        {
            auto matte = sample(w*26/100, y), gloss = sample(w*74/100, y);
            Require(matte[0] > 130 && matte[2] < 65 && gloss[2] > 130 && gloss[0] < 65 &&
                sample(x, y) == bg, "material color or placement");
        }
    }
}
