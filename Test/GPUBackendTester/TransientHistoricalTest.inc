// Replays the original allocation survey's public GPU commands. Sampling adds
// a raster pass into the same 32x32 target for each source, in original order.
namespace transient_history
{
    using transient_fixture::Require;

    ImageHandle Images(TestContext& ctx, GPUGraph& graph, uint32_t side, uint32_t count, bool sample)
    {
        auto& api = *ctx.pGPUBackend;
        auto vertex = BufferHandle(api.CreateGPUBuffer(EBufferUsage::eVertexBuffer | EBufferUsage::eDataDst, 3, 12));
        std::vector<float> vertices = {-.4f,-.5f,.5f, .3f,.2f,.5f, .2f,.6f,.5f};
        graph.ScheduleData(vertex, vertices);
        auto layout = VertexInputsDescriptor::Create(12, {
            VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION"))}, false);
        std::vector<ImageHandle> images;
        for (uint32_t pass = 0; pass < 2; ++pass)
        {
            for (uint32_t i = 0; i < count; ++i)
            {
                if (!pass)
                {
                    images.emplace_back(cacore::NameHash(("img" + std::to_string(i)).c_str()));
                    graph.AllocImage(images.back(), GPUTextureDescriptor::Create(side, side, ETextureFormat::E_R32G32B32A32_SFLOAT));
                }
                auto attachment = pass ? AttachmentConfig::Create(EAttachmentLoadOp::eLoad, EAttachmentStoreOp::eStore) :
                    AttachmentConfig::Clear(GraphicsClearValue::ClearColor(.01f * i, .3f, .4f, 1), EAttachmentStoreOp::eStore);
                graph.Rast(RenderPass::New(images[i], attachment)
                    .SetShaderInfo({CAPATH("Shaders/Test/TestNaiveTriangle")})
                    .Batch(DrawCallBatch::New().VertexStream(CANAME("v"), layout)
                        .DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), vertex).Draw(3))));
            }
        }
        if (!sample) return {};
        struct Vertex { float xyz[3], uv[2]; };
        std::array<Vertex,3> quad{{{{-1,-1,.5f},{0,1}}, {{3,-1,.5f},{2,1}}, {{-1,3,.5f},{0,-1}}}};
        BufferHandle screen(api.CreateGPUBuffer(EBufferUsage::eVertexBuffer | EBufferUsage::eDataDst, 3, sizeof(Vertex)));
        graph.ScheduleData(screen, quad);
        auto target = CreateCaptureRT(ctx, 32, 32);
        auto blit = VertexInputsDescriptor::Create(sizeof(Vertex), {
            VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION")),
            VertexAttribute::Create(offsetof(Vertex,uv), VertexInputFormat::eR32G32_SFloat, CANAME("TEXCOORD"))}, false);
        for (auto const& image : images)
        {
            auto params = api.CreateShaderStruct(CANAME("SamplingTextureData"));
            Require(bool(params), "historical raster sampling shader missing");
            params->SetImage(CANAME("testTexture"), image, GPUTextureView::CreateDefaultForRenderTarget());
            params->SetSampler(CANAME("testSampler"), TextureSamplerDescriptor::LinearClamp());
            graph.Rast(RenderPass::New(target, AttachmentConfig::Clear())
                .SetShaderInfo({CAPATH("Shaders/Test/TestBlitToScreenPass")}).SetParam(CANAME("textureData"), params)
                .Batch(DrawCallBatch::New().VertexStream(CANAME("v"), blit)
                    .DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), screen).Draw(3))));
        }
        return target;
    }

    std::vector<BufferHandle> Buffers(CRenderBackend& api, GPUGraph& graph, uint32_t count, uint32_t bytes,
                                     bool compute, bool external)
    {
        auto words = bytes / sizeof(uint32_t);
        Require(words > 0 && bytes % 4 == 0, "historical uint buffer requires whole words");
        auto desc = GPUBufferDescriptor::Create(words, sizeof(uint32_t));
        auto batch = ComputeBatch::New(false);
        std::vector<BufferHandle> outputs;
        for (uint32_t i = 0; i < count; ++i)
        {
            BufferHandle value(cacore::NameHash(("buffer_" + std::to_string(i)).c_str()));
            if (external) value = BufferHandle(api.CreateGPUBuffer(desc, EBufferUsage::eDataDst | EBufferUsage::eStructuredBuffer));
            else graph.AllocBuffer(value, desc);
            std::vector<uint32_t> payload(words);
            for (uint32_t j = 0; j < words; ++j) payload[j] = i * 100000 + j + 16;
            graph.ScheduleData(value, payload);
            if (!compute) continue;
            outputs.emplace_back(api.CreateGPUBuffer(desc, EBufferUsage::eDataSrc | EBufferUsage::eStructuredBuffer |
                                                            EBufferUsage::eUnorderedAccess));
            auto params = api.CreateShaderStruct(CANAME("GraphSyncParams"));
            Require(bool(params), "historical compute shader missing");
            params->SetBuffer(CANAME("inputValues"), value).SetBuffer(CANAME("outputValues"), outputs.back())
                .SetValue(CANAME("increment"), 17u + i);
            batch.Dispatch({CAPATH("Shaders/Test/TestGraphSync")}, "syncKernel", words, 1, 1, {{CANAME("syncParams"), params}});
        }
        if (compute) graph.Comp(batch);
        return outputs;
    }
}

