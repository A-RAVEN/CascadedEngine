// Isolated host, selected game DLL and offscreen targets. Mesh3D shares the real OBJ import.
#include "RenderGallery.inc"
void CheckViewportFrames(TestContext& ctx)
{
    auto const sample = EnvTextA("CASCADED_TEST_VIEWPORT_PROJECT");
    bool const preview = EnvTextA("CASCADED_TEST_VIEWPORT_PURPOSE") == "preview";
    bool const legacy = EnvTextA("CASCADED_TEST_VIEWPORT_LEGACY") == "1";
    bool const mesh = sample == "Mesh3D", composite = sample == "TwoPass2D", empty = sample == "Empty";
    auto check = [&](bool ok, std::string const& detail) {
        if (ok) return;
        std::snprintf(g_errorDetail, sizeof(g_errorDetail), "%s: %s", sample.c_str(), detail.c_str());
        throw std::runtime_error(g_errorDetail);
    };
    bool const showGallery = sample == "RenderGallery";
    auto const example = EnvTextA("CASCADED_GALLERY_EXAMPLE");
    bool const ecs = showGallery && example == "ecs";
    check(mesh || composite || empty || sample == "Clear" || showGallery, "unknown viewport project");
    auto* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    check(host && host->IsAvailable(), "managed host unavailable");
    if (showGallery)
    {
        check(example == "triangle" || example == "texture" || example == "material" || ecs, "unknown gallery example");
        check(!ecs || ctx.headlessFrames > 0, "ECS fixture requires offscreen mode");
        if (ctx.headlessFrames == 0) return gallery::Window(ctx, host);
        check(EnvTextA("CASCADED_TEST_OFFSCREEN") == "1", "gallery requires offscreen mode");
    }

    if (!EnvTextA("CASCADED_SUBMISSION_PROBE").empty())
        return ProfileViewport(ctx, host, mesh);

    int64_t frames = -1;
    std::vector<uint8_t> original;
    const std::array<char const*, 4> normalSizes{ "320x240", "0x0", "240x240", "320x240" };
    const std::array<char const*, 4> gallerySizes{ "640x400", "0x0", "400x400", "640x400" };
    constexpr std::array states{"base", "zero", "small", "restored", "swap", "mark", "unmark",
                                "reset", "shared", "tint", "clear", "stale"};
    auto const& sizes = showGallery ? gallerySizes : normalSizes;
    for (size_t step = 0; step < (ecs ? states.size() : sizes.size()); ++step)
    {
        auto size = sizes[step < sizes.size() ? step : 0];
        if (ecs) SetEnvironmentVariableA("CASCADED_GALLERY_STATE", states[step]);
        SetEnvironmentVariableA("CASCADED_TEST_SCENE_SIZE", size);
        if (mesh) SetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", frames < 0 ? "create" : "cached");
        int rc = host->Tick(.016);
        check(rc > 0, host->LastError());
        HostProbeReadings state;
        check(ReadHostProbeReadings("test_output/TestViewportGraphs.log", "project-output", &state), "no output probe");
        for (auto key : {"purpose", "execution", "liveBorrowed", "present", "renderFrames"})
            check(state.Has(key), std::string("missing ") + key);
        check(state.I64("purpose") == (preview ? 0 : 1), "wrong viewport factory");
        bool const zero = *size == '0';
        int const executed = zero || empty ? 0 : 1;
        check(state.I64("execution") == executed, std::string(size) + " project execution count");
        check(state.I64("present") == 0 && ctx.pWindowSystem->GetWindowCount() == 0, "unexpected window or present");
        if (frames >= 0) check(state.I64("renderFrames") == frames + executed, "unexpected completed frame count");
        frames = state.I64("renderFrames");
        if (zero) continue; // No target may be borrowed at zero extent.

        auto const objects = ResolveProbeObjects(state);
        check(bool(objects.graph) == !empty && !objects.windowImage.IsValid(), "unexpected project graph");
        check(state.I64("liveBorrowed") == (!legacy && !empty ? 1 : 0), "old borrowed graph retained");
        size_t draws = 0, indexed = 0, depth = 0, passes = 0;
        if (objects.graph)
        {
            for (auto const& pass : objects.graph->GetRenderPasses())
            {
                ++passes;
                if (pass.HasDepthAttachment()) ++depth;
                for (auto const& batch : pass.GetDrawCallBatches())
                    for (auto const& draw : batch.m_DrawCalls)
                    {
                        ++draws;
                        if (draw.GetDrawInfo().drawIndexed) ++indexed;
                    }
            }
            check(objects.graph->GetFinalizePass().m_PresentBackBuffers.empty(), "project queued present");
            check(passes == (mesh && legacy ? 3 : composite ? 2 : 1), "raster pass count");
            if (ecs)
            {
                auto const& pass = objects.graph->GetRenderPasses().front();
                check(pass.GetPipelineStates().m_ShaderInfo.path.Get() == "Shaders/Material", "wrong surface shader");
                check(draws == (step + 1 == states.size() ? 3 : 4), "ECS draw count");
                for (auto const& batch : pass.GetDrawCallBatches())
                {
                    auto const& shader = batch.GetPipelineStates().m_ShaderInfo;
                    check(!shader.isValid() || shader.path.Get() == "Shaders/Material", "surface shader override");
                    check(batch.shaderStructs.contains(CANAME("surface")), "missing surface block");
                    for (auto const& draw : batch.m_DrawCalls)
                        check(draw.GetDrawInfo().vertexCount == 6 && draw.GetVertexBuffers().contains(CANAME("mesh")),
                              "missing shared quad");
                }
            }
            else if (showGallery) gallery::CheckPass(objects.graph->GetRenderPasses().front(), example);
            else check(draws == (mesh ? 3 : composite ? 2 : 0), "draw count");
            check(indexed == (mesh && !legacy ? 3 : composite ? 1 : 0), "indexed draw count");
            check(depth == (mesh ? passes : 0), "depth attachment count");
        }
        auto* tex = reinterpret_cast<GPUTexture*>(static_cast<uintptr_t>(state.U64("captureSelf")));
        check(tex && state.Get("size") == size, "missing or stale capture");
        auto desc = tex->GetDescriptor();
        auto image = ImageHandle(castl::shared_ptr<GPUTexture>(tex, [](GPUTexture*) {}));
        bool ok = false;
        auto pixels = ReadbackRGBA(ctx, image, desc.width, desc.height, &ok);
        check(ok && pixels.size() == size_t(desc.width) * desc.height * 4, "readback failed");
        if (showGallery)
        {
            check(desc.height == 400 && desc.width == (*size == '6' ? 640 : 400), "unexpected gallery size");
            if (ecs)
            {
                if (step == 0) original = pixels;
                if (step == 3) check(original == pixels, "restored ECS image changed after resize");
                auto path = std::string("test_output/ecs-") + states[step] + ".png";
                check(stbi_write_png(path.c_str(), desc.width, desc.height, 4, pixels.data(), desc.width * 4) != 0,
                      "could not write ECS gallery output");
                std::cout << "[ecs] " << states[step] << " draws=" << draws << std::endl;
                continue;
            }
            gallery::CheckImage(example, pixels, desc.width, desc.height);
            if (desc.width == 640 && !original.empty())
                check(pixels == original, "restored image changed after resize");
            else
            {
                if (desc.width == 640) original = pixels;
                auto path = std::string("test_output/") + example + "-" + size + ".png";
                check(stbi_write_png(path.c_str(), desc.width, desc.height, 4, pixels.data(), desc.width * 4) != 0,
                    "could not write gallery output");
            }
            std::cout << "[gallery] size=" << size << " draws=" << draws << " hash=" << Fnv1aBytes(pixels) << std::endl;
            continue;
        }
        using Pixel = std::array<uint8_t,4>;
        constexpr Pixel blue{0,0,255,255}, red{255,0,0,255}, green{0,255,0,255}, black{0,0,0,255}, gray{59,65,69,255};
        Pixel const bg = empty ? black : composite ? green : mesh && preview ? gray : blue;
        check(PixelAtRGBA(pixels, desc.width, desc.height, 2, 2) == bg, "corner pixel");
        if (!mesh)
            check(PixelAtRGBA(pixels, desc.width, desc.height, desc.width/2, desc.height/2) == (empty ? black : blue),
                "center pixel");
        else
        {
            bool hasRed = false, hasGreen = false;
            for (size_t i = 0; i < pixels.size(); i += 4)
            {
                hasRed |= std::equal(red.begin(), red.end(), pixels.begin() + i);
                hasGreen |= std::equal(green.begin(), green.end(), pixels.begin() + i);
            }
            check(hasRed && hasGreen, "missing scene instances");
        }
        std::cout << "[viewport-graphs] size=" << size << " executions=" << state.I64("execution")
                  << " live=" << state.I64("liveBorrowed") << " passes=" << passes << " draws=" << draws
                  << " indexed=" << indexed << " depth=" << depth << " hash=" << Fnv1aBytes(pixels) << std::endl;
    }
}

void TestViewportGraphs(TestContext& ctx)
{
    if (EnvTextA("CASCADED_TEST_VIEWPORT_PROJECT") == "Mesh3D")
        RunReferencedSceneMeshes(ctx, CheckViewportFrames);
    else
        CheckViewportFrames(ctx);
}
