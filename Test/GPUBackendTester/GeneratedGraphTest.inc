// Included in Main.cpp alongside the existing headless capture and host probe helpers.
namespace graph_fixture
{
    constexpr uint32_t size = 64;
    using Pixel = std::array<uint8_t, 4>;
    using Images = std::vector<std::vector<uint8_t>>;
    using Graph = castl::shared_ptr<GPUGraph>;
    constexpr Pixel red{255, 0, 0, 255}, green{0, 255, 0, 255};
    constexpr Pixel blue{0, 0, 255, 255}, black{0, 0, 0, 255};

    void Require(bool ok, std::string const& message)
    {
        if (!ok) throw std::runtime_error("Generated graph: " + message);
    }

    void CheckHandleNames(GPUGraph const& graph)
    {
        Require(graph.GetDataTransfers().size() == 1, "name probe group count");
        auto const& group = graph.GetDataTransfers().front();
        auto const& images = group.m_ImageDataUploads;
        auto const& buffers = group.m_BufferDataUploads;
        std::string const globe = "\xf0\x9f\x8c\x8f";
        std::vector<std::string> const expected = {
            "upload", "\xe7\xba\xb9\xe7\x90\x86" + globe, std::string("a\0b", 3), "\xef\xbf\xbd",
            std::string(251, 'x') + globe, std::string(252, 'x') + globe, std::string(253, 'x') + globe,
            std::string(4096, 'x')
        };
        Require(images.size() == expected.size() + 1 && buffers.size() == images.size(), "name probe count");
        Require(images[0].first.GetType() == ImageHandle::ImageType::External &&
            images[0].first.GetExternalManagedTexture() &&
            buffers[0].first.GetType() == BufferHandle::BufferType::External &&
            buffers[0].first.GetExternalManagedBuffer(), "lost external owner");
        for (size_t i = 0; i < expected.size(); ++i)
        {
            auto const& image = images[i + 1].first;
            auto const& buffer = buffers[i + 1].first;
            auto matches = [&](auto const& name) {
                return name.size() == expected[i].size() &&
                    std::equal(name.begin(), name.end(), expected[i].begin());
            };
            Require(image.GetType() == ImageHandle::ImageType::Internal && matches(image.GetName()) &&
                buffer.GetType() == BufferHandle::BufferType::Internal && matches(buffer.GetName()),
                "UTF-8 handle mismatch at index " + std::to_string(i));
        }
        std::cout << "[graph-name] verified external owners and UTF-8 bytes after GC" << std::endl;
    }

