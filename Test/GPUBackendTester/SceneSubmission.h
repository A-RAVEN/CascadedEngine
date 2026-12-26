#pragma once
#include <charconv>
#include <fstream>
#include <sstream>
#include <GraphSubmissionProbe.h>
#include <CAWindow/WindowSystem.h>

namespace scene_evidence
{
    // Keep the real platform surface, swapchain and callbacks without taking
    // focus. TestContext outlives the managed window bindings.
    struct HiddenWindows final : cawindow::IWindowSystem
    {
        cawindow::IWindowSystem* system = nullptr;
        unsigned creations = 0, updates = 0;
        mutable unsigned monitorCalls = 0;
        castl::weak_ptr<cawindow::IWindow> NewWindow(int w, int h, castl::string_view const& name,
            bool, bool, bool decorate, bool floating) override
        {
            ++creations;
            return system->NewWindow(w, h, name, false, false, decorate, floating);
        }
        int GetWindowCount() const override { return system->GetWindowCount(); }
        int GetMonitorCount() const override { return system->GetMonitorCount(); }
        cawindow::MonitorInfo GetMonitor(int n) const override { ++monitorCalls; return system->GetMonitor(n); }
        void UpdateSystem() override { ++updates; system->UpdateSystem(); }
        void* GetSystemNativeHandle() override { return system->GetSystemNativeHandle(); }
        void SetWindowFocusCallback(castl::function<void(cawindow::IWindow*, bool)> callback) override
        { system->SetWindowFocusCallback(std::move(callback)); }
        void SetCursorEnterCallback(castl::function<void(cawindow::IWindow*, bool)> callback) override
        { system->SetCursorEnterCallback(std::move(callback)); }
        void SetCursorPosCallback(castl::function<void(cawindow::IWindow*, float, float)> callback) override
        { system->SetCursorPosCallback(std::move(callback)); }
        void SetMouseButtonCallback(castl::function<void(cawindow::IWindow*, int, int, int)> callback) override
        { system->SetMouseButtonCallback(std::move(callback)); }
        void SetScrollCallback(castl::function<void(cawindow::IWindow*, float, float)> callback) override
        { system->SetScrollCallback(std::move(callback)); }
        void SetWindowCloseCallback(castl::function<void(cawindow::IWindow*)> callback) override
        { system->SetWindowCloseCallback(std::move(callback)); }
        void SetWindowPosCallback(castl::function<void(cawindow::IWindow*, float, float)> callback) override
        { system->SetWindowPosCallback(std::move(callback)); }
        void SetWindowSizeCallback(castl::function<void(cawindow::IWindow*, float, float)> callback) override
        { system->SetWindowSizeCallback(std::move(callback)); }
        void SetKeyCallback(castl::function<void(cawindow::IWindow*, int, int, int, int)> callback) override
        { system->SetKeyCallback(std::move(callback)); }
        void SetCharCallback(castl::function<void(cawindow::IWindow*, uint32_t)> callback) override
        { system->SetCharCallback(std::move(callback)); }
    };

    inline void Require(bool ok, std::string const& message)
    {
        if (!ok) throw std::runtime_error("scene submission: " + message);
    }

    struct Native
    {
        uint64_t id;
        size_t render, compute, transfers, presents, batches;
    };
    struct Sample
    {
        std::vector<Native> calls;
        std::vector<std::string> records, diagnostics;
        bool lost = false;
    };
    inline thread_local Sample* current = nullptr;

    inline void Capture(char const* name, int64_t, int64_t, void const* identity) noexcept
    {
        if (!current) return;
        // Other stages can carry non-graph identities.
        std::string_view stage(name);
        if (stage != "main" && stage != "upload" && stage != "presentGraph" && stage != "execute") return;
        auto graph = static_cast<graphics_backend::GPUGraph const*>(identity);
        if (!graph) { current->lost = true; return; }
        try
        {
            size_t batches = 0;
            for (auto const& pass : graph->GetRenderPasses()) batches += pass.GetDrawCallBatches().size();
            current->calls.push_back({reinterpret_cast<uintptr_t>(graph), graph->GetRenderPasses().size(),
                graph->GetComputePasses().size(), graph->GetDataTransfers().size(),
                graph->GetFinalizePass().m_PresentBackBuffers.size(), batches});
        }
        catch (...) { current->lost = true; }
    }

    struct Expected
    {
        int tick;
        bool window;
        size_t entities, batches; // zero batches here denotes a failed scene, not an empty valid scene
        std::vector<std::string> diagnostic;
        bool probe;
        bool retry = false;
    };

