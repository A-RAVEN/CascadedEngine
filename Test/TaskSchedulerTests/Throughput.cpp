#include "pch.h"
#include "ThreadManager_Impl.h"
#include "../ProfilerTests/HostProfiler.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <set>
#include <string_view>
#include <vector>

using namespace thread_management;
using Clock = std::chrono::steady_clock;
namespace
{
    enum class Method { Direct, Whole, Partial, Parallel, Blocks };
    enum class Load { Empty, Light, Skew, Cluster, Spike };
    constexpr const char* methods[] = {"direct", "graph", "partial", "parallel", "blocks"};
    constexpr const char* loads[] = {"empty", "light", "skew", "cluster", "spike"};

    __declspec(noinline) unsigned compute(unsigned i, Load kind)
    {
        auto x = i ^ 0x24681357u;
        unsigned steps = kind == Load::Empty ? 0 : (kind == Load::Skew && i % 16 == 0 ? 2048 : 48);
        if (kind == Load::Cluster && i < 64) steps = 2048;
        if (kind == Load::Spike && i == 0) steps += 64 * (2048 - 48);
        for (unsigned k = 0; k < steps; ++k)
            x = (x ^ (x >> 13)) * 0x9e3779b1u + k;
        return x;
    }

    template<class F>
    void execute(CThreadManager& pool, Method method, unsigned n, F item)
    {
        if (method == Method::Direct)
        {
            for (unsigned i = 0; i < n; ++i) item(i);
            return;
        }
        auto scheduler = pool.NewScheduler();
        if (method == Method::Parallel)
            scheduler->NewTaskParallelFor()->Name("Bench.Index")->JobCount(n)->Functor(item);
        else
        {
            const unsigned limit = method == Method::Blocks ? 4 * (pool.BackgroundWorkerCount() + 1) : n;
            const unsigned grain = (n + limit - 1) / limit;
            for (unsigned first = 0; first < n; first += grain)
            {
                auto* task = scheduler->NewTask()->Name("Bench.Range")->Functor(
                    [item, first, last = (std::min)(first + grain, n)] {
                        for (unsigned i = first; i < last; ++i) item(i);
                    });
                if (method == Method::Partial) scheduler->Execute({task}, false);
            }
        }
        scheduler->WaitAll();
    }

    bool run(CThreadManager& pool, Method method, Load load, unsigned n, std::string_view fault)
    {
        const unsigned workers = pool.BackgroundWorkerCount();
        const auto mainThread = GetCurrentThreadId();
        const char* m = methods[int(method)];
        const char* l = loads[int(load)];
        std::fprintf(stderr, "stage %s-%s n=%u\n", m, l, n);
        std::vector<unsigned> expected(n), values(n);
        for (unsigned i = 0; i < n; ++i) expected[i] = compute(i, load);
        // Keep coverage counters and OS thread queries out of the timing loop.
        std::vector<std::atomic<unsigned>> seen(n);
        std::vector<DWORD> ids(n);
        std::atomic<bool> invalid = false;
        execute(pool, method, n, [&](unsigned i) {
            if (i >= n) { invalid = true; return; }
            if (!i && fault == "missing") return;
            if (seen[i].fetch_add(1) != 0) { invalid = true; return; }
            if (!i && fault == "duplicate") ++seen[i];
            ids[i] = GetCurrentThreadId();
            if ((ids[i] != mainThread && (method == Method::Direct || !pool.IsCurrentWorker()))
                    || fault == "affinity") invalid = true;
        });
        if (invalid || std::any_of(seen.begin(), seen.end(), [](auto& count) { return count.load() != 1; }))
            return false;
        const std::set<DWORD> threads(ids.begin(), ids.end());
        for (int repeat = -3; repeat < 12; ++repeat)
        {
            for (unsigned i = 0; i < n; ++i) values[i] = ~expected[i];
            const unsigned loops = method == Method::Direct && n < 64 ? 256 : 1;
            auto start = Clock::now();
            for (unsigned j = 0; j < loops; ++j)
                execute(pool, method, n, [&](unsigned i) { values[i] = compute(i, load); });
            auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
            if (values != expected) return false;
            uint64_t sum = 0;
            for (auto x : values) sum += x;
            std::printf("{\"case\":\"%s-%s\",\"n\":%u,\"ns\":%lld,\"phase\":\"%s\","
                "\"loops\":%u,\"elapsed_ns\":%lld,\"checksum\":%llu,\"workers\":%u,\"checked_main\":%u,\"checked_threads\":[",
                m, l, n, (ns + loops / 2) / loops, repeat == -3 ? "cold" : repeat < 0 ? "warmup" : "stable",
                loops, ns, sum, workers, unsigned(threads.count(mainThread)));
            bool first = true;
            for (auto id : threads) { std::printf("%s%lu", first ? "" : ",", id); first = false; }
            std::puts("]}");
        }
        return true;
    }

    bool trace(CThreadManager& pool)
    {
        // Fixed names bound marker cardinality. Each batch is joined before the next.
        for (int batch = 0; batch < 12; ++batch)
        {
            CA_PROFILE_SCOPE("Bench.Batch");
            std::vector<unsigned> items(128);
            auto scheduler = pool.NewScheduler();
            for (unsigned i = 0; i < items.size(); ++i)
                scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())
                    ->Name(i % 16 ? "Bench.Light" : "Bench.Heavy")->Functor([&, i] {
                        items[i] = compute(i, Load::Skew);
                    });
            scheduler->WaitAll();
            for (unsigned i = 0; i < items.size(); ++i)
                if (items[i] != compute(i, Load::Skew)) return false;
            CA_PROFILE_FRAME("Bench.Frame");
        }
        return true;
    }
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    unsigned workers = std::strtoul(argv[1], nullptr, 10);
    if (!workers || workers > 64) return 2;
    std::string_view mode = argc == 3 ? argv[2] : "";
    HostProfiler client;
    cacore::CAModuleManager modules;
    HostProfiler::StopBeforeModules stop;
    if (mode == "trace")
    {
        if (!client.Prepare(&modules)) return 3;
        modules.LinkModules();
        if (!client.Connect(&modules) || !client.selected) return 4;
    }
    ThreadManager_Impl pool;
    pool.InitializeThreadCount(caprof::Get(), workers + 1);
    if (mode == "distribution")
    {
        // Hold the total work fixed and move all extra steps to the front.
        for (auto load : {Load::Skew, Load::Cluster, Load::Spike})
            if (!run(pool, Method::Parallel, load, 1024, mode)) return 6;
        return 0;
    }
    if (mode == "trace")
    {
        bool ok = trace(pool);
        caprof::Get()->Stop();
        return ok ? 0 : 5;
    }
    const std::set<unsigned> sizes{1u, (std::max)(1u, workers - 1), workers, 31u, 1024u};
    for (auto load : {Load::Empty, Load::Light, Load::Skew})
        for (auto n : sizes)
            for (auto method : {Method::Direct, Method::Whole, Method::Parallel, Method::Blocks, Method::Partial})
                if (!run(pool, method, load, n, mode)) return 6;
    return 0;
}
