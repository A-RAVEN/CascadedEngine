#include <CACore/CAModuleManager.h>
#include <ThreadManager.h>
#include "TimerAudit.h"
#include <Windows.h>
#include <Psapi.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace
{
    using namespace thread_management;
    using Clock = std::chrono::steady_clock;
    constexpr unsigned batchSize = 1024;
    constexpr unsigned seed = 1729;
    const char* queues[] = {"audit1", "audit2", "audit3", "audit4"};

    size_t privateBytes()
    {
        PROCESS_MEMORY_COUNTERS_EX data{};
        if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&data), sizeof(data)))
            std::exit(3);
        return data.PrivateUsage;
    }

    bool limitMemory(HANDLE job)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limits.ProcessMemoryLimit = 512ull << 20;
        return job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))
            && AssignProcessToJobObject(job, GetCurrentProcess());
    }

    __declspec(noinline) unsigned work(unsigned i)
    {
        unsigned x = i + seed;
        for (int j = 0; j < 8; ++j)
            x = (x ^ (x >> 16)) * 0x45d9f3bu;
        return x | 1u;
    }

    template<bool instrument>
    unsigned direct(unsigned i, const char* name)
    {
        if constexpr (instrument)
        {
            CPUTIMER_SCOPE("outer");
            {
                CPUTIMER_SCOPE(name);
                return work(i);
            }
        }
        return work(i);
    }

    void checkpoint(unsigned batch, CThreadManager* manager, catimer::TimerSystem* timer)
    {
        std::array<audit::Snapshot, 5> samples{};
        if (manager)
        {
            auto scheduler = manager->NewScheduler();
            for (unsigned i = 0; i < 4; ++i)
                scheduler->NewTask()->Name("probe")->Thread(queues[i])->Functor([&, i] {
                    samples[i + 1] = audit::local(timer);
                });
            scheduler->WaitAll();
        }
        samples[0] = audit::local(timer);
        for (unsigned i = 0; i < (manager ? 5u : 1u); ++i)
        {
            const auto& s = samples[i];
            std::printf("P0 tls batch=%u lane=%u thread=%d frame=%u live=%zu capacity=%zu submits=%zu published=%zu history=%zu\n",
                batch, i, s.thread, s.frame, s.live, s.capacity, s.submissions, s.published, s.history);
        }
        std::printf("P0 point batch=%u names=%zu editor=%zu bytes=%zu\n", batch,
            audit::names(timer), audit::names(audit::editor()), privateBytes());
    }

    void run(CThreadManager* manager, catimer::TimerSystem* timer, bool bare, bool advance, bool timing, bool unique)
    {
        std::array<unsigned, batchSize> results{};
        if (manager)
            for (unsigned i = 0; i < 4; ++i)
                manager->AddTaskQueue(queues[i], {i + 1});
        if (timing && !manager)
        {
            const auto start = Clock::now();
            auto value = bare ? direct<false>(0, "inner") : direct<true>(0, "inner");
            auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
            std::printf("P0 cold ns=%lld value=%u names=%zu\n", ns, value, audit::names(timer));
        }
        for (int batch = timing ? -3 : 1; batch <= 32; ++batch)
        {
            unsigned base = batch > 0 ? (batch - 1) * batchSize : 0;
            results.fill(0);
            const auto start = Clock::now();
            if (advance)
                TIMER_NEWFRAME();
            if (manager)
            {
                auto scheduler = manager->NewScheduler();
                for (unsigned i = 0; i < batchSize; ++i)
                    scheduler->NewTask()->Name("compute")->Thread(queues[i % 4])->Functor([&, i] {
                        results[i] = work(base + i);
                    });
                scheduler->WaitAll();
            }
            else
            {
                for (unsigned i = 0; i < batchSize; ++i)
                {
                    if (bare) results[i] = direct<false>(base + i, "inner");
                    else if (unique) results[i] = direct<true>(base + i, std::to_string(base + i).c_str());
                    else results[i] = direct<true>(base + i, "inner");
                }
            }
            auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
            uint64_t sum = 0;
            unsigned count = 0;
            for (auto x : results)
            {
                sum += x;
                count += x != 0;
            }
            if (batch <= 0) continue;
            std::printf("P0 work batch=%d count=%u sum=%llu ns=%lld\n", batch, count, sum, ns);
            if (!timing && (batch == 8 || batch == 16 || batch == 32))
                checkpoint(batch, manager, timer);
        }
        if (!timing)
            std::this_thread::sleep_for(std::chrono::seconds(1));
        checkpoint(timing ? 32 : 33, manager, timer);
    }
}

int main(int argc, char** argv)
{
    if (argc != 4) return 2;
    std::string_view mode(argv[1]), path(argv[2]), phase(argv[3]);
    bool enabled = mode == "default" || mode == "advance";
    bool pool = path == "pool";
    if ((!enabled && mode != "off" && mode != "bare") || (!pool && path != "direct")
        || (phase != "time" && phase != "memory" && phase != "unique")
        || (pool && (phase == "unique" || mode == "bare"))) return 2;
    auto job = CreateJobObjectW(nullptr, nullptr);
    if (!limitMemory(job)) return 3;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    {
        cacore::CAModuleManager modules;
        cacore::IModuleManager* registry = &modules;
        if (enabled) { CA_ADD_MODULE(registry, TimerSystem_Impl); }
        if (pool) { CA_ADD_MODULE(registry, ThreadManager); }
        registry->LinkModules();
        auto* manager = registry->GetInstance<thread_management::CThreadManager>();
        auto* timer = registry->GetInstance<catimer::TimerSystem>();
        if (pool != !!manager || enabled != !!timer || timer == audit::editor()) return 4;
        catimer::SetGlobalTimerSystem(timer);
        std::printf("P0 start service=%d editor=2 workers=%d seed=%u limitMiB=512 bytes=%zu\n",
            timer ? 1 : 0, pool ? 4 : 0, seed, privateBytes());
        run(manager, timer, mode == "bare", mode == "advance", phase == "time", phase == "unique");
    }
    std::printf("P0 exit destroyed=%u bound=%d bytes=%zu\n",
        audit::destroyed.load(), catimer::GetGlobalTimerSystem() != nullptr, privateBytes());
    CloseHandle(job);
    return 0;
}
