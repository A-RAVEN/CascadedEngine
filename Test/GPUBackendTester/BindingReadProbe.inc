// CPU-side raster binding probe, included inside the GPUBackendTester test translation unit.
namespace graph_fixture::binding_read
{
    using Name = cacore::NameHash;
    using Shader = castl::shared_ptr<ShaderStruct>;
    using Layouts = DrawCallBatch::VertexInputDescMap;
    static_assert(std::is_same_v<decltype(DrawCallBatch::shaderStructs), ShaderStructDic>);
    static_assert(std::is_same_v<decltype(DrawCallBatch::m_VertexInputDescs),
        castl::unordered_map<Name, cacore::HashObj<VertexInputsDescriptor>>>);
    static_assert(std::is_same_v<decltype(std::declval<RenderPass const&>().GetShaderStructs()),
        ShaderStructDic const&>);

    // Borrow only during traversal. No temporary table, iterator cache or reference count changes.
    template<class Map>
    auto Find(Map const& values, Name const& key) -> typename Map::mapped_type const*
    {
        auto it = values.find(key);
        return it == values.end() ? nullptr : &it->second;
    }

    template<class Fn>
    void Visit(DrawCall const& draw, Fn&& fn)
    {
        for (auto const& [key, value] : draw.GetVertexBuffers()) fn(key, value);
    }

    struct Keys
    {
        Name tint = CANAME("tint"), inherited = CANAME("inherited"), unknown = CANAME("unknown");
        std::vector<Name> order;
        explicit Keys(int width)
        {
            for (int i = 0; i < width; ++i)
                order.emplace_back(("stream" + std::to_string(i)).c_str());
        }
    };

    Graph Fixture(Keys const& keys, int draws, Shader const& passTint, Shader const& batchTint)
    {
        auto graph = castl::make_shared<GPUGraph>();
        auto pass = RenderPass::New(ImageHandle(CANAME("cpu-only")));
        pass.SetParam(keys.tint, passTint).SetParam(keys.inherited, passTint);
        for (int i = 0; i < draws; i += 8)
        {
            auto batch = DrawCallBatch::New();
            if (!keys.order.empty()) batch.SetParam(keys.tint, batchTint);
            auto draw = DrawCall::New();
            for (size_t j = 0; j < keys.order.size(); ++j)
            {
                auto const& name = keys.order[j];
                batch.VertexStream(name, Layout(j % 2 != 0));
                if (keys.order.size() == 8 && j == 1) continue;
                draw.SetVertexBuffer(name, BufferHandle(name));
            }
            if (keys.order.size() == 8)
                draw.SetVertexBuffer(CANAME("lateA"), BufferHandle(CANAME("lateA")))
                    .SetVertexBuffer(CANAME("lateB"), BufferHandle(CANAME("lateB")));
            for (int j = 0; j < 8; ++j) batch.DrawCall(draw.Draw(3));
            pass.Batch(batch);
        }
        graph->Rast(pass);
        return graph;
    }

    template<bool indirect>
    Shader const* Parameter(RenderPass const& pass, DrawCallBatch const& batch, Name const& name)
    {
        if constexpr (indirect)
        {
            auto value = Find(batch.shaderStructs, name);
            return value ? value : Find(pass.GetShaderStructs(), name);
        }
        auto value = batch.shaderStructs.find(name);
        if (value != batch.shaderStructs.end()) return &value->second;
        auto fallback = pass.GetShaderStructs().find(name);
        return fallback == pass.GetShaderStructs().end() ? nullptr : &fallback->second;
    }

    template<bool indirect, class Fn>
    void Streams(Keys const& keys, DrawCallBatch const& batch, DrawCall const& draw, Fn&& emit)
    {
        auto const& buffers = draw.GetVertexBuffers();
        auto const& descs = batch.m_VertexInputDescs;
        for (size_t i = 0; i < keys.order.size(); ++i)
        {
            auto const& name = keys.order[i];
            if constexpr (indirect)
            {
                auto desc = Find(descs, name);
                auto buffer = Find(buffers, name);
                if (desc && buffer) emit(i, desc, *buffer);
            }
            else
            {
                auto desc = descs.find(name);
                auto buffer = buffers.find(name);
                if (desc != descs.end() && buffer != buffers.end()) emit(i, &desc->second, buffer->second);
            }
        }
        auto slot = keys.order.size();
        auto append = [&](Name const& name, BufferHandle const& buffer) {
            for (auto const& key : keys.order) if (key == name) return;
            emit(slot++, nullptr, buffer);
        };
        if constexpr (indirect) Visit(draw, append);
        else for (auto const& [name, buffer] : buffers) append(name, buffer);
    }

