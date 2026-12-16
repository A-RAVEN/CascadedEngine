#include <CACore/CAModuleManager.h>
#include <Profiler/Profiler.h>
#include <ThreadManager.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <new>
#include <string_view>

namespace
{
    struct Probe
    {
        unsigned evaluations = 0;
        unsigned allocations = 0;
        unsigned registers = 0;
        unsigned callbacks = 0;
        unsigned clockReads = 0;
    };
    thread_local Probe* currentProbe = nullptr;

    void countAllocation()
    {
        if (currentProbe) ++currentProbe->allocations;
    }
}

// Count C++ allocations in the host and its static runtime on the probe thread only.
void* operator new(size_t size)
{
    countAllocation();
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void* operator new[](size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, size_t) noexcept { std::free(memory); }

void* operator new(size_t size, std::align_val_t alignment)
{
    countAllocation();
    if (void* memory = _aligned_malloc(size ? size : 1, static_cast<size_t>(alignment))) return memory;
    throw std::bad_alloc();
}
void* operator new[](size_t size, std::align_val_t alignment) { return ::operator new(size, alignment); }
void operator delete(void* memory, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete[](void* memory, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete(void* memory, size_t, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete[](void* memory, size_t, std::align_val_t) noexcept { _aligned_free(memory); }

namespace
{
    using Clock = std::chrono::steady_clock;
    using thread_management::CThreadManager;

    constexpr unsigned batchSize = 1024;
    constexpr unsigned seed = 1729;
    constexpr unsigned batches = 32;
    constexpr unsigned warmups = 4;
    constexpr unsigned workers = 4;
    constexpr const char* queues[] = {"audit1", "audit2", "audit3", "audit4"};
    constexpr std::string_view outerName = "ProfilerBench.Outer";
    constexpr std::string_view innerName = "ProfilerBench.Inner";

    struct ScopeStack
    {
        std::array<caprof::MarkerId, 256> ids{};
        size_t depth = 0;
    };
    thread_local ScopeStack scopes;

    class CountingBackend final : public caprof::IBackend
    {
        std::atomic<caprof::MarkerId> outerId{}, innerId{};

        static void recordTimedCallback() noexcept
        {
            if (currentProbe)
            {
                ++currentProbe->callbacks;
                ++currentProbe->clockReads; // Monotonic fake clock for the probe.
            }
        }

    public:
        std::atomic<unsigned> registrations{}, outerBegins{}, innerBegins{}, outerEnds{}, innerEnds{}, malformed{};

        std::string_view Name() const noexcept override { return "count"; }
        uint32_t Capabilities() const noexcept override
        {
            return caprof::Zones | caprof::Marks | caprof::Counters | caprof::Threads | caprof::Frames;
        }
        bool Register(caprof::MarkerId id, const caprof::Marker& marker) noexcept override
        {
            registrations.fetch_add(1, std::memory_order_relaxed);
            if (currentProbe) ++currentProbe->registers;
            if (marker.name == outerName) outerId.store(id, std::memory_order_relaxed);
            if (marker.name == innerName) innerId.store(id, std::memory_order_relaxed);
            return true;
        }
        bool Begin(caprof::MarkerId id) noexcept override
        {
            recordTimedCallback();
            if (scopes.depth == scopes.ids.size())
            {
                malformed.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            if (id == outerId.load(std::memory_order_relaxed))
                outerBegins.fetch_add(1, std::memory_order_relaxed);
            if (id == innerId.load(std::memory_order_relaxed))
            {
                innerBegins.fetch_add(1, std::memory_order_relaxed);
                if (!scopes.depth || scopes.ids[scopes.depth - 1] != outerId.load(std::memory_order_relaxed))
                    malformed.fetch_add(1, std::memory_order_relaxed);
            }
            scopes.ids[scopes.depth++] = id;
            return true;
        }
        void End() noexcept override
        {
            recordTimedCallback();
            if (!scopes.depth)
            {
                malformed.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            const auto id = scopes.ids[--scopes.depth];
            if (id == outerId.load(std::memory_order_relaxed))
                outerEnds.fetch_add(1, std::memory_order_relaxed);
            if (id == innerId.load(std::memory_order_relaxed))
                innerEnds.fetch_add(1, std::memory_order_relaxed);
        }
        void Mark(caprof::MarkerId) noexcept override { recordTimedCallback(); }
        void Counter(caprof::MarkerId, double) noexcept override { recordTimedCallback(); }
        void ThreadName(const char*) noexcept override { recordTimedCallback(); }
        void FrameMark(caprof::MarkerId) noexcept override { recordTimedCallback(); }
    };

    void exerciseProbe(Probe& probe)
    {
        auto label = [&](const char* value) {
            ++probe.evaluations;
            return value;
        };
        CA_PROFILE_SCOPE(label("ProfilerBench.ProbeScope"));
        CA_PROFILE_FUNCTION();
        CA_PROFILE_MARK(label("ProfilerBench.ProbeMark"));
        CA_PROFILE_COUNTER(label("ProfilerBench.ProbeCounter"), ++probe.evaluations);
        CA_PROFILE_THREAD(label("ProfilerBench.ProbeThread"));
        CA_PROFILE_FRAME(label("ProfilerBench.ProbeFrame"));
    }

    __declspec(noinline) unsigned work(unsigned i)
    {
        unsigned x = i + seed;
        for (int j = 0; j < 8; ++j)
            x = (x ^ (x >> 16)) * 0x45d9f3bu;
        return x | 1u;
    }

    unsigned compute(unsigned i)
    {
        CA_PROFILE_SCOPE(outerName.data());
        {
            CA_PROFILE_SCOPE(innerName.data());
            return work(i);
        }
    }

    long long elapsed(Clock::time_point start)
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    }

    void run(CThreadManager* manager)
    {
        std::array<unsigned, batchSize> results{};
        if (!manager)
        {
            const auto start = Clock::now();
            auto value = compute(0);
            std::printf("P1 cold value=%u ns=%lld\n", value, elapsed(start));
        }
        for (int batch = 1 - int(warmups); batch <= int(batches); ++batch)
        {
            const auto base = batch > 0 ? (batch - 1) * batchSize : 0;
            results.fill(0);
            const auto start = Clock::now();
            if (manager)
            {
                auto scheduler = manager->NewScheduler();
                for (unsigned i = 0; i < batchSize; ++i)
                    scheduler->NewTask()->Name("compute")->Thread(queues[i % workers])->Functor([&, i] {
                        results[i] = compute(base + i);
                    });
                scheduler->WaitAll();
            }
            else
            {
                for (unsigned i = 0; i < batchSize; ++i)
                    results[i] = compute(base + i);
            }
            const auto ns = elapsed(start);
            if (batch <= 0) continue;
            unsigned long long sum = 0;
            unsigned count = 0;
            for (auto value : results)
            {
                sum += value;
                count += value != 0;
            }
            std::printf("P1 work batch=%d count=%u sum=%llu ns=%lld\n", batch, count, sum, ns);
        }
    }

    void releaseWorkerWaits(CThreadManager* manager)
    {
        if (!manager)
            return;
        // The pool stays alive between captures. Satisfy each sleeping worker's queue predicate.
        auto scheduler = manager->NewScheduler();
        for (const char* queue : queues)
            scheduler->NewTask()->Thread(queue)->Functor([] {});
        scheduler->WaitAll();
    }
}

int main(int argc, char** argv)
{
    if (argc != 3) return 2;
    const std::string_view mode(argv[1]), path(argv[2]);
    const bool pool = path == "pool";
    const bool enabled = mode == "on";
    const bool clipped = !CA_PROFILE_ENABLED;
    if ((!pool && path != "direct") || (clipped ? mode != "clipped" : (!enabled && mode != "off"))) return 2;

    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CountingBackend probeBackend, timedBackend;
    cacore::CAModuleManager modules;
    cacore::IModuleManager* registry = &modules;
    CA_ADD_MODULE(registry, ProfilerRuntime);
    if (pool) CA_ADD_MODULE(registry, ThreadManager);
    registry->LinkModules();
    auto* runtime = registry->GetInstance<caprof::IRuntime>();
    auto* manager = registry->GetInstance<CThreadManager>();
    if (!runtime || pool != (manager != nullptr) || (manager && manager->BackgroundWorkerCount() != workers)) return 3;
    caprof::Bind(runtime);
    if (manager)
        for (unsigned i = 0; i < workers; ++i)
            manager->AddTaskQueue(queues[i], {i + 1});

    caprof::IBackend* candidates[] = {&probeBackend};
    if (!runtime->Start(probeBackend.Name(), candidates)) return 3;
    if (!enabled && !clipped) runtime->Stop();
    const bool probeActive = runtime->Generation() != 0;
    Probe probe;
    currentProbe = &probe;
    exerciseProbe(probe);
    currentProbe = nullptr;
    runtime->Stop();
    releaseWorkerWaits(manager);
    if (runtime->Drain(1000) || probeBackend.malformed.load()) return 4;

    candidates[0] = &timedBackend;
    if (enabled && !runtime->Start(timedBackend.Name(), candidates)) return 3;
    std::printf("P1 start config=%s seed=%u workers=%u clipped=%d active=%d\n",
        CA_BENCH_CONFIGURATION, seed, pool ? workers : 0, clipped, runtime->Generation() != 0);
    std::printf("P1 probe active=%d evaluated=%u allocations=%u registers=%u callbacks=%u clockReads=%u\n",
        probeActive, probe.evaluations, probe.allocations, probe.registers, probe.callbacks, probe.clockReads);
    run(manager);
    runtime->Stop();
    releaseWorkerWaits(manager);
    const auto remaining = runtime->Drain(1000);
    caprof::Bind(nullptr);
    std::printf("P1 events registers=%u outerBegins=%u innerBegins=%u outerEnds=%u innerEnds=%u malformed=%u remaining=%u\n",
        timedBackend.registrations.load(), timedBackend.outerBegins.load(), timedBackend.innerBegins.load(),
        timedBackend.outerEnds.load(), timedBackend.innerEnds.load(), timedBackend.malformed.load(), remaining);
    return remaining ? 4 : 0;
}
