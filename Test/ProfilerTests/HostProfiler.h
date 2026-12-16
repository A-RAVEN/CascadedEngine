#pragma once

#include <CACore/CAModuleManager.h>
#include <Profiler/Profiler.h>
#ifdef CA_WITH_TRACY
#include <Profiler/Tracy.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <memory>
#include "ManagedRecorder.h"

// The client must outlive all module instances, including the thread pool.
struct HostProfiler
{
    bool selected = false;
    std::unique_ptr<ManagedRecorder> recorder;
    bool absent = false;

    bool Prepare(cacore::IModuleManager* registry)
    {
        const char* value = std::getenv("CASCADED_PROFILER");
        if (std::getenv("CASCADED_MANAGED_PROFILE_TEST"))
        {
            absent = std::getenv("CASCADED_PROFILER_ABSENT") != nullptr;
            if (absent) return true;
            if (value && std::string_view(value) == "Record")
            {
                recorder = std::make_unique<ManagedRecorder>();
                value = nullptr;
            }
        }
        if (value && *value)
        {
#ifdef CA_WITH_TRACY
            if (std::string_view(value) == "Tracy")
            {
                if (!caprof::StartTracy()) return false;
                selected = true;
                CA_ADD_MODULE(registry, Profiler_Tracy);
            }
            else
#endif
            {
                std::fprintf(stderr, "Profiler: unavailable backend %s, profiling disabled\n", value);
            }
        }
        CA_ADD_MODULE(registry, ProfilerRuntime);
        return true;
    }
    bool Connect(cacore::IModuleManager* registry)
    {
        if (absent) return true;
        auto* runtime = registry->GetInstance<caprof::IRuntime>();
        if (!runtime) return false;
        caprof::Bind(runtime);
        if (recorder)
        {
            caprof::IBackend* choices[]{recorder.get()};
            return runtime->Start("Record", choices);
        }
#ifdef CA_WITH_TRACY
        if (selected)
        {
            const char* wait = std::getenv("CASCADED_TRACY_WAIT");
            if (wait && std::string_view(wait) == "1")
            {
                auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
                while (!caprof::TracyConnected())
                {
                    if (std::chrono::steady_clock::now() >= deadline)
                    {
                        std::fputs("Profiler: Tracy connection timeout\n", stderr);
                        return false;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            caprof::IBackend* candidates[]{registry->GetInstance<caprof::IBackend>("Tracy")};
            if (!runtime->Start("Tracy", candidates)) return false;
            CA_PROFILE_THREAD("Cascaded Main");
            CA_PROFILE_MARK("Cascaded.Start");
        }
#endif
        return true;
    }
    struct StopBeforeModules
    {
        ~StopBeforeModules()
        {
            if (auto* r = caprof::Get()) r->Stop();
        }
    };
    ~HostProfiler()
    {
#ifdef CA_WITH_TRACY
        if (selected) caprof::StopTracy();
#endif
    }
};
