#pragma once
#include <GraphSubmissionProbe.h>
#include <Windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace transient_scaling
{
    // The backends already export the per-thread CPU stage observer. Keep I/O
    // out of the measured submit call and leave the ordinary path unattached.
    class Stages
    {
        struct Event { const char* name; int64_t begin, end; };
        inline static thread_local Stages* current = nullptr;
        graph_probe::Install install = nullptr;
        std::vector<Event> events;
        unsigned rep, graph;
        bool lost = false;

        static void Capture(const char* name, int64_t begin, int64_t end, const void*) noexcept
        {
            try { current->events.push_back({name, begin, end}); }
            catch (...) { current->lost = true; }
        }

        void Detach() noexcept
        {
            if (!install) return;
            install(nullptr);
            install = nullptr;
            current = nullptr;
        }

    public:
        Stages(const char* backend, unsigned repetition, unsigned ordinal) : rep(repetition), graph(ordinal)
        {
            const auto* dll = std::strcmp(backend, "vulkan") == 0 ?
                "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll";
            auto* module = GetModuleHandleA(dll);
            if (!module) throw std::runtime_error("selected backend module is missing");
            if (!rep && !graph)
            {
                char path[32768];
                auto length = GetModuleFileNameA(module, path, sizeof(path));
                if (!length || length == sizeof(path)) throw std::runtime_error("backend module path unavailable");
                std::printf("[F-MODULE] path=%s\n", path);
            }
            const auto* detail = std::getenv("F_AUDIT_DETAIL");
            if (!detail || std::strcmp(detail, "1") != 0) return;
            if (current) throw std::logic_error("nested graph stage observers");
            install = reinterpret_cast<graph_probe::Install>(GetProcAddress(module, "InstallGraphSubmissionProbe"));
            if (!install) throw std::runtime_error("graph stage observer unavailable");
            events.reserve(64);
            current = this;
            install(Capture);
        }

        Stages(Stages const&) = delete;
        ~Stages() { Detach(); }

        void Finish()
        {
            if (!install) return;
            Detach();
            if (lost) throw std::runtime_error("could not store graph CPU stage");
            for (auto const& e : events)
                std::printf("[F-STAGE] rep=%u graph=%u name=%s begin=%lld end=%lld\n",
                    rep, graph, e.name, static_cast<long long>(e.begin), static_cast<long long>(e.end));
        }
    };
}
