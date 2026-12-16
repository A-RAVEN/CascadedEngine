#include <CACore/CAModuleManager.h>
#include <GraphSubmissionProbe.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>

namespace
{
    using namespace std::literals;

    struct Trace
    {
        std::array<std::string_view, 8> stack{};
        std::array<std::string_view, 16> completed{};
        size_t depth = 0;
        size_t count = 0;
        bool valid = true;

        void Begin(std::string_view name) noexcept
        {
            if (name.empty() || depth == stack.size()) valid = false;
            else stack[depth++] = name;
        }

        void End() noexcept
        {
            if (depth == 0 || count == completed.size()) valid = false;
            else completed[count++] = stack[--depth];
        }

        bool Equals(std::span<const std::string_view> expected) const
        {
            return valid && depth == 0 && count == expected.size()
                && std::equal(expected.begin(), expected.end(), completed.begin());
        }
    };

    class Backend final : public caprof::IBackend
    {
        std::array<std::string_view, 32> names{};
    public:
        Trace trace;

        std::string_view Name() const noexcept override { return "graph-probe"; }
        uint32_t Capabilities() const noexcept override { return caprof::Zones; }
        bool Register(caprof::MarkerId id, const caprof::Marker& marker) noexcept override
        {
            auto index = uint32_t(id);
            if (index >= names.size() || marker.category != "RenderGraph"sv || !*marker.file || !*marker.function || !marker.line)
            {
                trace.valid = false;
                return false;
            }
            names[index] = marker.name;
            return true;
        }
        bool Begin(caprof::MarkerId id) noexcept override
        {
            auto index = uint32_t(id);
            if (index >= names.size()) return false;
            trace.Begin(names[index]);
            return true;
        }
        void End() noexcept override { trace.End(); }
    };

    Trace annotations;
    const void* sinkIdentity = nullptr;
    struct SinkRecord
    {
        std::string_view name;
        int64_t start, end;
    };
    std::array<SinkRecord, 16> collected{};
    size_t collectedCount = 0;
    bool collectorValid = true;

    void Annotate(const char* name) noexcept
    {
        if (name) annotations.Begin(name);
        else annotations.End();
    }

    void Collect(const char* name, int64_t start, int64_t end, const void* graph) noexcept
    {
        if (end < start || graph != sinkIdentity || collectedCount == collected.size()) collectorValid = false;
        else collected[collectedCount++] = {name, start, end};
    }

    struct Presence
    {
        bool present;
        bool empty() const { return !present; }
    };

    struct Graph
    {
        struct Finalize { Presence m_PresentBackBuffers; } finalize;
        Presence renderPasses, transfers;
        const Finalize& GetFinalizePass() const { return finalize; }
        Presence GetRenderPasses() const { return renderPasses; }
        Presence GetDataTransfers() const { return transfers; }
    };

    void Submit(const Graph* graph, bool drain)
    {
        graph_probe::Span call(graph_probe::Role(graph), graph);
        graph_probe::Span phase(CA_GRAPH_STAGE("compile"), graph);
        phase.Next(CA_GRAPH_STAGE("resources"));
        { graph_probe::Span wait(drain ? CA_GRAPH_STAGE("drainWait") : CA_GRAPH_STAGE("contextWait"), graph); }
        phase.Next(CA_GRAPH_STAGE("record"));
        phase.Next(CA_GRAPH_STAGE("submit"));
    }

    bool Check(Backend& backend, const Graph* graph, std::string_view role, bool drain, unsigned consumers)
    {
        const bool profiler = consumers & 1, sink = consumers & 2, annotate = consumers & 4;
        backend.trace = {};
        annotations = {};
        collectedCount = 0;
        collectorValid = true;
        sinkIdentity = graph;
        graph_probe::sink = sink ? Collect : nullptr;
        graph_probe::annotate = annotate ? Annotate : nullptr;

        Submit(graph, drain);
        graph_probe::sink = nullptr;
        graph_probe::annotate = nullptr;
        const std::array expected = {"compile"sv, drain ? "drainWait"sv : "contextWait"sv,
            "resources"sv, "record"sv, "submit"sv, role};
        if (!backend.trace.Equals(profiler ? std::span<const std::string_view>(expected) : std::span<const std::string_view>())
            || !annotations.Equals(annotate ? std::span<const std::string_view>(expected) : std::span<const std::string_view>())
            || !collectorValid || collectedCount != (sink ? expected.size() : 0)) return false;
        if (!sink) return true;
        for (size_t i = 0; i < expected.size(); ++i)
            if (collected[i].name != expected[i]) return false;
        const auto& compile = collected[0];
        const auto& wait = collected[1];
        const auto& resources = collected[2];
        const auto& record = collected[3];
        const auto& submit = collected[4];
        const auto& call = collected[5];
        return call.start <= compile.start && compile.end == resources.start
            && resources.start <= wait.start && wait.end <= resources.end
            && resources.end == record.start && record.end == submit.start && submit.end <= call.end;
    }

    bool CheckStop(caprof::IRuntime& runtime, Backend& backend)
    {
        backend.trace = {};
        {
            graph_probe::Span phase(CA_GRAPH_STAGE("compile"));
            runtime.Stop();
            if (runtime.Drain(0) != 1) return false;
            phase.Next(CA_GRAPH_STAGE("resources"));
        }
        const std::array expected = {"compile"sv};
        return runtime.Drain(0) == 0 && backend.trace.Equals(expected);
    }
}

int main()
{
    Backend backend;
    cacore::CAModuleManager modules;
    cacore::IModuleManager* registry = &modules;
    CA_ADD_MODULE(registry, ProfilerRuntime);
    registry->LinkModules();
    auto* runtime = registry->GetInstance<caprof::IRuntime>();
    if (!runtime) return 1;
    caprof::Bind(runtime);
    caprof::IBackend* backends[] = {&backend};
    const Graph regular{{{false}}, {true}, {false}};
    const Graph present{{{true}}, {false}, {false}};
    const Graph upload{{{false}}, {false}, {true}};
    for (unsigned consumers = 0; consumers < 8; ++consumers)
    {
        if ((consumers & 1) && !runtime->Start(backend.Name(), backends)) return 2;
        if (!Check(backend, &regular, "main", false, consumers)
            || !Check(backend, &present, "presentGraph", true, consumers)
            || !Check(backend, &upload, "upload", false, consumers)
            || !Check(backend, nullptr, "execute", true, consumers)) return 3;
        runtime->Stop();
        if (runtime->Drain(0) != 0) return 4;
    }
    if (!runtime->Start(backend.Name(), backends) || !CheckStop(*runtime, backend)) return 5;
    caprof::Bind(nullptr);
    std::puts("PASS graph probe consumer independence, phase identity, and stop during a phase");
    return 0;
}
