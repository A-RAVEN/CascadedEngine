// Isolated GPUBackendTester workload. No worker sees a GPUGraph or a backend handle.
namespace prepared_test
{
    using namespace draw_preparation;
    using graph_fixture::Graph;
    using graph_fixture::Require;
    using Clock = std::chrono::steady_clock;
    using Pixels = std::vector<uint8_t>;
    using Packets = std::vector<Packet>;
    constexpr uint32_t extent = 64;
    constexpr int samples = 20;

    uint64_t Ns(Clock::time_point a, Clock::time_point b)
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count();
    }

    // Independent scalar reference. Do not share the producer's offsets or merge order.
    Packets Reference(uint32_t count)
    {
        Packets result(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            auto& p = result[i];
            p.ordinal = i;
            p.key = i % 14 / 2;
            constexpr float dx[]{-.375f, .375f, 0};
            for (int j = 0; j < 3; ++j)
            {
                p.positions[3 * j] = (i % 2 - .5f) + dx[j];
                p.positions[3 * j + 1] = (i / 2 % 2 - .5f) + (j == 2 ? .375f : -.375f);
                p.positions[3 * j + 2] = .5f;
                p.colors[3 * j + i % 3] = 1;
            }
        }
        return result;
    }

    struct Streams
    {
        std::vector<float> positions, colors;
        std::vector<uint32_t> order;
        explicit Streams(const Packets& packets, bool sourceOrdinals = false)
        {
            order.reserve(packets.size());
            positions.reserve(9 * packets.size());
            colors.reserve(9 * packets.size());
            for (auto const& p : packets)
            {
                order.push_back(sourceOrdinals ? static_cast<uint32_t>(order.size()) : p.ordinal);
                positions.insert(positions.end(), p.positions, p.positions + 9);
                colors.insert(colors.end(), p.colors, p.colors + 9);
            }
            std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
                return packets.at(a).key < packets.at(b).key;
            });
        }
    };

    struct Owner
    {
        TestContext& ctx;
        const DWORD thread = GetCurrentThreadId();
        ImageHandle target = CreateCaptureRT(ctx, extent, extent);
        castl::shared_ptr<ShaderStruct> zero = ctx.pGPUBackend->CreateShaderStruct(CANAME("PreparedTint"));
        castl::shared_ptr<ShaderStruct> one = ctx.pGPUBackend->CreateShaderStruct(CANAME("PreparedTint"));
        castl::shared_ptr<TaskScheduler> scheduler = ctx.pThreadManager->NewScheduler();
        uint32_t submitted = 0;

        explicit Owner(TestContext& c) : ctx(c)
        {
            Require(zero && one, "missing prepared tint");
            zero->SetValue(CANAME("gain"), 0.f);
            one->SetValue(CANAME("gain"), 1.f);
        }

        Graph Record(const Streams& data) const
        {
            if (thread != GetCurrentThreadId()) throw std::runtime_error("Concurrent graph writer");
            auto graph = castl::make_shared<GPUGraph>();
            auto pass = RenderPass::New(target, AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)));
            if (!data.order.empty())
            {
                BufferHandle pos(CANAME("preparedPositions")), color(CANAME("preparedColors"));
                auto desc = GPUBufferDescriptor::Create(static_cast<uint32_t>(data.order.size() * 3), 12);
                graph->AllocBuffer(pos, desc).ScheduleData(pos, data.positions)
                    .AllocBuffer(color, desc).ScheduleData(color, data.colors);
                auto batch = DrawCallBatch::New();
                batch.ReserveDrawCalls(static_cast<uint32_t>(data.order.size()));
                batch.VertexStream(CANAME("p"), graph_fixture::Layout(false))
                    .VertexStream(CANAME("c"), VertexInputsDescriptor::Create(12, {
                        VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, CANAME("COLOR")) }))
                    .SetParam(CANAME("tint"), zero).SetParam(CANAME("tint"), one);
                for (uint32_t i : data.order)
                    batch.DrawCall(DrawCall::New().SetVertexBuffer(CANAME("p"), color)
                        .SetVertexBuffer(CANAME("p"), pos).SetVertexBuffer(CANAME("c"), color).Draw(3, 1, 3 * i));
                pass.SetShaderInfo({ CAPATH("Shaders/Test/TestPreparedDraw") })
                    .SetPipelineState({ {}, {}, ColorAttachmentsBlendStates::AlphaTransparent() })
                    .SetParam(CANAME("tint"), zero).Batch(batch);
            }
            graph->Rast(pass);
            return graph;
        }

        void Validate(GPUGraph const& graph, const Packets& expected) const
        {
            using Stage = GPUGraph::EGraphStageType;
            castl::vector<Stage> stages;
            if (!expected.empty()) stages.push_back(Stage::eTransferPass);
            stages.push_back(Stage::eRenderPass);
            Require(graph.GetGraphStages() == stages && graph.GetPassIndices() == castl::vector<uint32_t>(stages.size(), 0)
                && graph.GetRenderPasses().size() == 1 && graph.GetFinalizePass().isEmpty(), "pass order");
            auto const& pass = graph.GetRenderPasses()[0];
            auto const& batches = pass.GetDrawCallBatches();
            Require(pass.GetColorAttachmentCount() == 1 && pass.GetAttachments()[0].GetExternalManagedTexture()
                == target.GetExternalManagedTexture() && pass.GetAttachmentConfig(0).loadOp == EAttachmentLoadOp::eClear,
                "attachment mismatch");
            if (expected.empty())
            {
                Require(batches.empty() && graph.GetDataTransfers().empty(), "unexpected empty draw");
                return;
            }
            Require(batches.size() == 1 && pass.GetPipelineStates().m_ShaderInfo.path.Get() == "Shaders/Test/TestPreparedDraw"
                && pass.GetShaderStructs().at(CANAME("tint")) == zero && batches[0].shaderStructs.at(CANAME("tint")) == one,
                "batch tint override");
            auto const& calls = batches[0].m_DrawCalls;
            Require(calls.size() == expected.size(), "lost draws");
            size_t index = 0;
            for (uint32_t key = 0; key < 7; ++key)
                for (auto const& p : expected)
                {
                    if (p.key != key) continue;
                    auto const& call = calls[index++];
                    auto const& d = call.GetDrawInfo();
                    auto const& bindings = call.GetVertexBuffers();
                    Require(!d.drawIndexed && d.instanceCount == 1 && !d.firstInstanceID && d.vertexCount == 3 &&
                        d.vertexOffset == 3 * p.ordinal && bindings.size() == 2 &&
                        bindings.at(CANAME("p")).GetName() == "preparedPositions" &&
                        bindings.at(CANAME("c")).GetName() == "preparedColors", "unstable transparency or stale vertex stream");
                }
            auto const& uploads = graph.GetDataTransfers().at(0).m_BufferDataUploads;
            Require(uploads.size() == 2, "missing upload");
            auto const& bytes = graph.GetUploadDataHolder().m_Data;
            for (int channel = 0; channel < 2; ++channel)
            {
                auto const& [buffer, ref] = uploads[channel];
                Require(buffer.GetName() == (channel ? "preparedColors" : "preparedPositions") &&
                    ref.copied && !ref.dstOffset && ref.dataSize == expected.size() * 36 &&
                    ref.dataIndex + ref.dataSize <= bytes.size(), "invalid upload range");
                for (auto const& p : expected)
                    Require(!memcmp(bytes.data() + ref.dataIndex + p.ordinal * 36,
                            channel ? p.colors : p.positions, 36), "draw payload mismatch");
            }
        }

        Pixels Read() const
        {
            bool ok = false;
            auto result = ReadbackRGBA(ctx, target, extent, extent, &ok);
            Require(ok && result.size() == extent * extent * 4, "draw readback unavailable");
            return result;
        }

        using Times = std::array<uint64_t, 8>;
        Times Submit(const Graph& graph, Clock::time_point begin, Clock::time_point prepared,
                     Clock::time_point merged, Stats stats)
        {
            auto built = Clock::now();
            auto& backend = *ctx.pGPUBackend;
            auto result = graphics_backend::ExecuteGraphDeferred(backend, scheduler.get(), graph);
            auto issued = Clock::now();
            ++submitted;
            Require(!result.Failed() && !result.points.Empty(), "missing graph completion");
            Require(graphics_backend::WaitGraphPoints(backend, result.points, 10000000000ULL) == GPUWaitStatus::Complete,
                    "draw completion timeout");
            auto end = Clock::now();
            return {Ns(begin, end), stats.prepareNs, stats.joinNs, Ns(begin, prepared),
                    Ns(prepared, merged), Ns(merged, built), Ns(built, issued), Ns(issued, end)};
        }
    };

    template<size_t N>
    void WriteMetrics(std::ostream& out, const TestContext& ctx, std::string_view variant,
        uint32_t workers, uint64_t peak, uint32_t count, uint64_t checksum,
        const std::array<Owner::Times, N>& timings)
    {
        out << "EXEC_RESULT {\"case\":\"" << ctx.backendName.c_str() << "\",\"variant\":\"" << variant
            << "\",\"workers\":" << workers << ",\"participants\":" << peak << ",\"n\":" << count
            << ",\"checksum\":\"" << checksum << "\",\"metrics\":{";
        const char* names[]{"total_ns","prepare_ns","join_ns","cpu_ns","merge_ns","record_ns","submit_ns","wait_ns"};
        for (size_t m = 0; m < std::size(names); ++m)
        {
            out << (m ? ",\"" : "\"") << names[m] << "\":[";
            for (size_t i = 0; i < N; ++i) out << (i ? "," : "") << timings[i][m];
            out << ']';
        }
    }
}

