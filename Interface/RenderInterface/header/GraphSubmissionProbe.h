#pragma once
#include <chrono>
#include <cstdint>

// Optional tester-side collector. Each backend DLL has its own thread-local
// registration. No GPU objects, heap allocations or clock reads when detached.
namespace graph_probe
{
    using Sink = void (*)(const char*, int64_t, int64_t, const void*) noexcept;
    using Install = void (*)(Sink);
    inline thread_local Sink sink = nullptr;
    // Optional nesting-only annotation callback. A null name closes a range.
    using Annotate = void (*)(const char*) noexcept;
    using InstallAnnotations = void (*)(Annotate);
    inline thread_local Annotate annotate = nullptr;

    inline int64_t Now()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    class Span
    {
        Sink emit = sink;
        const char* name;
        const void* graph;
        int64_t start = emit ? Now() : 0;
    public:
        explicit Span(const char* stage, const void* identity = nullptr) : name(stage), graph(identity) { if (annotate) annotate(name); }
        Span(const Span&) = delete;
        Span& operator=(const Span&) = delete;
        void Next(const char* stage)
        {
            if (annotate) { annotate(nullptr); annotate(stage); }
            if (!emit) return;
            auto end = Now();
            emit(name, start, end, graph);
            start = end;
            name = stage;
        }
        ~Span() { if (annotate) annotate(nullptr); if (emit) emit(name, start, Now(), graph); }
    };

    template<class Graph>
    const char* Role(const Graph& graph)
    {
        if ((!sink && !annotate) || !graph) return "execute";
        if (!graph->GetFinalizePass().m_PresentBackBuffers.empty()) return "presentGraph";
        if (graph->GetRenderPasses().empty() && !graph->GetDataTransfers().empty()) return "upload";
        return "main";
    }
}