    VertexInputsDescriptor Layout(bool colors)
    {
        auto layout = VertexInputsDescriptor::Create(colors ? 24 : 12, {
            VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("POSITION"))
        });
        if (colors)
            layout.attributes.push_back(VertexAttribute::Create(12, VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")));
        return layout;
    }

    Graph NativePair(TestContext& ctx, size_t hint = 0, Graph snapshot = {}, bool transfer = false)
    {
        using Transfer = graphics_backend::detail::GraphRecordTransfer;
        auto graph = castl::make_shared<GPUGraph>();
        auto draw = DrawCall::New().Draw(3);
        auto batch = DrawCallBatch::New().VertexStream(CANAME("v"), Layout(true));
        batch.ReserveDrawCalls(hint);
        for (int i = 0; i < 2; ++i)
        {
            float x = i ? .5f : -.5f;
            float r = i ? 0.f : 1.f, g = 1.f - r;
            std::array<float, 18> data{
                x - .25f, -.25f, .5f, r, g, 0,
                x + .25f, -.25f, .5f, r, g, 0,
                x,         .25f, .5f, r, g, 0
            };
            BufferHandle vertices(i ? CANAME("right") : CANAME("left"));
            graph->AllocBuffer(vertices, GPUBufferDescriptor::Create(3, 24)).ScheduleData(vertices, data);
            draw.SetVertexBuffer(CANAME("v"), vertices);
            batch.DrawCall(draw);
            if (snapshot)
            {
                // Two zero vertices make the non-indexed right draw degenerate.
                // Only the indexed draw with base vertex 2 should turn it green.
                std::vector<float> padded(i * 12, 0.f);
                padded.insert(padded.end(), data.begin(), data.end());
                snapshot->AllocBuffer(vertices, GPUBufferDescriptor::Create(padded.size() / 6, 24))
                    .ScheduleData(vertices, padded);
            }
        }
        auto pass = RenderPass::New(CreateCaptureRT(ctx, size, size),
                AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 1, 1)))
            .SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") })
            .Batch(batch);
        graph->Rast(pass);
        if (snapshot)
        {
            BufferHandle ib(CANAME("ib"));
            constexpr std::array<uint32_t, 5> indices{0, 0, 0, 1, 2};
            snapshot->AllocBuffer(ib, GPUBufferDescriptor::Create(5, 4)).ScheduleData(ib, indices);
            draw.SetIndexBuffer(EIndexBufferType::e32, ib, 4).DrawIndexed(3, 2, 1, 2, 3);
            pass.SetAttachmentConfig(0, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)));
            if (transfer)
            {
                Transfer::Append(batch, std::move(draw));
                Transfer::Append(pass, std::move(batch));
                Transfer::Append(*snapshot, std::move(pass));
            }
            else
            {
                batch.DrawCall(draw);
                pass.Batch(batch);
                snapshot->Rast(pass);
                batch.DrawCall(DrawCall::New().Draw(99));
                pass.Batch(batch);
            }
        }
        return graph;
    }

    void CheckDepthOcclusion(TestContext& ctx)
    {
        using Transfer = graphics_backend::detail::GraphRecordTransfer;
        std::vector<uint8_t> reference;
        for (bool nearFirst : {false, true})
        {
            auto graph = castl::make_shared<GPUGraph>();
            auto color = CreateCaptureRT(ctx, size, size);
            ImageHandle depth(CANAME("occlusion"));
            graph->AllocImage(depth, GPUTextureDescriptor::Create(size, size, ETextureFormat::E_D32_SFLOAT));
            CPipelineStateObject state{};
            state.depthStencilStates = DepthStencilStates::NormalOpaque();
            auto pass = RenderPass::New(color, depth,
                AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 1, 1)),
                AttachmentConfig::ClearDepthStencil());
            pass.SetPipelineState(state).SetShaderInfo({ CAPATH("Shaders/Test/TestSimpleTriangle") });
            auto batch = DrawCallBatch::New().VertexStream(CANAME("v"), Layout(true));
            for (bool close : {nearFirst, !nearFirst})
            {
                float s = close ? .25f : .875f, z = close ? .25f : .75f;
                float r = close ? 1.f : 0.f, g = 1.f - r;
                std::array<float, 18> data{
                    -s, -s, z, r, g, 0,
                     s, -s, z, r, g, 0,
                     0,  s, z, r, g, 0
                };
                BufferHandle vertex(close ? CANAME("front") : CANAME("back"));
                graph->AllocBuffer(vertex, GPUBufferDescriptor::Create(3, 24)).ScheduleData(vertex, data);
                auto draw = DrawCall::New().SetVertexBuffer(CANAME("v"), vertex).Draw(3);
                Transfer::Append(batch, std::move(draw));
            }
            Transfer::Append(pass, std::move(batch));
            Transfer::Append(*graph, std::move(pass));
            auto scheduler = ctx.pThreadManager->NewScheduler();
            ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
            ctx.pGPUBackend->WaitIdle();
            bool ok = false;
            auto rgba = ReadbackRGBA(ctx, color, size, size, &ok);
            Require(ok && PixelAtRGBA(rgba, size, size, 32, 32) == red &&
                PixelAtRGBA(rgba, size, size, 42, 32) == green &&
                PixelAtRGBA(rgba, size, size, 2, 2) == blue, "D32 occlusion or coverage");
            Require(!nearFirst || reference == rgba, "depth output depends on draw order");
            reference = std::move(rgba);
        }
        std::cout << "[graph-fixture] verified D32 occlusion in both draw orders" << std::endl;
    }

    Graph NativeMixed(TestContext& ctx)
    {
        auto graph = castl::make_shared<GPUGraph>();
        BufferHandle quad(CANAME("quad")), ib(CANAME("ib"));
        ImageHandle depth(CANAME("depth"));
        auto params = ctx.pGPUBackend->CreateShaderStruct(CANAME("TestComputeBufferParams"));
        Require(params != nullptr, "missing TestComputeBufferParams");
        params->SetBuffer(CANAME("RWVertexBuffer"), quad);
        params->SetValue(CANAME("time"), 0.f);
        // Skip a prefix index. Each batch addresses a different half of the computed quad.
        constexpr std::array<uint32_t, 7> indices{0, 0, 1, 2, 2, 3, 0};
        graph->AllocBuffer(quad, GPUBufferDescriptor::Create(12, sizeof(float)))
            .AllocBuffer(ib, GPUBufferDescriptor::Create(indices.size(), 4))
            .AllocImage(depth, GPUTextureDescriptor::Create(size, size, ETextureFormat::E_D32_SFLOAT))
            .ScheduleData(ib, indices)
            .Comp(ComputeBatch::New().Dispatch(
                ComputeDispatch::Create({ CAPATH("Shaders/Test/TestComputeVertexBuffer") }, 1, 1, 1)
                    .SetParam(CANAME("computeParams"), params)));
        castl::vector<ImageHandle> colors{CreateCaptureRT(ctx, size, size), CreateCaptureRT(ctx, size, size)};
        auto pass = RenderPass::New(colors, depth)
            .SetAttachmentConfig(0, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 1, 1)))
            .SetAttachmentConfig(1, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)))
            .SetDepthAttachmentConfig(AttachmentConfig::ClearDepthStencil())
            .SetShaderInfo({ CAPATH("Shaders/Test/TestGraphMrt") });
        for (uint32_t offset : {1u, 4u})
            pass.Batch(DrawCallBatch::New().VertexStream(CANAME("v"), Layout(false))
                .DrawCall(DrawCall::New().SetVertexBuffer(CANAME("v"), quad)
                    .SetIndexBuffer(EIndexBufferType::e32, ib).DrawIndexed(3, 1, offset)));
        graph->Rast(pass);
        return graph;
    }

    void CheckDraw(DrawCall const& draw, char const* name, uint32_t indexOffset, bool snapshot = false)
    {
        auto const& vertices = draw.GetVertexBuffers();
        Require(vertices.size() == 1 && vertices.at(CANAME("v")).GetName() == name,
            std::string("unexpected vertex binding, expected ") + name);
        auto const& info = draw.GetDrawInfo();
        auto const& ib = draw.GetIndexBuffer();
        bool const indexed = indexOffset != 0;
        Require(info.drawIndexed == indexed && info.indexOffset == indexOffset &&
            info.indexCount == (indexed ? 3u : 0u) && info.vertexCount == (indexed ? 0u : 3u) &&
            info.instanceCount == (snapshot ? 2u : 1u) && info.vertexOffset == (snapshot ? 2u : 0u) &&
            info.firstInstanceID == (snapshot ? 3u : 0u), std::string("draw arguments for ") + name);
        Require(ib.IsValid() == indexed, "index binding presence");
        if (indexed) Require(ib.indexBufferType == EIndexBufferType::e32 &&
            ib.indexBufferHandle.GetName() == "ib" && ib.indexBufferOffset == (snapshot ? 4u : 0u),
            "index buffer format, identity or byte offset");
    }

    void CheckSnapshot(GPUGraph const& graph)
    {
        auto const& passes = graph.GetRenderPasses();
        using Stage = GPUGraph::EGraphStageType;
        Require(graph.GetGraphStages() == castl::vector<Stage>{Stage::eTransferPass, Stage::eRenderPass} &&
            graph.GetPassIndices() == castl::vector<uint32_t>{0, 0} && passes.size() == 1 &&
            passes[0].GetDrawCallBatches().size() == 2, "snapshot stages or batch count");
        for (size_t i = 0; i < 2; ++i)
        {
            auto const& draws = passes[0].GetDrawCallBatches()[i].m_DrawCalls;
            Require(draws.size() == 2 + i, "snapshot draw count");
            CheckDraw(draws[0], "left", 0);
            CheckDraw(draws[1], "right", 0);
            if (i) CheckDraw(draws[2], "right", 1, true);
        }
    }

    void CheckStructure(GPUGraph const& graph, bool mixed)
    {
        using Stage = GPUGraph::EGraphStageType;
        castl::vector<Stage> stages{Stage::eTransferPass};
        if (mixed) stages.push_back(Stage::eComputePass);
        stages.push_back(Stage::eRenderPass);
        Require(graph.GetGraphStages() == stages && graph.GetPassIndices() == castl::vector<uint32_t>(stages.size(), 0)
            && graph.GetFinalizePass().isEmpty(), "unexpected stage sequence or indices");
        Require(graph.GetDataTransfers().size() == 1 && graph.GetRenderPasses().size() == 1 &&
            graph.GetComputePasses().size() == (mixed ? 1 : 0), "unexpected pass counts");
        auto const& transfers = graph.GetDataTransfers()[0];
        Require(transfers.m_ImageDataUploads.empty() && transfers.m_BufferDataUploads.size() == (mixed ? 1 : 2),
            "upload count");
        for (size_t i = 0; i < transfers.m_BufferDataUploads.size(); ++i)
        {
            auto const& [buffer, ref] = transfers.m_BufferDataUploads[i];
            auto desc = graph.GetBufferManager().GetDescriptor(buffer.GetKey());
            auto expected = mixed ? GPUBufferDescriptor::Create(7, 4) : GPUBufferDescriptor::Create(3, 24);
            Require(buffer.GetName() == (mixed ? "ib" : i ? "right" : "left") && desc && *desc == expected &&
                ref.copied && ref.dstOffset == 0 && ref.dataSize == expected.SizeInByte(), "upload descriptor");
        }

        auto const& pass = graph.GetRenderPasses()[0];
        Require(pass.GetColorAttachmentCount() == (mixed ? 2 : 1) && pass.HasDepthAttachment() == mixed,
            "attachment count or depth");
        Require(pass.GetPipelineStates().m_ShaderInfo.path.Get() ==
            (mixed ? "Shaders/Test/TestGraphMrt" : "Shaders/Test/TestSimpleTriangle"), "raster shader");
        for (uint32_t i = 0; i < pass.GetColorAttachmentCount(); ++i)
        {
            auto tex = pass.GetAttachments()[i].GetExternalManagedTexture();
            Require(tex && tex->GetDescriptor() == GPUTextureDescriptor::Create(size, size, ETextureFormat::E_R8G8B8A8_UNORM),
                "invalid capture target");
            auto const& config = pass.GetAttachmentConfig(i);
            auto const& color = config.clearValue.color;
            Require(config.loadOp == EAttachmentLoadOp::eClear && config.storeOp == EAttachmentStoreOp::eStore &&
                color.r == 0 && color.g == 0 && color.b == (i ? 0 : 1) && color.a == 1, "color clear/store");
        }
        auto const& batches = pass.GetDrawCallBatches();
        Require(batches.size() == (mixed ? 2 : 1), "batch count");
        for (auto const& batch : batches)
        {
            Require(batch.m_VertexInputDescs.size() == 1 &&
                batch.m_VertexInputDescs.at(CANAME("v")).Get() == Layout(!mixed), "vertex layout");
            Require(batch.m_DrawCalls.size() == (mixed ? 1 : 2), "draw count");
        }
        if (!mixed)
        {
            CheckDraw(batches[0].m_DrawCalls[0], "left", 0);
            CheckDraw(batches[0].m_DrawCalls[1], "right", 0);
            return;
        }

        CheckDraw(batches[0].m_DrawCalls[0], "quad", 1);
        CheckDraw(batches[1].m_DrawCalls[0], "quad", 4);
        auto const& depth = pass.GetAttachments()[2];
        auto desc = graph.GetImageManager().GetDescriptor(depth.GetKey());
        auto const& clear = pass.GetAttachmentConfig(2);
        Require(depth.GetName() == "depth" && desc &&
            *desc == GPUTextureDescriptor::Create(size, size, ETextureFormat::E_D32_SFLOAT) &&
            clear.loadOp == EAttachmentLoadOp::eClear && clear.clearValue.depthStencil.depth == 1 &&
            clear.clearValue.depthStencil.stencil == 0, "depth descriptor or clear");
        auto const& dispatches = graph.GetComputePasses()[0].dispatchs;
        Require(dispatches.size() == 1, "dispatch count");
        auto const& dispatch = dispatches[0];
        Require(dispatch.x == 1 && dispatch.y == 1 && dispatch.z == 1 &&
            dispatch.m_ShaderInfo.path.Get() == "Shaders/Test/TestComputeVertexBuffer" &&
            dispatch.shaderStructs.at(CANAME("computeParams")) != nullptr, "compute entry or block");
    }

    void CheckParameters(TestContext& ctx, Graph const& graph, Graph const& sharedParents)
    {
        auto const& passes = graph->GetComputePasses();
        Require(graph->GetDataTransfers().size() == 1 && passes.size() == 2 &&
            passes[0].dispatchs.size() == 2 && passes[1].dispatchs.size() == 2,
            "expected two setter and two dictionary dispatches");
        auto const& uploads = graph->GetDataTransfers().front().m_BufferDataUploads;
        Require(uploads.size() == 7, "expected four outputs and three green-channel inputs");
        for (size_t i = 0; i < 4; ++i)
        {
            auto const& call = passes[i / 2].dispatchs[i % 2];
            Require(uploads[i].first.GetExternalManagedBuffer() &&
                call.m_ShaderInfo.path.Get() == "Shaders/Test/TestSnapshot" &&
                call.x == 1 && call.y == 1 && call.z == 1 && (i < 2 || call.kernelName == "computeMain"),
                "invalid managed snapshot output or kernel");
        }
        auto& backend = *ctx.pGPUBackend;
        auto scheduler = ctx.pThreadManager->NewScheduler();
        constexpr Pixel recordedRed{255, 37, 0, 255}, recordedBlue{0, 103, 255, 255};
        auto submit = [&](Graph const& work) {
            auto result = graphics_backend::ExecuteGraphDeferred(backend, scheduler.get(), work);
            Require(result.status == GraphStatus::Success && !result.Failed() && result.submissions &&
                (result.IsComplete() || (result.deferred && !result.points.Empty() &&
                    graphics_backend::WaitGraphPoints(backend, result.points, 10000000000ULL) == GPUWaitStatus::Complete)),
                "managed parameter graph failed to submit or complete");
        };
        auto read = [&](BufferHandle const& output) {
            Pixel actual{};
            auto readback = backend.Readback(output, actual);
            Require(bool(readback), "missing managed snapshot readback");
            readback->Wait();
            return actual;
        };
        for (int run = 0; run < 2; ++run)
        {
            // Even a skipped replay cannot inherit the previous successful pixels.
            auto poison = castl::make_shared<GPUGraph>();
            for (size_t i = 0; i < 4; ++i)
                poison->ScheduleData(uploads[i].first, Pixel{21, 23, 25, 27});
            submit(poison);
            submit(graph);
            for (size_t i = 0; i < 4; ++i)
            {
                auto actual = read(uploads[i].first);
                auto expected = i % 2 ? recordedBlue : recordedRed;
                std::string detail = std::string("api=") + (i < 2 ? "setter" : "dictionary") +
                    " run=" + std::to_string(run) + " output=" + std::to_string(i % 2) +
                    " rgba=" + std::to_string(actual[0]) + "," + std::to_string(actual[1]) +
                    "," + std::to_string(actual[2]) + "," + std::to_string(actual[3]);
                std::cout << "[graph-params] " << detail << std::endl;
                Require(actual == expected, "wrong snapshot " + detail);
            }
        }

        auto const& sharedPasses = sharedParents->GetComputePasses();
        Require(sharedParents->GetDataTransfers().size() == 1 && sharedPasses.size() == 1 &&
            sharedPasses.front().dispatchs.size() == 1, "missing surviving parent dispatch");
        auto const& sharedUploads = sharedParents->GetDataTransfers().front().m_BufferDataUploads;
        auto const& sharedDispatch = sharedPasses.front().dispatchs.front();
        Require(sharedUploads.size() == 3 && sharedUploads.front().first.GetExternalManagedBuffer() &&
            sharedDispatch.m_ShaderInfo.path.Get() == "Shaders/Test/TestSnapshot" &&
            sharedDispatch.x == 1 && sharedDispatch.y == 1 && sharedDispatch.z == 1,
            "invalid surviving parent output or kernel");
        submit(sharedParents);
        auto actual = read(sharedUploads.front().first);
        std::string detail = "shared-parent rgba=" + std::to_string(actual[0]) + "," +
            std::to_string(actual[1]) + "," + std::to_string(actual[2]) + "," + std::to_string(actual[3]);
        std::cout << "[graph-params] " << detail << std::endl;
        Require(actual == recordedRed, "wrong snapshot " + detail);
    }

    Images Execute(TestContext& ctx, Graph const& graph, bool mixed, char const* origin, bool snapshot = false)
    {
        if (snapshot) CheckSnapshot(*graph);
        else CheckStructure(*graph, mixed);
        auto scheduler = ctx.pThreadManager->NewScheduler();
        using Clock = std::chrono::steady_clock;
        auto start = Clock::now();
        ctx.pGPUBackend->ExecuteGraph(scheduler.get(), graph);
        auto submitted = Clock::now();
        ctx.pGPUBackend->WaitIdle();
        auto done = Clock::now();
        auto micros = [](auto t) { return std::chrono::duration<double, std::micro>(t).count(); };
        std::cout << "[graph-fixture] origin=" << origin << " mixed=" << mixed
            << " submit_us=" << micros(submitted - start) << " wait_idle_us=" << micros(done - submitted)
            << " raster=1 batches=" << (mixed || snapshot ? 2 : 1) << " draws=" << (snapshot ? 5 : 2) << std::endl;

        Images outputs;
        auto const& pass = graph->GetRenderPasses()[0];
        for (uint32_t i = 0; i < pass.GetColorAttachmentCount(); ++i)
        {
            bool ok = false;
            auto rgba = ReadbackRGBA(ctx, pass.GetAttachments()[i], size, size, &ok);
            Require(ok, "readback failed");
            auto check = [&](int x, int y, Pixel expected) {
                auto actual = PixelAtRGBA(rgba, size, size, float(x), float(y));
                if (actual != expected)
                    throw std::runtime_error(std::string(origin) + " target " + std::to_string(i) + " pixel " +
                        std::to_string(x) + "," + std::to_string(y) + " got " + std::to_string(actual[0]) + "," +
                        std::to_string(actual[1]) + "," + std::to_string(actual[2]) + "," + std::to_string(actual[3]));
            };
            check(2, 2, i || snapshot ? black : blue);
            if (mixed)
            {
                check(22, 32, i ? green : red);
                check(42, 32, i ? green : red);
            }
            else
            {
                check(16, 32, red);
                check(32, 32, snapshot ? black : blue);
                check(48, 32, green);
            }
            std::cout << "[graph-fixture] origin=" << origin << " mixed=" << mixed << " target=" << i
                << " rgba_hash=" << Fnv1aBytes(rgba) << std::endl;
            outputs.push_back(std::move(rgba));
        }
        return outputs;
    }
}

