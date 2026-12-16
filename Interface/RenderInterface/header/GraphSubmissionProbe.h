#pragma once
#include <Profiler/Profiler.h>
#include <chrono>
#include <cstdint>

// A literal stage owns its cache at the call site. Select among stages for
// dynamic roles and waits so that one name never populates another name's cache.
#if CA_PROFILE_ENABLED
#define CA_GRAPH_STAGE(label) graph_probe::Stage{"" label, []() -> caprof::Site& { \
    static constinit caprof::Site site; return site; }(), __FUNCTION__, __FILE__, __LINE__}
#else
#define CA_GRAPH_STAGE(label) graph_probe::Stage{"" label}
#endif

namespace graph_probe
{
    // The tester callbacks are installed independently in each DLL and thread.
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

    struct Stage
    {
        const char* name;
#if CA_PROFILE_ENABLED
        caprof::Site& site;
        const char* function;
        const char* file;
        uint32_t line;
#endif
    };

    class Span
    {
        Sink emit = sink;
        const char* name;
        const void* graph;
        int64_t start = emit ? Now() : 0;
#if CA_PROFILE_ENABLED
        caprof::IRuntime* profiler = nullptr;
        caprof::Token token = 0;

        void BeginProfile(Stage stage) noexcept
        {
            auto* runtime = caprof::Active();
            if (!runtime) return;
            try
            {
                auto id = stage.site.Resolve(*runtime, [&] {
                    return caprof::Marker{stage.name, "RenderGraph", stage.function, stage.file, stage.line};
                });
                if (id && (token = runtime->BeginScope(id))) profiler = runtime;
            }
            catch (...)
            {
                // Marker allocation failure must not interrupt graph submission.
            }
        }

        void EndProfile()
        {
            if (token) profiler->EndScope(token);
            token = 0;
        }
#endif
    public:
        explicit Span(Stage stage, const void* identity = nullptr) : name(stage.name), graph(identity)
        {
            if (annotate) annotate(name);
#if CA_PROFILE_ENABLED
            BeginProfile(stage);
#endif
        }
        Span(const Span&) = delete;
        Span& operator=(const Span&) = delete;
        void Next(Stage stage)
        {
#if CA_PROFILE_ENABLED
            EndProfile();
#endif
            if (annotate) { annotate(nullptr); annotate(stage.name); }
            if (emit)
            {
                auto end = Now();
                emit(name, start, end, graph);
                start = end;
            }
            name = stage.name;
#if CA_PROFILE_ENABLED
            BeginProfile(stage);
#endif
        }
        ~Span()
        {
#if CA_PROFILE_ENABLED
            EndProfile();
#endif
            if (annotate) annotate(nullptr);
            if (emit) emit(name, start, Now(), graph);
        }
    };

    template<class Graph>
    Stage Role(const Graph& graph)
    {
        bool observed = sink || annotate;
#if CA_PROFILE_ENABLED
        observed = observed || caprof::Active();
#endif
        if (!observed || !graph) return CA_GRAPH_STAGE("execute");
        if (!graph->GetFinalizePass().m_PresentBackBuffers.empty()) return CA_GRAPH_STAGE("presentGraph");
        if (graph->GetRenderPasses().empty() && !graph->GetDataTransfers().empty()) return CA_GRAPH_STAGE("upload");
        return CA_GRAPH_STAGE("main");
    }
}
