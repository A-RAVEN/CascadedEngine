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

    // The original capture suite counts one request per process. Enable the
    // upload regression independently when exercising a writable swapchain.
    if (ctx.backendName != "vulkan" || !capture || EnvTextA("CA_VSTAGE_WINDOW") != "1") return;
    auto bufferResource = backend->CreateGPUBuffer(GPUBufferDescriptor::Create(16, 4),
        EBufferUsage::eDataSrc | EBufferUsage::eDataDst);
    require(bool(bufferResource), "window upload buffer allocation failed");
    BufferHandle buffer(bufferResource);
    using Bytes = std::vector<uint8_t>;
    Bytes imageSource(size), bufferSource(64), windowReadback(size);
    auto fill = [&](uint8_t seed) {
        for (size_t i = 0; i < imageSource.size(); ++i)
            imageSource[i] = static_cast<uint8_t>(seed + i * 13 + (i >> 8) + 31 * (i / (4ull * desc.width)));
        for (size_t i = 0; i < bufferSource.size(); ++i)
            bufferSource[i] = static_cast<uint8_t>(seed + i * 71);
    };
    auto transfer = [&](size_t sourceBytes) {
        auto mixed = backend->CreateRecordingGraph();
        mixed->ScheduleData(buffer, bufferSource.data(), bufferSource.size(), 0, false)
            .ScheduleData(backbuffer, imageSource.data(), sourceBytes, 0, false)
            .Present(backbuffer);
        return graphics_backend::ExecuteGraphTracked(*backend, scheduler.get(), mixed);
    };
    auto checkBuffer = [&](Bytes const& reference) {
        Bytes actual(reference.size(), 0xcc);
        auto request = backend->Readback(buffer, actual);
        require(bool(request), "window upload buffer readback rejected");
        request->Wait();
        require(request->IsReady() && actual == reference, "window upload buffer bytes differ");
    };
    auto presentUpload = [&](char const* phase, auto& request) {
        require(request && !request->IsReady(), "window upload readback must start pending");
        auto frame = transfer(imageSource.size());
        require(frame.status == GraphStatus::Success && frame.error == GraphError::None &&
                frame.submissions && frame.submittedMask && frame.signaledMask == frame.submittedMask &&
                frame.presentAttempts == 1 && frame.presentSuccesses == 1, "mixed upload did not present");
        request->Wait();
        require(request->IsReady() && windowReadback == imageSource, "uploaded swapchain bytes differ");
        checkBuffer(bufferSource);
        CA_LOG("[window-upload] phase={} status={} error={} submits={} presented={} imageBytes={} bufferBytes={}",
               phase, int(frame.status), int(frame.error), frame.submissions, frame.presentSuccesses,
               windowReadback.size(), bufferSource.size());
    };
    fill(17);
    std::fill(windowReadback.begin(), windowReadback.end(), 0xb6);
    auto firstUpload = backend->Readback(backbuffer, windowReadback);
    presentUpload("initial", firstUpload);
    auto const firstBuffer = bufferSource;
    fill(133);
    std::fill(windowReadback.begin(), windowReadback.end(), 0xb6);
    auto recovery = backend->Readback(backbuffer, windowReadback);
    require(recovery && !recovery->IsReady(), "window recovery capture was rejected");
    auto shortSource = transfer(imageSource.size() - 1);
    require(shortSource.status == GraphStatus::Failed && shortSource.error == GraphError::Recording &&
            !shortSource.submissions && !shortSource.submittedMask && !shortSource.signaledMask &&
            !shortSource.completedMask && shortSource.points.Empty() && !shortSource.presentAttempts &&
            !shortSource.presentSuccesses, "short swapchain upload was not rejected before submission");
    require(!recovery->IsReady() && std::all_of(windowReadback.begin(), windowReadback.end(),
            [](uint8_t byte) { return byte == 0xb6; }), "rejected upload consumed the pending capture");
    checkBuffer(firstBuffer);
    CA_LOG("[window-upload] phase=short status={} error={} submits={} presented={} pending={} bufferBytes={}",
           int(shortSource.status), int(shortSource.error), shortSource.submissions,
           shortSource.presentSuccesses, int(!recovery->IsReady()), firstBuffer.size());
    presentUpload("retry", recovery);
    CA_LOG("[window-upload] verifiedBytes={} bufferBytes={} presents=2 shortRejected=1", size, bufferSource.size());
}
