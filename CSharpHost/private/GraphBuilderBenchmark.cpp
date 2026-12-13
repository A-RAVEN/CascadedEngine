// CPU-only benchmark paired with GraphBuilderBenchmark.cs. Nothing is submitted
// to a backend. Both C++ paths call the same public builders as the replay.
#include <GPUGraph.h>
#include <chrono>
#include <optional>
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

namespace
{
    using namespace graphics_backend;

    constexpr char target[] = "BenchmarkColor";
    constexpr ViewRectData rect{0, 0, 64, 64};

    void RecordNative(GPUGraph& graph, uint32_t count)
    {
        auto pass = RenderPass::New(ImageHandle(cacore::NameHash(target)),
                                    AttachmentConfig::Clear(GraphicsClearValue::ClearColor(0, 0, 0, 1)));
        auto batch = DrawCallBatch::New();
        batch.SetViewPort(rect).SetScissor(rect);
        for (uint32_t i = 0; i < count; ++i)
            batch.DrawCall(DrawCall::New().ViewPort(0, 0, 64, 64).Scissor(0, 0, 64, 64).Draw(3, 1, 3 * i, 0));
        graph.Rast(pass.Batch(batch));
    }

    // One operation per unmanaged call. The managed loop supplies all draw
    // arguments. Only the named target is fixed by this benchmark fixture.
    enum class Op : uint32_t
    {
        Color, Clear, Pass, Batch, BatchViewport, BatchScissor,
        NewDraw, Viewport, Scissor, Draw, Append, AddBatch, Rast
    };

    struct Direct
    {
        GraphicsClearValue color{};
        AttachmentConfig attachment{};
        std::optional<RenderPass> pass;
        std::optional<DrawCallBatch> batch;
        std::optional<DrawCall> draw;
    };

    thread_local std::optional<Direct> direct;

    bool Matches(cacore::HashObj<ViewRectData> const& value)
    {
        return value.Valid() && value.Get() == rect;
    }

#if defined(_MSC_VER) && defined(_DEBUG)
    thread_local bool counting = false;
    thread_local int64_t requested = 0;
    _CRT_ALLOC_HOOK previous = nullptr;

    int __cdecl Observe(int op, void* block, size_t size, int type, long order,
                        unsigned char const* file, int line)
    {
        if (counting && (op == _HOOK_ALLOC || op == _HOOK_REALLOC) && _BLOCK_TYPE(type) == _NORMAL_BLOCK)
            requested += static_cast<int64_t>(size);
        return previous ? previous(op, block, size, type, order, file, line) : 1;
    }
#endif
}

// The native baseline excludes its single driver transition. Its timer covers
// construction, graph insertion and destruction of temporary pass/batch data.
extern "C" __declspec(dllexport) int64_t GraphBenchmarkNative(graphics_backend::GPUGraph* graph,
                                                             uint32_t count) noexcept
{
    try
    {
        using namespace std::chrono;
        const auto start = steady_clock::now();
        RecordNative(*graph, count);
        return duration_cast<nanoseconds>(steady_clock::now() - start).count();
    }
    catch (...) { return -1; }
}

extern "C" __declspec(dllexport) int GraphBenchmarkStep(Op op, graphics_backend::GPUGraph* graph,
                                                       uint32_t x, uint32_t y, uint32_t z, uint32_t w) noexcept
{
    using namespace graphics_backend;
    try
    {
        if (op == Op::Color)
        {
            direct.emplace().color = GraphicsClearValue::ClearColor(
                static_cast<float>(x), static_cast<float>(y), static_cast<float>(z), static_cast<float>(w));
            return 0;
        }
        auto& state = direct.value();
        switch (op)
        {
        case Op::Clear: state.attachment = AttachmentConfig::Clear(state.color); break;
        case Op::Pass:
            state.pass.emplace(RenderPass::New(ImageHandle(cacore::NameHash(target)), state.attachment));
            break;
        case Op::Batch: state.batch.emplace(DrawCallBatch::New()); break;
        case Op::BatchViewport:
            state.batch.value().SetViewPort({int(x), int(y), int(z), int(w)});
            break;
        case Op::BatchScissor:
            state.batch.value().SetScissor({int(x), int(y), int(z), int(w)});
            break;
        case Op::NewDraw: state.draw.emplace(DrawCall::New()); break;
        case Op::Viewport: state.draw.value().ViewPort(int(x), int(y), int(z), int(w)); break;
        case Op::Scissor: state.draw.value().Scissor(int(x), int(y), int(z), int(w)); break;
        case Op::Draw: state.draw.value().Draw(x, y, z, w); break;
        case Op::Append:
            state.batch.value().DrawCall(state.draw.value());
            state.draw.reset();
            break;
        case Op::AddBatch: state.pass.value().Batch(state.batch.value()); break;
        case Op::Rast:
            graph->Rast(state.pass.value());
            direct.reset();
            break;
        default: return 1;
        }
        return 0;
    }
    catch (...)
    {
        direct.reset();
        return 2;
    }
}

// Called after every sample, outside both the timer and the allocation region.
extern "C" __declspec(dllexport) int GraphBenchmarkVerify(graphics_backend::GPUGraph const* graph,
                                                         uint32_t count) noexcept
{
    using namespace graphics_backend;
    if (graph->GetGraphStages().size() != 1 || graph->GetGraphStages()[0] != GPUGraph::EGraphStageType::eRenderPass ||
        graph->GetPassIndices().size() != 1 || graph->GetPassIndices()[0] != 0 ||
        graph->GetRenderPasses().size() != 1) return 1;
    auto const& pass = graph->GetRenderPasses()[0];
    if (pass.GetAttachments().size() != 1 || pass.HasDepthAttachment() ||
        pass.GetAttachments()[0].GetName() != target || pass.GetDrawCallBatches().size() != 1) return 2;
    auto const& config = pass.GetAttachmentConfig(0);
    auto const& color = config.clearValue.color;
    if (config.loadOp != EAttachmentLoadOp::eClear || config.storeOp != EAttachmentStoreOp::eStore ||
        color.r != 0 || color.g != 0 || color.b != 0 || color.a != 1) return 3;
    auto const& batch = pass.GetDrawCallBatches()[0];
    if (!Matches(batch.m_ViewPort) || !Matches(batch.m_Sissor) || batch.m_DrawCalls.size() != count) return 4;
    for (uint32_t i = 0; i < count; ++i)
    {
        auto const& draw = batch.m_DrawCalls[i];
        auto const& info = draw.GetDrawInfo();
        if (info.drawIndexed || info.vertexCount != 3 || info.instanceCount != 1 ||
            info.firstInstanceID != 0 || info.vertexOffset != i * 3 ||
            !Matches(draw.GetViewPort()) || !Matches(draw.GetScissor())) return static_cast<int>(i) + 5;
    }
    return 0;
}

// Debug CRT instrumentation runs only on untimed repeats, on the recording
// thread. Record requested bytes, including temporary containers and copies.
extern "C" __declspec(dllexport) int64_t GraphBenchmarkAllocations(int begin) noexcept
{
#if defined(_MSC_VER) && defined(_DEBUG)
    if (begin)
    {
        requested = 0;
        previous = _CrtGetAllocHook();
        _CrtSetAllocHook(Observe);
        counting = true;
        return 0;
    }
    counting = false;
    _CrtSetAllocHook(previous);
    return requested;
#else
    return -1;
#endif
}

#include "GraphBindingBenchmark.inc"
