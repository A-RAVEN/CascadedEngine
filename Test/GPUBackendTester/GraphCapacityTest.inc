namespace graph_fixture
{
    void CheckLateHandleFailure(TestContext& ctx, GPUGraph& graph)
    {
        auto texture = CreateCaptureRT(ctx, size, size).GetExternalManagedTexture();
        auto refs = texture.use_count();
        auto token = graphics_backend__GPUGraph_registerStrongHandle(&graph, texture, "graphics_backend::GPUTexture");
        Require(token && texture.use_count() == refs + 1, "failed to register test attachment");
        auto stages = graph.GetGraphStages();
        auto indices = graph.GetPassIndices();
        auto count = graph.GetRenderPasses().size();
        // A live external target and a complete first draw precede a null external
        // vertex-buffer token. A malformed wire prefix would report 1010 instead.
        constexpr uint32_t append = 360413930u, create = 3430595283u;
        constexpr uint32_t draw = 3022190286u, bind = 49540544u;
        uint32_t block[]{
            0x32525047u, 3520593689u, 104u,
            374812188u, 1u, uint32_t(token), uint32_t(token >> 32), 0u,
            1482369461u, 76u, 2954184050u,
            append, 24u, create, draw, 3u, 1u, 0u, 0u,
            append, 32u, create, bind, 4u, 0x74736574u, 1u, 0u, 0u, 0u
        };
        graphics_backend__GPUGraph__Rast(&graph, reinterpret_cast<uint8_t const*>(block), sizeof(block));
        auto error = graphics_backend__GPUGraph__LastErrorCode(&graph);
        graphics_backend__GPUGraph__ReleaseHandle(&graph, token);
        Require(error == graphics_backend__GPUGraph_ERROR_BAD_OBJECT_HANDLE &&
            graph.GetGraphStages() == stages && graph.GetPassIndices() == indices &&
            graph.GetRenderPasses().size() == count && texture.use_count() == refs,
            "late handle failure changed the graph or retained an uncommitted attachment");
    }

    // Exercise the actual generated ABI with a local graph and named resources only.
    // The valid blocks are positive controls for every corruption below.
    void CheckGraphCapacity()
    {
        for (size_t hint : {0u, 1u, 2u, 4u})
        {
            auto batch = DrawCallBatch::New();
            batch.ReserveDrawCalls(hint);
            auto capacity = batch.m_DrawCalls.capacity();
            Require(batch.m_DrawCalls.empty() && capacity >= hint, "reserve appended records or ignored hint");
            for (uint32_t i = 0; i < 2; ++i)
            {
                batch.DrawCall(DrawCall::New().Draw(3 + i));
                if (i < hint) Require(batch.m_DrawCalls.capacity() == capacity, "growth within hint");
            }
            batch.ReserveDrawCalls(0);
            Require(batch.m_DrawCalls.size() == 2 && batch.m_DrawCalls[0].GetDrawInfo().vertexCount == 3 &&
                batch.m_DrawCalls[1].GetDrawInfo().vertexCount == 4, "hint changed append semantics");
        }

        GPUGraph graph;
        auto submit = [&](auto const& block, bool valid, char const* reason) {
            auto const count = graph.GetRenderPasses().size() + (valid ? 1u : 0u);
            graphics_backend__GPUGraph__Rast(&graph, reinterpret_cast<uint8_t const*>(block.data()),
                block.size() * sizeof(block.front()));
            auto error = graphics_backend__GPUGraph__LastErrorCode(&graph);
            Require(error == (valid ? 0 : graphics_backend__GPUGraph_ERROR_BAD_BLOCK_PAYLOAD), reason);
            Require(graph.GetRenderPasses().size() == count && graph.GetGraphStages().size() == count &&
                graph.GetPassIndices().size() == count, reason);
            for (size_t i = 0; i < count; ++i)
            {
                auto const& batches = graph.GetRenderPasses()[i].GetDrawCallBatches();
                Require(graph.GetGraphStages()[i] == GPUGraph::EGraphStageType::eRenderPass &&
                    graph.GetPassIndices()[i] == i && batches.size() == 1 && batches[0].m_DrawCalls.size() == 2 &&
                    batches[0].m_DrawCalls[0].GetDrawInfo().vertexCount == 3 &&
                    batches[0].m_DrawCalls[1].GetDrawInfo().vertexCount == 4, reason);
            }
        };

        // Field codec v1. Its native writer omits input-only arrays, so explicitly
        // encode the packed pipeline: empty path, depth, raster, 8 blends, MSAA,
        // topology and two rectangles. All sizes below are wire sizes, not sizeof.
        using Codec = cacore::codegen::CodeGenBindingCodec<RenderPass>;
        std::vector<uint8_t> fields;
        auto zero = [&](size_t bytes) { fields.insert(fields.end(), bytes, uint8_t{}); };
        auto put = [&](auto value) { Codec::WriteValue(fields, value); };
        constexpr size_t pipelineBytes = 8 + 63 + 18 + 8 * 26 + 4 + 4 + 32;
        put(1u);
        put(Codec::kTypeNameHash);
        put(Codec::kLayoutHash);
        zero(pipelineBytes + 16); // pass pipeline, empty parameters and attachment configs
        put(uint64_t{1});
        zero(pipelineBytes);
        auto const drawCount = fields.size();
        put(uint64_t{2});
        for (auto vertices : {3u, 4u})
        {
            zero(8); // empty vertex bindings
            put(2u); // invalid index buffer
            zero(16 + 5 + 1 + 12); // handle and name, index format and offset, indexed flag, draw prefix
            put(vertices);
            put(0u);
            put(1u);
            zero(32); // viewport and scissor
        }
        zero(16 + 32 + 8 + 1 + 8); // batch maps and rectangles, attachments, depth flag, name
        submit(fields, true, "field control failed");
        for (uint64_t count : {UINT64_MAX, UINT64_MAX / sizeof(DrawCall) + 1, uint64_t{200}})
        {
            auto bad = fields;
            std::memcpy(bad.data() + drawCount, &count, sizeof(count));
            submit(bad, false, "invalid field count");
        }
        auto shortFields = fields;
        shortFields.pop_back();
        submit(shortFields, false, "truncated field suffix");
        submit(fields, true, "field recovery failed");

        // Frozen GPR2 wire fixture. New("test"), then one batch with two draws.
        constexpr uint32_t append = 360413930u, create = 3430595283u, draw = 3022190286u;
        std::vector<uint32_t> replay{
            0x32525047u, 3520593689u, 100u,
            374812188u, 0u, 0u, 0u, 4u, 0x74736574u,
            1482369461u, 68u, 2954184050u,
            append, 24u, create, draw, 3u, 1u, 0u, 0u,
            append, 24u, create, draw, 4u, 1u, 0u, 0u
        };
        submit(replay, true, "GPR2 control failed");
        auto bad = replay;
        bad.pop_back();
        submit(bad, false, "truncated GPR2 root");
        bad = replay;
        bad[21] = UINT32_MAX;
        submit(bad, false, "GPR2 draw outside batch");
        bad[21] = 20u;
        submit(bad, false, "truncated last draw");
        bad = replay;
        bad[20] = UINT32_MAX;
        submit(bad, false, "unknown batch command");
        bad = replay;
        bad[23] = UINT32_MAX;
        submit(bad, false, "unknown command inside last draw");
        submit(replay, true, "GPR2 recovery failed");
        std::cout << "[graph-fixture] verified capacity and atomic rejection" << std::endl;
    }
}