    template<bool indirect>
    uint64_t Read(GPUGraph const& graph, Keys const& keys, Shader const& batchTint)
    {
        uint64_t hash = 1;
        for (auto const& pass : graph.GetRenderPasses())
            for (auto const& batch : pass.GetDrawCallBatches())
            {
                for (auto key : { &keys.tint, &keys.inherited, &keys.unknown })
                {
                    auto value = Parameter<indirect>(pass, batch, *key);
                    hash = hash * 131 + (!value ? 0 : (*value == batchTint ? 2 : 1));
                }
                for (auto const& draw : batch.m_DrawCalls)
                {
                    hash = hash * 131 + 3;
                    Streams<indirect>(keys, batch, draw,
                        [&](size_t slot, Layouts::mapped_type const* desc, BufferHandle const& buffer) {
                            hash = hash * 131 + slot;
                            hash = hash * 131 + (desc ? desc->GetHash() : 0);
                            hash = hash * 131 + buffer.GetKey().GetHash();
                        });
                }
            }
        return hash;
    }

    void Check(Shader const& passTint, Shader const& batchTint)
    {
        Keys keys(8);
        auto graph = Fixture(keys, 8, passTint, batchTint);
        auto const& pass = graph->GetRenderPasses().front();
        auto const& batch = pass.GetDrawCallBatches().front();
        auto const& draw = batch.m_DrawCalls.front();
        Require(Parameter<true>(pass, batch, keys.tint) == &batch.shaderStructs.at(keys.tint)
            && Parameter<true>(pass, batch, keys.inherited) == &pass.GetShaderStructs().at(keys.inherited)
            && !Parameter<true>(pass, batch, keys.unknown), "invalid parameter lookup or borrow");
        std::vector<BufferHandle const*> extras;
        for (auto const& [name, buffer] : draw.GetVertexBuffers())
            if (name == CANAME("lateA") || name == CANAME("lateB")) extras.push_back(&buffer);
        std::vector<size_t> slots;
        Streams<true>(keys, batch, draw,
            [&](size_t slot, Layouts::mapped_type const* desc, BufferHandle const& buffer) {
                slots.push_back(slot);
                if (slot < 8)
                {
                    auto const& name = keys.order.at(slot);
                    Require(desc == &batch.m_VertexInputDescs.at(name) &&
                        &buffer == &draw.GetVertexBuffers().at(name), "stream lookup copied or misplaced a value");
                }
                else Require(!desc && &buffer == extras.at(slot - 8), "fallback order changed");
            });
        Require(slots == std::vector<size_t>{0, 2, 3, 4, 5, 6, 7, 8, 9}, "stream slots shifted");
        Require(Read<true>(*graph, keys, batchTint) == Read<false>(*graph, keys, batchTint),
            "read results differ");
    }

    void Probe(Shader const& passTint, Shader const& batchTint)
    {
        Check(passTint, batchTint);
        auto mode = std::getenv("CASCADED_BINDING_READ");
        if (!mode) return;
        std::string variant(mode);
        Require(variant == "direct" || variant == "borrow", "invalid binding probe");
        auto read = variant == "borrow" ? Read<true> : Read<false>;
        using Clock = std::chrono::steady_clock;
        for (int count : { 256, 4096 })
            for (int width : { 0, 1, 2, 8 })
            {
                Keys keys(width);
                auto graph = Fixture(keys, count, passTint, batchTint);
                auto expected = Read<false>(*graph, keys, batchTint);
                Require(graph->GetRenderPasses().front().GetDrawCallBatches().size() * 8 == count &&
                    Read<true>(*graph, keys, batchTint) == expected, "binding fixture mismatch");
                std::ostringstream out;
                out << "EXEC_RESULT {\"case\":\"streams" << width << "\",\"n\":" << count
                    << ",\"variant\":\"" << variant << "\",\"workers\":0,\"participants\":1,"
                    << "\"checksum\":\"" << expected << "\",\"checks\":{\"slots\":true,\"borrow\":true},"
                    << "\"metrics\":{\"total_ns\":[";
                for (int i = -8; i < 32; ++i)
                {
                    auto start = Clock::now();
                    auto hash = read(*graph, keys, batchTint);
                    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
                    Require(expected == hash, "changed read checksum");
                    if (i >= 0) out << (i ? "," : "") << ns;
                }
                out << "]}}";
                std::cerr << '\n' << out.str() << std::endl;
            }
    }
}
