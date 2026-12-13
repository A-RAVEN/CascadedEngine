// Isolate transfer at each ownership boundary without instrumenting GPUGraph.
#include <GPUGraph.h>
#include <GPUBuffer.h>
#include <chrono>
#include <memory>
#include <utility>

namespace
{
    using namespace graphics_backend;
    using Transfer = graphics_backend::detail::GraphRecordTransfer;
    constexpr ViewRectData rect{0, 0, 64, 64};

    // A CPU-only object for the untimed ownership probe. No device is created.
    struct Witness final : GPUBuffer
    {
        GPUBufferDescriptor descriptor{3, 12};
        castl::string name;
        GPUBufferDescriptor const& GetDescriptor() const override { return descriptor; }
        void SetName(castl::string const& value) override { name = value; }
        castl::string const& GetName() const override { return name; }
    };

    template<int Level>
    void appendDraw(DrawCallBatch& batch, DrawCall& draw)
    {
        if constexpr (Level >= 1 && Level != 4) Transfer::Append(batch, std::move(draw));
        else batch.DrawCall(draw);
    }

    template<int Level>
    void appendBatch(RenderPass& pass, DrawCallBatch& batch)
    {
        if constexpr (Level >= 2) Transfer::Append(pass, std::move(batch));
        else pass.Batch(batch);
    }

    template<int Level>
    void appendPass(GPUGraph& graph, RenderPass& pass)
    {
        if constexpr (Level >= 3) Transfer::Append(graph, std::move(pass));
        else graph.Rast(pass);
    }

    // Keep the E1 Reserved fixture and timing boundaries. All validation and
    // destruction of the final graph are outside the recording interval.
    template<int Level>
    int timeRecording(uint32_t count, int binding, uint64_t* values)
    {
        using namespace std::chrono;
        GPUGraph graph;
        auto start = steady_clock::now();
        auto mark = [&](int segment) {
            const auto now = steady_clock::now();
            values[segment] = duration_cast<nanoseconds>(now - start).count();
            start = now;
        };
        {
            auto pass = RenderPass::New(ImageHandle(CANAME("BenchmarkColor")),
                AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)));
            auto batch = DrawCallBatch::New();
            batch.SetViewPort(rect).SetScissor(rect);
            batch.ReserveDrawCalls(count);
            BufferHandle buffer(CANAME("vertices"));
            for (uint32_t i = 0; i < count; ++i)
            {
                auto draw = DrawCall::New();
                if (binding == 1) draw.SetVertexBuffer(CANAME("v"), buffer);
                if (binding == 2) draw.SetVertexBuffer(CANAME("v"),
                    BufferHandle(cacore::NameHash(std::to_string(i).c_str())));
                draw.ViewPort(0, 0, 64, 64).Scissor(0, 0, 64, 64).Draw(3, 1, 3 * i, 0);
                appendDraw<Level>(batch, draw);
            }
            mark(0);
            appendBatch<Level>(pass, batch);
            mark(1);
            appendPass<Level>(graph, pass);
            mark(2);
        }
        mark(3);
        if (graph.GetGraphStages().size() != 1 || graph.GetPassIndices().at(0) != 0 ||
            graph.GetRenderPasses().size() != 1) return 1;
        auto const& draws = graph.GetRenderPasses().at(0).GetDrawCallBatches().at(0).m_DrawCalls;
        if (draws.size() != count) return 2;
        for (uint32_t i = 0; i < count; ++i)
        {
            auto const& buffers = draws[i].GetVertexBuffers();
            if (draws[i].GetDrawInfo().vertexOffset != 3 * i || buffers.size() != (binding ? 1u : 0u)) return 3;
            if (binding && buffers.at(CANAME("v")).GetName() !=
                (binding == 1 ? "vertices" : std::to_string(i))) return 4;
        }
        return 0;
    }

    // Observe the addresses before the source leaves scope. A shared external
    // buffer gives one independently measurable reference per live binding.
    template<int Level>
    int probe(uint32_t count, uint64_t* out)
    {
        std::weak_ptr<GPUBuffer> witness;
        out[0] = out[1] = out[2] = 0;
        {
            GPUGraph graph;
            {
                auto pass = RenderPass::New(ImageHandle(CANAME("BenchmarkColor")),
                    AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)));
                auto batch = DrawCallBatch::New();
                batch.ReserveDrawCalls(count);
                std::shared_ptr<GPUBuffer> buffer = std::make_shared<Witness>();
                witness = buffer;
                for (uint32_t i = 0; i < count; ++i)
                {
                    {
                        auto draw = DrawCall::New();
                        draw.SetVertexBuffer(CANAME("v"), BufferHandle(buffer)).Draw(3);
                        auto node = &draw.GetVertexBuffers().at(CANAME("v"));
                        appendDraw<Level>(batch, draw);
                        auto const& stored = batch.m_DrawCalls.back().GetVertexBuffers().at(CANAME("v"));
                        if (&stored == node) ++out[0];
                        else ++out[1];
                        if (witness.use_count() != long(i + 2 + (&stored != node))) return 5;
                    }
                    if (witness.use_count() != long(i + 2)) return 6;
                    ++out[2];
                }
                buffer.reset();
                out[3] = witness.use_count();
                auto const* draws = batch.m_DrawCalls.data();
                appendBatch<Level>(pass, batch);
                out[4] = pass.GetDrawCallBatches().at(0).m_DrawCalls.data() == draws;
                out[5] = witness.use_count();
                auto batches = pass.GetDrawCallBatches().data();
                draws = pass.GetDrawCallBatches().at(0).m_DrawCalls.data();
                appendPass<Level>(graph, pass);
                auto const& stored = graph.GetRenderPasses().at(0).GetDrawCallBatches();
                out[6] = stored.data() == batches;
                out[7] = stored.at(0).m_DrawCalls.data() == draws;
                out[8] = witness.use_count();
            }
            out[9] = witness.use_count();
        }
        out[10] = witness.use_count();
        out[11] = sizeof(DrawCall);
        return 0;
    }

    template<int Level>
    int run(uint32_t count, int binding, uint64_t* out)
    {
        return binding < 0 ? probe<Level>(count, out) : timeRecording<Level>(count, binding, out);
    }
}

// binding -1 performs an untimed ownership probe. Output is twelve uint64_t cells.
extern "C" __declspec(dllexport) int GraphBenchmarkTransfers(
    uint32_t count, int binding, int level, uint64_t* out) noexcept
{
    if (!out || !count || count > 10000 || binding < -1 || binding > 2) return -1;
    try
    {
        switch (level)
        {
        case 0: return run<0>(count, binding, out);
        case 1: return run<1>(count, binding, out);
        case 2: return run<2>(count, binding, out);
        case 3: return run<3>(count, binding, out);
        case 4: return run<4>(count, binding, out);
        default: return -2;
        }
    }
    catch (...) { return -3; }
}