void TestTransientHistory(TestContext& ctx)
{
    using namespace transient_history;
    auto& backend = *ctx.pGPUBackend;
    auto scheduler = ctx.pThreadManager->NewScheduler();
    auto kind = EnvTextA("F_AUDIT_KIND");
    auto count = transient_fixture::Number("F_AUDIT_COUNT"), size = transient_fixture::Number("F_AUDIT_SIZE");
    Require(count && size && (kind == "texture" || kind == "sampled" || kind == "compute" ||
            kind == "buffer" || kind == "cycle"), "invalid historical workload");
    auto adapter = QueryExternalTextures(backend);
    auto initial = gpu_memory_test::Sample(backend, "baseline");
    auto slots = initial.contexts.size();
    Require(slots && adapter.adapterLuid, "historical replay device identity");
    std::cout << "[history] kind=" << kind << " size=" << size << " count=" << count << " slots=" << slots
        << " luid=" << adapter.adapterLuid << " vendor=" << adapter.vendorId << " device=" << adapter.deviceId << std::endl;
    for (size_t step = 0; step < (kind == "cycle" ? 3 * slots : 1); ++step)
    {
        auto graph = castl::make_shared<GPUGraph>();
        std::vector<BufferHandle> outputs;
        ImageHandle target{};
        if (kind == "texture" || kind == "sampled")
            target = Images(ctx, *graph, size, count, kind == "sampled");
        else outputs = Buffers(backend, *graph, step >= slots ? 1 : count, size, kind == "compute", step >= 2 * slots);
        auto phase = std::to_string(step);
        auto res = ExecuteGraphDeferred(backend, scheduler.get(), graph);
        std::cout << "[history] step=" << step << " status=" << int(res.status) << " error=" << int(res.error)
            << " submits=" << res.submissions << " mask=" << res.submittedMask << " signal=" << res.signaledMask
            << " direct=" << res.points.Value(EGPUQueueType::eDirect) << " compute=" << res.points.Value(EGPUQueueType::eCompute)
            << " present=" << res.presentAttempts << std::endl;
        gpu_memory_test::Sample(backend, phase + ".submitted");
        Require(!res.Failed() && res.submissions && !res.presentAttempts, "historical graph submission failed");
        auto done = res.deferred ? WaitGraphPoints(backend, res.points, 15000000000ull) :
            (res.IsComplete() ? GPUWaitStatus::Complete : GPUWaitStatus::Failed);
        Require(done == GPUWaitStatus::Complete, "historical graph completion failed");
        gpu_memory_test::Sample(backend, phase + ".complete");
        if (kind == "sampled")
        {
            bool ok = false;
            auto rgba = ReadbackRGBA(ctx, target, 32, 32, &ok);
            Require(ok && rgba.size() == 32 * 32 * 4, "historical final raster readback failed");
            std::ofstream image("historical-final.rgba", std::ios::out | std::ios::binary);
            image.exceptions(std::ios::failbit | std::ios::badbit);
            image.write(reinterpret_cast<char const*>(rgba.data()), rgba.size());
            image.close();
            std::cout << "[history] pixels=" << rgba.size() / 4 << " step=" << step << std::endl;
        }
        uint64_t checksum = 0;
        for (size_t i = 0; i < outputs.size(); ++i)
        {
            std::vector<uint32_t> data(size / 4);
            auto token = backend.Readback(outputs[i], {reinterpret_cast<uint8_t*>(data.data()), size});
            Require(bool(token), "historical readback rejected");
            token->Wait();
            Require(token->IsReady(), "historical readback incomplete");
            for (uint32_t j = 0; j < data.size(); ++j)
            {
                Require(data[j] == i * 100000 + j + 33 + i, "historical value mismatch");
                checksum += data[j];
            }
        }
        std::cout << "[history] complete=" << step << " bytes=" << outputs.size() * size << " sum=" << checksum << std::endl;
    }
}