#include "GraphCapacityTest.inc"

void TestGeneratedGraph(TestContext& ctx)
{
    using namespace graph_fixture;
    CheckGraphCapacity();
    CheckDepthOcclusion(ctx);
    auto snapshot = castl::make_shared<GPUGraph>();
    auto source = NativePair(ctx, 0, snapshot);
    auto pair = Execute(ctx, source, false, "native");
    auto revised = Execute(ctx, snapshot, false, "snapshot", true);
    CheckLateHandleFailure(ctx, *source);
    Require(Execute(ctx, source, false, "native-repeat") == pair, "original changed after failure");
    Require(Execute(ctx, snapshot, false, "snapshot-repeat", true) == revised, "snapshot changed");
    auto moved = castl::make_shared<GPUGraph>();
    auto original = NativePair(ctx, 0, moved, true);
    Require(Execute(ctx, original, false, "pre-transfer") == pair, "transfer changed first graph");
    Require(Execute(ctx, moved, false, "transferred", true) == revised, "transfer changed second graph");
    for (size_t hint : {1u, 2u, 4u})
        Require(Execute(ctx, NativePair(ctx, hint), false, "reserved") == pair, "capacity changed pixels");
    auto withDepth = NativeMixed(ctx);
    auto mixed = Execute(ctx, withDepth, true, "native");
    Require(Execute(ctx, withDepth, true, "native-repeat") == mixed, "MRT repeat changed");
    std::cout << "[graph-fixture] verified native transfer and repeated snapshots" << std::endl;
    if (EnvTextA("CASCADED_GRAPH_PROBE") != "1") return;

    auto* host = ctx.pModuleManager->GetInstance<cs_script::IScriptHost>();
    Require(host && host->IsAvailable(), "managed host unavailable");
    struct RestoreOffscreen
    {
        std::string previous = EnvTextA("CASCADED_TEST_OFFSCREEN");
        ~RestoreOffscreen() { SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", previous.empty() ? nullptr : previous.c_str()); }
    } restore;
    SetEnvironmentVariableA("CASCADED_TEST_OFFSCREEN", "1");
    if (host->Tick(.016) != 1)
        throw std::runtime_error(std::string("Generated graph fixture Tick failed: ") + host->LastError());
    HostProbeReadings readings;
    Require(ReadHostProbeReadings("test_output/TestGeneratedGraph.log", "generated-graph", &readings),
        "no generated-graph probe");
    // The test host retains its graph leases until shutdown. No second Tick runs while borrowing them.
    auto borrow = [&](char const* key) {
        auto* ptr = reinterpret_cast<GPUGraph*>(static_cast<uintptr_t>(readings.U64(key)));
        Require(ptr != nullptr, std::string("missing graph ") + key);
        return Graph(ptr, [](GPUGraph*) {});
    };
    // Never submit this probe. Its destination offsets deliberately exceed 32 bits.
    auto uploads = borrow("uploadSelf");
    Require(uploads->GetDataTransfers().size() == 1, "unexpected upload group count");
    auto const& group = uploads->GetDataTransfers().front();
    auto const& bytes = uploads->GetUploadDataHolder().m_Data;
    auto copied = [&](auto const& records, uint64_t offset, Pixel expected) {
        if (records.size() != 1) return false;
        auto const& ref = records.front().second;
        return ref.copied && !ref.pData && ref.dstOffset == offset && ref.dataSize == expected.size() &&
            ref.dataIndex <= bytes.size() && expected.size() <= bytes.size() - ref.dataIndex &&
            std::equal(expected.begin(), expected.end(), bytes.data() + ref.dataIndex);
    };
    Require(bytes.size() == 8 && copied(group.m_ImageDataUploads, (1ULL << 33) + 12, {7,11,13,17}) &&
        copied(group.m_BufferDataUploads, (1ULL << 33) + 24, {19,23,29,31}), "span upload content or offset changed");
    std::cout << "[graph-upload] verified span copies after GC" << std::endl;
    CheckHandleNames(*borrow("namesSelf"));
    CheckParameters(ctx, borrow("parameterSelf"), borrow("sharedParameterSelf"));
    shader_upload_tests::CheckMatrices(*borrow("matricesSelf"), ctx.backendName == "vulkan");
    shader_upload_tests::Check(*borrow("writerSelf"), ctx.backendName == "vulkan");
    {
        auto graph = borrow("typedSelf");
        Require(graph->GetRenderPasses().size() == 2, "missing managed shader scene");
        for (auto const& recorded : graph->GetRenderPasses())
        {
            auto const& scene = recorded.FrozenParameters().at(CANAME("scene"));
            Require(scene && scene->IsFrozen() && scene->Parameters(), "missing managed shader snapshot");
            auto root = scene->Parameters()->Root();
            auto materials = root.Field("materials");
            for (uint32_t i = 0; i < 3; ++i)
            {
                auto image = materials.Element(i).Field("albedo").Image().GetExternalManagedTexture();
                Require(image && image->GetDescriptor().width == 3 + i * 2, "managed texture subscript or snapshot");
            }
            auto buffer = root.Field("weights").Buffer().GetExternalManagedBuffer();
            Require(buffer && buffer->GetDescriptor().count == 11 &&
                root.Field("light").Field("gain").Read<float>() == .375f, "managed nested value or weights");
        }
        std::cout << "[typed] managed snapshot textures=3,5,7 gain=0.375 weights=11" << std::endl;
    }
    for (int run = 0; run < 2; ++run)
    {
        Require(Execute(ctx, borrow("graphSelf"), false, "generated") == pair, "pair image differs from C++");
        Require(Execute(ctx, borrow("snapshotGraphSelf"), false, "generated-snapshot", true) == revised,
            "modified second graph differs from C++");
        Require(Execute(ctx, borrow("extraGraphSelf"), true, "generated") == mixed, "MRT images differ from C++");
    }
    std::cout << "[graph-fixture] verified repeated managed snapshots" << std::endl;
    std::cout << "[graph-fixture] verified snapshot and three byte-identical images" << std::endl;
}
