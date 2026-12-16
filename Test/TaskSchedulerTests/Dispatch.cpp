#include "pch.h"
#include "ThreadManager_Impl.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <new>
#include <set>
#include <string_view>

#if CA_DISPATCH_ALLOCATIONS
namespace
{
    struct Allocations { size_t calls = 0, bytes = 0; };
    thread_local Allocations* current = nullptr;

    void Count(size_t size) noexcept
    {
        if (current)
        {
            ++current->calls;
            current->bytes += size;
        }
    }
}

// Only the diagnostic executable replaces new. The timed executable uses the normal allocator.
void* operator new(size_t n)
{
    Count(n);
    if (void* ptr = std::malloc(n ? n : 1)) return ptr;
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, size_t) noexcept { std::free(ptr); }

void* operator new(size_t n, std::align_val_t alignment)
{
    Count(n);
    if (void* ptr = _aligned_malloc(n ? n : 1, static_cast<size_t>(alignment))) return ptr;
    throw std::bad_alloc();
}
void* operator new[](size_t n, std::align_val_t alignment) { return ::operator new(n, alignment); }
void operator delete(void* ptr, std::align_val_t) noexcept { _aligned_free(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { _aligned_free(ptr); }
void operator delete(void* ptr, size_t, std::align_val_t) noexcept { _aligned_free(ptr); }
void operator delete[](void* ptr, size_t, std::align_val_t) noexcept { _aligned_free(ptr); }
#endif

namespace
{
    using namespace thread_management;
    using Clock = std::chrono::steady_clock;
    constexpr unsigned stable = 32, warmup = 5, firstStable = 1 + warmup;
    constexpr std::array names{"scheduler", "create", "publish", "join", "release"};

    struct alignas(64) Result
    {
        std::atomic_uint calls{0};
        unsigned value = 0;
        DWORD worker = 0;
    };

    struct Sample
    {
#if CA_DISPATCH_ALLOCATIONS
        std::array<Allocations, names.size()> counts{};
        void Mark(size_t phase) { current = phase < counts.size() ? &counts[phase] : nullptr; }
#else
        std::array<Clock::time_point, names.size() + 1> when;
        void Mark(size_t phase) { when[phase] = Clock::now(); }
        long long Ns(size_t first, size_t last) const
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(when[last] - when[first]).count();
        }
#endif
    };

    bool Measure(ThreadManager_Impl& pool, unsigned n, std::string_view mode, std::string_view fault)
    {
        const unsigned workers = pool.BackgroundWorkerCount();
        const DWORD owner = GetCurrentThreadId();
        const bool single = mode == "single";
        const auto& queue = CThreadManager::WorkerQueueName();
        std::array<Sample, firstStable + stable> samples{};
        unsigned checksum = 0;
        std::set<DWORD> participants;
        for (unsigned round = 0; round < samples.size(); ++round)
        {
            std::array<Result, 512> results{};
            std::array<TaskBase*, 512> tasks{};
            Sample& sample = samples[round];
            sample.Mark(0);
            auto scheduler = pool.NewScheduler();
            sample.Mark(1);
            for (unsigned i = 0; i < n; ++i)
            {
                auto& result = results[i];
                tasks[i] = scheduler->NewTask()->Name("Dispatch")->Thread(queue)->Functor([&pool, &result, i] {
                    if (result.calls.fetch_add(1, std::memory_order_relaxed) != 0) return;
                    result.value = i + 1;
                    result.worker = pool.IsCurrentWorker() ? GetCurrentThreadId() : 0;
                });
            }
            sample.Mark(2);
            if (single)
            {
                for (unsigned i = 0; i < n; ++i)
                    scheduler->Execute({tasks[i]}, false);
            }
            else scheduler->Execute(castl::array_ref<TaskBase*>(n, tasks.data()), false);
            sample.Mark(3);
            scheduler->WaitAll();
            sample.Mark(4);
            scheduler.reset();
            sample.Mark(5);

            // Inject faults only in the validation data, never in the production scheduler.
            if (fault == "missing") results[0].calls = 0;
            if (fault == "duplicate") ++results[0].calls;
            if (fault == "affinity") results[0].worker = owner;
            if (fault == "checksum") results[0].value = 0;
            checksum = 0;
            for (unsigned i = 0; i < n; ++i)
            {
                const auto& row = results[i];
                if (row.calls != 1 || row.value != i + 1 || !row.worker || row.worker == owner) return false;
                if (round >= firstStable) participants.insert(row.worker);
                checksum += row.value;
            }
            if (checksum != n * (n + 1) / 2) return false;
#if CA_DISPATCH_ALLOCATIONS
            std::printf("DISPATCH_ALLOC {\"workers\":%u,\"variant\":\"%s\",\"n\":%u,\"round\":%u,\"checksum\":%u",
                        workers, mode.data(), n, round, checksum);
            for (size_t k = 0; k < names.size(); ++k)
                std::printf(",\"%s\":[%zu,%zu]", names[k], sample.counts[k].calls, sample.counts[k].bytes);
            std::puts("}");
#endif
        }
        if (participants.empty() || participants.size() > workers) return false;
#if !CA_DISPATCH_ALLOCATIONS
        std::printf("EXEC_RESULT {\"workers\":%u,\"variant\":\"%s\",\"case\":\"prepared\","
                    "\"n\":%u,\"participants\":%zu,\"checksum\":%u,"
                    "\"checks\":{\"exact\":true,\"worker_only\":true},\"metrics\":{"
                    "\"first_total_ns\":[%lld]", workers, mode.data(), n, participants.size(), checksum,
                    samples.front().Ns(0, names.size()));
        auto series = [&](const char* label, size_t from, size_t to)
        {
            std::printf(",\"%s_ns\":[", label);
            for (unsigned i = firstStable; i < samples.size(); ++i)
                std::printf("%s%lld", i == firstStable ? "" : ",", samples[i].Ns(from, to));
            std::putchar(']');
        };
        series("total", 0, names.size());
        for (size_t k = 0; k < names.size(); ++k) series(names[k], k, k + 1);
        std::puts("}}");
#endif
        return true;
    }
}

int main(int argc, char** argv)
{
    if (argc < 3 || argc > 4) return 2;
    const std::string_view budget = argv[1], mode = argv[2];
    const std::string_view fault = argc == 4 ? argv[3] : "";
    if ((budget != "1" && budget != "4") || (mode != "single" && mode != "batch") ||
        (!fault.empty() && fault != "missing" && fault != "duplicate" && fault != "affinity" &&
         fault != "checksum")) return 2;

    ThreadManager_Impl pool;
    pool.InitializeThreadCount(nullptr, budget == "1" ? 2 : 5);
    bool ok = true;
    for (unsigned n : {1, 8, 32, 128, 512})
        if (!Measure(pool, n, mode, fault)) { ok = false; break; }
    pool.Stop();
    return ok ? 0 : 6;
}
