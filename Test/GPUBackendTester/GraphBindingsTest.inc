// Included after GeneratedGraphTest.inc. No managed host or external assets required.
#include "BindingReadProbe.inc"
namespace graph_fixture
{
    void CheckBindingGrowth(castl::shared_ptr<ShaderStruct> const& first,
        castl::shared_ptr<ShaderStruct> const& second)
    {
        auto draw = DrawCall::New();
        auto batch = DrawCallBatch::New();
        auto const& buffers = draw.GetVertexBuffers();
        static_assert(std::is_same_v<decltype(draw.GetVertexBuffers()),
            castl::unordered_map<cacore::NameHash, BufferHandle> const&>);
        Require(buffers.empty() && batch.shaderStructs.empty() && batch.m_VertexInputDescs.empty(),
            "non-empty default bindings");
        auto key = [](int i) { return cacore::NameHash(("stream" + std::to_string(i)).c_str()); };
        for (int i = 0; i < 65; ++i)
        {
            auto name = key(i);
            draw.SetVertexBuffer(name, BufferHandle(CANAME("old"))).SetVertexBuffer(name, BufferHandle(name));
            batch.SetParam(name, first).SetParam(name, second)
                .VertexStream(name, Layout(true)).VertexStream(name, Layout(false));
            Require(buffers.size() == i + 1 && batch.shaderStructs.size() == buffers.size() &&
                batch.m_VertexInputDescs.size() == buffers.size(), "duplicate binding or stale map reference");
        }
        batch.DrawCall(draw);
        draw.SetVertexBuffer(key(0), BufferHandle(CANAME("changed")));
        cacore::HashObj<VertexInputsDescriptor> expected = Layout(false);
        for (int i = 0; i < 65; ++i)
        {
            auto name = key(i);
            auto const& actual = batch.m_VertexInputDescs.at(name);
            Require(batch.m_DrawCalls.front().GetVertexBuffers().at(name).GetName() == name.Get() &&
                batch.shaderStructs.at(name) == second && actual.Get() == expected.Get() &&
                actual.GetHash() == expected.GetHash(), "binding lost on replacement, growth or append");
        }
    }

    Graph SplitStreams(TestContext& ctx)
    {
        auto graph = castl::make_shared<GPUGraph>();
        auto passTint = ctx.pGPUBackend->CreateShaderStruct(CANAME("BindingTint"));
        auto batchTint = ctx.pGPUBackend->CreateShaderStruct(CANAME("BindingTint"));
        Require(passTint && batchTint, "missing BindingTint");
        passTint->SetValue(CANAME("gain"), 0.f);
        batchTint->SetValue(CANAME("gain"), 1.f);
        auto refs = batchTint.use_count();
        CheckBindingGrowth(passTint, batchTint);
        binding_read::Probe(passTint, batchTint);
        Require(batchTint.use_count() == refs, "binding table leaked shader references");

        auto batch = DrawCallBatch::New();
        batch.VertexStream(CANAME("p"), Layout(false))
            .VertexStream(CANAME("c"), VertexInputsDescriptor::Create(12, {
                VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")) }))
            .SetParam(CANAME("tint"), batchTint);
        for (int i = 0; i < 2; ++i)
        {
            float x = i ? .5f : -.5f;
            float r = i ? 0.f : 1.f, g = 1.f - r;
            std::array<float, 9> positions{x - .25f, -.25f, .5f, x + .25f, -.25f, .5f, x, .25f, .5f};
            std::array<float, 9> colors{r,g,0, r,g,0, r,g,0};
            BufferHandle p(i ? CANAME("rightPos") : CANAME("leftPos"));
            BufferHandle c(i ? CANAME("rightColor") : CANAME("leftColor"));
            graph->AllocBuffer(p, GPUBufferDescriptor::Create(3, 12)).ScheduleData(p, positions)
                .AllocBuffer(c, GPUBufferDescriptor::Create(3, 12)).ScheduleData(c, colors);
            auto draw = DrawCall::New();
            if (i) draw.SetVertexBuffer(CANAME("c"), c).SetVertexBuffer(CANAME("p"), p);
            else draw.SetVertexBuffer(CANAME("p"), p).SetVertexBuffer(CANAME("c"), c);
            batch.DrawCall(draw.Draw(3));
        }
        auto pass = RenderPass::New(CreateCaptureRT(ctx, size, size),
            AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 1, 1)));
        pass.SetShaderInfo({ CAPATH("Shaders/Test/TestGraphBindings") })
            .SetParam(CANAME("tint"), passTint).Batch(batch);
        batch.SetParam(CANAME("tint"), passTint);
        Require(pass.GetDrawCallBatches().front().shaderStructs.at(CANAME("tint")) == batchTint,
            "batch snapshot changed after rebinding");
        graph->Rast(pass);
        return graph;
    }
}

void TestGraphBindings(TestContext& ctx)
{
    using namespace graph_fixture;
    auto graph = SplitStreams(ctx);
    std::vector<uint8_t> first;
    for (int run = 0; run < 2; ++run)
    {
        auto scheduler = ctx.pThreadManager->NewScheduler();
        ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
        ctx.pGPUBackend->WaitIdle();
        bool ok = false;
        auto rgba = ReadbackRGBA(ctx, graph->GetRenderPasses()[0].GetAttachments()[0], size, size, &ok);
        Require(ok && PixelAtRGBA(rgba, size, size, 16, 32) == red &&
            PixelAtRGBA(rgba, size, size, 32, 32) == blue &&
            PixelAtRGBA(rgba, size, size, 48, 32) == green, "split streams or batch tint priority");
        Require(!run || rgba == first, "repeat submission changed split stream output");
        std::cout << "[graph-bindings] run=" << run << " rgba_hash=" << Fnv1aBytes(rgba) << std::endl;
        first = std::move(rgba);
    }
    // Missing tint must reject the whole pass before its black clear reaches the GPU.
    auto const& valid = graph->GetRenderPasses().front();
    auto const& target = valid.GetAttachments().front();
    auto missing = valid.GetDrawCallBatches().front();
    missing.shaderStructs.clear();
    auto invalid = castl::make_shared<GPUGraph>();
    invalid->Rast(RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)))
        .SetShaderInfo({ CAPATH("Shaders/Test/TestGraphBindings") }).Batch(missing));
    auto scheduler = ctx.pThreadManager->NewScheduler();
    ctx.pGPUBackend->ExecuteGraph(scheduler.get(), invalid);
    ctx.pGPUBackend->WaitIdle();
    bool ok = false;
    auto after = ReadbackRGBA(ctx, target, size, size, &ok);
    Require(ok && after == first, "missing shader binding reached GPU");
}