    struct Fields
    {
        std::istringstream input;
        std::string Next()
        {
            std::string token;
            Require(bool(input >> token), "missing field");
            return token;
        }
        uint64_t Number()
        {
            auto token = Next();
            uint64_t value;
            auto end = token.data() + token.size();
            auto parsed = std::from_chars(token.data(), end, value);
            Require(parsed.ec == std::errc{} && parsed.ptr == end, "invalid number " + token);
            return value;
        }
        void End()
        {
            std::string more;
            Require(!(input >> more), "trailing fields");
        }
    };

    struct Verified
    {
        uint64_t graph, present, frames;
        std::string diagnostic;
    };

    inline Verified Validate(Sample const& sample, Expected const& expected)
    {
        Require(!sample.lost && !sample.records.empty(), "missing trace");
        size_t row = 0, call = 0, ordinal = 0;
        uint64_t viewport = 0;
        auto next = [&](std::string_view event)
        {
            Require(row < sample.records.size(), "incomplete trace");
            Fields fields{std::istringstream(sample.records[row++])};
            Require(fields.Number() == expected.tick, "wrong tick");
            uint64_t id = fields.Number();
            if (!viewport) viewport = id;
            Require(id && id == viewport && fields.Next() == event, "wrong viewport/event");
            return fields;
        };
        auto start = next("begin");
        Require(start.Number() == expected.entities, "wrong active scene");
        auto before = start.Number();
        start.End();
        std::string diagnostic;
        if (!expected.diagnostic.empty())
        {
            Require(sample.diagnostics.size() == 1, "expected one current viewport diagnostic");
            diagnostic = sample.diagnostics.front();
            Require(diagnostic.starts_with("Game viewport " + std::to_string(viewport) + ": "), "diagnostic owner");
            for (auto const& part : expected.diagnostic)
                Require(!part.empty() && diagnostic.find(part) != diagnostic.npos, "diagnostic missing " + part);
        }
        else Require(sample.diagnostics.empty(), "unexpected viewport diagnostic");

        auto output = [&](std::string_view kind, size_t batches, size_t presents)
        {
            auto attempt = next("attempt");
            ++ordinal;
            Require(attempt.Number() == ordinal && attempt.Next() == kind, "unexpected submission");
            auto graph = attempt.Number();
            attempt.End();
            auto result = next("result");
            Require(graph && result.Number() == ordinal && result.Next() == kind && result.Number() == graph,
                "unpaired result");
            Require(result.Next() == "Success" && result.Next() == "None" && result.Number() > 0,
                "submission not accepted");
            result.End();
            Require(call < sample.calls.size(), "missing native call");
            auto const& native = sample.calls[call++];
            Require(native.id == graph && native.render == 1 && native.compute == 0 &&
                native.presents == presents && native.batches == batches, "native graph mismatch");
            return graph;
        };
        bool drawn = expected.batches != 0;
        uint64_t graph = 0, present = 0;
        // Mesh3D can submit pure geometry transfers during preparation. They
        // never contain scene rendering, compute dispatches or presentation.
        while (call < sample.calls.size())
        {
            auto const& c = sample.calls[call];
            if (c.render || c.compute || c.presents || !c.transfers || !c.id) break;
            ++call;
        }
        if (drawn)
        {
            graph = output("Scene", expected.batches, 0);
            if (expected.window) present = output("Present", 1, 1);
        }
        else
        {
            if (expected.retry) graph = output("Scene", 0, 0);
            if (expected.window) present = output("ClearPresent", 0, 1);
            auto clear = output("Clear", 0, 0);
            Require(clear != graph, "clear reused a retained output graph");
        }
        auto end = next("end");
        Require(end.Number() == ordinal && end.Number() == before + drawn && end.Number() == graph &&
            end.Number() == present && end.Number() == expected.window, "inconsistent frame summary");
        end.End();
        Require(row == sample.records.size() && call == sample.calls.size(), "extra graph or event");
        return {graph, present, before + drawn, diagnostic};
    }

