#include <CACore/CAModuleManager.h>
#include <Profiler/Profiler.h>
#include <array>
#include <chrono>
#include <thread>
#include <cstdio>

namespace
{
    struct Sink final : caprof::IBackend
    {
        std::atomic<unsigned> started{}, ended{}, registered{};
        std::string_view Name() const noexcept override { return "race"; }
        uint32_t Capabilities() const noexcept override { return caprof::Zones; }
        bool Register(caprof::MarkerId, const caprof::Marker&) noexcept override { ++registered; return true; }
        bool Begin(caprof::MarkerId) noexcept override { ++started; return true; }
        void End() noexcept override { ++ended; }
    };
}

int main()
{
    Sink sinks[2];
    cacore::CAModuleManager modules;
    cacore::IModuleManager* registry = &modules;
    CA_ADD_MODULE(registry, ProfilerRuntime);
    registry->LinkModules();
    auto* runtime = registry->GetInstance<caprof::IRuntime>();
    if (!runtime) return 1;
    caprof::Bind(runtime);
    std::array<std::jthread, 4> workers;
    for (auto& worker : workers)
        worker = std::jthread([](std::stop_token stop) {
            while (!stop.stop_requested())
            {
                CA_PROFILE_SCOPE("outer");
                CA_PROFILE_SCOPE("inner");
            }
        });

    for (unsigned i = 0; i < 100; ++i)
    {
        auto& sink = sinks[i % 2];
        caprof::IBackend* backends[]{&sink};
        unsigned target = sink.started + 100;
        if (!runtime->Start("race", backends)) return 2;
        auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (sink.started < target)
        {
            if (std::chrono::steady_clock::now() > until) return 3;
            std::this_thread::yield();
        }
        runtime->Stop();
        if (runtime->Drain(2000) || sink.started != sink.ended || sink.registered != 2 * (i / 2 + 1)) return 4;
    }
    for (auto& worker : workers) worker.request_stop();
    for (auto& worker : workers) worker.join();
    caprof::Bind(nullptr);
    std::printf("PASS 100 restarts, %u scopes, 2 backends\n", sinks[0].started + sinks[1].started);
}