#include "VisibilityPreparation.inc"

void TestDrawPreparation(TestContext& ctx)
{
    using namespace prepared_test;
    char requested[64]{};
    auto length = GetEnvironmentVariableA("CA_DRAW_VARIANT", requested, sizeof(requested));
    Require(length < sizeof(requested), "invalid preparation variant length");
    std::string_view variant = length ? requested : "serial";
    const auto reported = variant;
    const bool compact = variant.starts_with("compact-");
    if (compact) variant.remove_prefix(8);
    const bool managed = variant == "managed-serial" || variant == "managed-switch";
    Require(managed || variant == "serial" || variant == "graph" || variant == "parallel" || variant == "execution",
            "unrecognized preparation variant");
    auto& pool = *ctx.pThreadManager;
    auto workers = pool.BackgroundWorkerCount();
    Require(workers > 0, "draw test needs workers");
    if (GetEnvironmentVariableW(L"CA_VISIBILITY_SCENE", nullptr, 0))
        return TestVisibility(ctx, variant, managed, compact, reported);
    Require(!compact, "compact preparation requires a scene");
    std::unique_ptr<Managed> bridge;
    if (managed) bridge = std::make_unique<Managed>(pool);
    Owner owner(ctx);

    auto prepare = [&](Packets& packets, int mode, Stats& stats) {
        const auto count = static_cast<uint32_t>(packets.size());
        if (bridge) return bridge->Prepare(variant == "managed-switch", count, mode, packets.data(), stats);
        return PrepareNative(pool, variant, count, mode, packets, stats);
    };

    for (uint32_t n : {0u, 17u, 257u})
    {
        auto const reference = Reference(n);
        auto baseline = [&](bool perturb) {
            Streams data(reference);
            if (perturb) std::reverse(data.order.begin(), data.order.end());
            auto graph = owner.Record(data);
            if (!perturb) owner.Validate(*graph, reference);
            auto now = Clock::now();
            owner.Submit(graph, now, now, now, {});
            return owner.Read();
        };
        auto pixels = baseline(false);
        size_t visible = 0;
        for (size_t i = 0; i < pixels.size(); i += 4)
            visible += (pixels[i] || pixels[i + 1] || pixels[i + 2]) ? 1 : 0;
        Require(n ? visible > 100 && visible < extent * extent : !visible, "blank or invalid baseline");
        if (n == 17)
        {
            Require(baseline(true) != pixels, "translucent order had no visible effect");
            for (int mode : {2, 3})
            {
                auto before = owner.submitted;
                auto sentinel = reference;
                sentinel.front().ordinal = 999;
                auto untouched = sentinel;
                Stats stats;
                Require(!prepare(sentinel, mode, stats) && sentinel == untouched &&
                        owner.submitted == before, "interrupted preparation published or submitted");
            }
        }

        std::array<Owner::Times, samples> timings;
        uint64_t peak = 0;
        for (int i = -4; i < samples; ++i)
        {
            Stats stats;
            auto begin = Clock::now();
            Packets packets(n);
            bool complete = prepare(packets, i == -4 && n ? 1 : 0, stats);
            auto prepared = Clock::now();
            Require(complete, "incomplete preparation");
            Streams data(packets);
            auto merged = Clock::now();
            auto graph = owner.Record(data);
            auto measured = owner.Submit(graph, begin, prepared, merged, stats);
            Require(packets == reference && stats.participants <= workers + 1 &&
                    (n == 0) == (stats.participants == 0), "invalid prepared records or participants");
            owner.Validate(*graph, reference);
            Require(owner.Read() == pixels, "candidate output differs from serial RGBA");
            if (i >= 0)
            {
                timings[i] = measured;
                peak = (std::max)(peak, stats.participants);
            }
        }

        std::ostringstream out;
        WriteMetrics(out, ctx, variant, workers, peak, n, Fnv1aBytes(pixels), timings);
        out << "},\"checks\":{\"verified\":1,\"pixels\":" << visible
            << ",\"stable\":" << samples << ",\"reversed\":" << (n ? 1 : 0)
            << ",\"interrupted\":" << (n == 17 ? 2 : 0) << ",\"stale_submissions\":0}}";
        // GPUBackendTester redirects stdout to its headless log. Keep measurements on the process pipe.
        std::cerr << '\n' << out.str() << std::endl;
    }
    if (bridge) bridge->Close();
    ctx.pGPUBackend->WaitIdle();
    Require(owner.zero.use_count() == 1 && owner.one.use_count() == 1, "graph held shader owners after idle");
}