    inline void CheckRejections(Sample const& original, Expected const& expected)
    {
        auto reject = [&](char const* label, auto change)
        {
            auto copy = original;
            change(copy);
            try { Validate(copy, expected); }
            catch (std::runtime_error const& e)
            {
                std::cout << "[scene-negative] tick=" << expected.tick << " " << label << " rejected: " << e.what() << '\n';
                return;
            }
            throw std::runtime_error(std::string("checker accepted ") + label);
        };
        reject("empty", [](Sample& s) { s = {}; });
        reject("incomplete", [](Sample& s) { s.records.pop_back(); });
        reject("duplicated", [](Sample& s) { s.records.push_back(s.records.back()); });
        reject("stale", [](Sample& s) { s.records.front().insert(0, "9"); });
        reject("wrong-graph", [](Sample& s) { s.calls.back().id ^= 1; });
        reject("missing-native", [](Sample& s) { s.calls.pop_back(); });
        for (std::string status : {"Partial", "Unknown"})
            reject(status.c_str(), [&](Sample& s) {
                auto& row = s.records.at(2);
                row.replace(row.find("Success"), 7, status);
            });
        if (!expected.diagnostic.empty())
            reject("no-current-diagnostic", [](Sample& s) { s.diagnostics.clear(); });
        if (!expected.batches)
        {
            reject("missing-clear", [](Sample& s) { s.records.erase(s.records.end()-3, s.records.end()-1); });
            reject("submitted-before-error", [](Sample& s) {
                Native graph{s.calls.back().id + 1, 1, 0, 0, 0, 1};
                s.calls.insert(s.calls.begin(), graph);
                auto prefix = s.records[1].substr(0, s.records[1].find("attempt"));
                auto id = std::to_string(graph.id);
                // Renumber the original clear calls and the summary. This
                // trace is internally consistent despite no drawn-frame bump.
                for (size_t i = 1; i < s.records.size(); ++i)
                {
                    auto& row = s.records[i];
                    auto pos = row.find(' ', prefix.size()) + 1;
                    auto last = row.find(' ', pos);
                    row.replace(pos, last-pos, std::to_string(1 + std::stoull(row.substr(pos, last-pos))));
                }
                s.records.insert(s.records.begin()+1, {prefix+"attempt 1 Scene "+id, prefix+"result 1 Scene "+id+" Success None 1"});
            });
        }
        else
        {
            reject("scene-omitted", [](Sample& s) { s.records.erase(s.records.begin()+1, s.records.begin()+3); });
            reject("clear-as-scene", [&](Sample& s) { s.calls[s.calls.size() - 1 - expected.window].batches = 0; });
        }
    }

    template<class Run>
    Verified Observe(char const* log, char const* backend, cs_script::IScriptHost* host, Expected const& expected, Run run)
    {
        auto install = reinterpret_cast<graph_probe::Install>(GetProcAddress(GetModuleHandleA(
            std::string_view(backend) == "vulkan" ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll"),
            "InstallGraphSubmissionProbe"));
        Require(install && !current, "native observer unavailable");
        regression_log::FlushApplication();
        auto start = std::filesystem::file_size(log);
        std::string baseline = host->LastError();
        Sample sample;
        int tick;
        {
            struct Restore {
                graph_probe::Install install;
                ~Restore() { install(nullptr); current = nullptr; SetEnvironmentVariableA("CASCADED_TRACE_VIEWPORT", nullptr); }
            } reset{install};
            current = &sample;
            install(Capture);
            SetEnvironmentVariableA("CASCADED_TRACE_VIEWPORT", "1");
            tick = run();
        }
        regression_log::FlushApplication();
        std::ifstream file(log, std::ios::binary);
        file.seekg(static_cast<std::streamoff>(start));
        constexpr std::string_view marker = "[viewport-submit] ";
        bool exception = false;
        for (std::string line; std::getline(file, line); )
        {
            if (line.ends_with('\r')) line.pop_back();
            if (line.find("Tick 抛异常") != line.npos) exception = true;
            if (auto pos = line.find(marker); pos != line.npos) sample.records.push_back(line.substr(pos + marker.size()));
            if (auto pos = line.find("Game viewport "); pos != line.npos) sample.diagnostics.push_back(line.substr(pos));
        }
        bool meshProbe = GetEnvironmentVariableA("CASCADED_SCENE_MESH_PHASE", nullptr, 0) != 0;
        bool sceneProbe = GetEnvironmentVariableA("CASCADED_CSHARP_SCENE_PROBE", nullptr, 0) != 0;
        std::cout << "[scene-tick] expected=" << expected.tick << " returned=" << tick
            << " meshProbe=" << meshProbe << " sceneProbe=" << sceneProbe << '\n';
        Require((meshProbe || sceneProbe) == expected.probe && !(meshProbe && sceneProbe), "wrong probe mode");
        for (auto const& c : sample.calls)
            std::cout << "[scene-native] tick=" << expected.tick << " graph=" << c.id << " render=" << c.render
                << " compute=" << c.compute << " transfers=" << c.transfers << " present=" << c.presents
                << " batches=" << c.batches << '\n';
        Require(file.eof() && !file.bad() && !exception && tick == expected.tick && baseline == host->LastError(),
            std::string("abnormal Tick: ") + host->LastError());
        auto result = Validate(sample, expected);
        CheckRejections(sample, expected);
        return result;
    }
}
