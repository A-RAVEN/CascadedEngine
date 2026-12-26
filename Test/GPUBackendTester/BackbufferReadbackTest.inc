// One real pre-present request. The harness specifies an expectation separately from backend inputs.
void TestBackbufferReadback(TestContext& ctx)
{
    auto require = [](bool ok, char const* reason) {
        if (!ok) throw std::runtime_error(reason);
    };
    auto* backend = ctx.pGPUBackend;
    auto window = ctx.pWindowSystem->NewWindow(263, 193, "Backbuffer readback", false, false).lock();
    require(window != nullptr, "missing window");
    ctx.pWindowSystem->UpdateSystem();
    auto surface = backend->GetWindowHandle(window);
    require(surface && surface->IsValid(), "missing swapchain");
    auto const desc = surface->GetBackbufferDescriptor();
    bool const bgra = desc.format == ETextureFormat::E_B8G8R8A8_UNORM;
    require((bgra || desc.format == ETextureFormat::E_R8G8B8A8_UNORM) && desc.width && desc.height,
            "unsupported test pixel encoding");
    auto const size = GetImageByteSize(desc.width, desc.height, desc.format);
    ImageHandle backbuffer(surface);
    auto offscreen = CreateCaptureRT(ctx, desc.width, desc.height);
    std::vector<uint8_t> pixels(size, 0xa5);
    auto capture = backend->Readback(backbuffer, pixels);
    require(!capture || !capture->IsReady(), "backbuffer ready before frame");
    CA_LOG("[bb] format={} invalid={} bytes={} token={}", int(desc.format), int(ETextureFormat::E_INVALID),
           size, capture ? "pending" : "null");

    struct Vertex { float position[3]; float color[3]; };
    std::array<Vertex, 3> red{{
        {{-0.5f, -0.5f, 0.5f}, {1, 0, 0}},
        {{ 0.5f, -0.5f, 0.5f}, {1, 0, 0}},
        {{ 0.0f,  0.5f, 0.5f}, {1, 0, 0}}
    }};
    auto blue = red;
    for (auto& vertex : blue) std::swap(vertex.color[0], vertex.color[2]);
    auto layout = VertexInputsDescriptor::Create(sizeof(Vertex), {
        VertexAttribute::Create(offsetof(Vertex, position), VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
        VertexAttribute::Create(offsetof(Vertex, color), VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR"))
    }, false);
    auto graph = castl::make_shared<GPUGraph>();
    auto draw = [&](ImageHandle const& target, BufferHandle const& buffer, auto& vertices) {
        graph->AllocBuffer(buffer, GPUBufferDescriptor::Create(vertices.size(), sizeof(Vertex)))
            .ScheduleData(buffer, vertices)
            .Rast(RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 1, 0, 1)))
                .SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") })
                .Batch(DrawCallBatch::New().VertexStream(CANAME("vertices"), layout)
                    .DrawCall(DrawCall::New().SetVertexBuffer(CANAME("vertices"), buffer).Draw(vertices.size()))));
    };
    draw(backbuffer, BufferHandle(CANAME("WindowVertices")), red);
    draw(offscreen, BufferHandle(CANAME("OffscreenVertices")), blue);
    graph->Present(backbuffer);
    auto scheduler = ctx.pThreadManager->NewScheduler();
    auto result = graphics_backend::ExecuteGraphTracked(*backend, scheduler.get(), graph);
    require(result.status == GraphStatus::Success && result.error == GraphError::None &&
            result.submissions && result.submittedMask && result.signaledMask == result.submittedMask &&
            result.presentAttempts == 1 && result.presentSuccesses == 1, "frame not presented");
    CA_LOG("[bb] submitted={} present={}/{}", result.submissions, result.presentSuccesses, result.presentAttempts);

    using Pixel = std::array<uint8_t, 4>;
    auto center = [&](std::vector<uint8_t> const& data, bool swap) {
        auto first = data.data() + 4 * (size_t(desc.height / 2) * desc.width + desc.width / 2);
        Pixel rgba{first[0], first[1], first[2], first[3]};
        if (swap) std::swap(rgba[0], rgba[2]);
        return rgba;
    };
    if (capture)
    {
        capture->Wait();
        require(capture->IsReady() && center(pixels, bgra) == Pixel{255, 0, 0, 255}, "bad window pixel");
        CA_LOG("[bb] ready window=255,0,0,255");
    }
    std::vector<uint8_t> other(size, 0x5a);
    auto control = backend->Readback(offscreen, other);
    require(control != nullptr, "control readback rejected");
    control->Wait();
    require(control->IsReady() && center(other, false) == Pixel{0, 0, 255, 255}, "bad offscreen pixel");
    CA_LOG("[bb] ready offscreen=0,0,255,255");
    if (!capture)
    {
        require(std::all_of(pixels.begin(), pixels.end(), [](auto x) { return x == 0xa5; }), "rejected dst modified");
        CA_LOG("[bb] rejected destination unchanged");
    }
    auto expected = EnvTextA("CASCADED_TEST_EXPECT_BACKBUFFER");
    require(expected.empty() || expected == "reject" || expected == "accept", "invalid test expectation");
    require(bool(capture) == (expected != "reject"), "backbuffer token expectation mismatch");
}
