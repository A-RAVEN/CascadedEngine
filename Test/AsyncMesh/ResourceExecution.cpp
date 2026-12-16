#include "ResourceFixture.h"
#include <CACore/CAModuleManager.h>
#include <ExecutionScheduler.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <iomanip>
#include <iostream>
#include <latch>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

namespace ex = stdexec;
using namespace thread_management;

namespace
{
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t stableCount = 24;
    constexpr unsigned warmupCount = 3;
    constexpr int textureBranchCount = 6;
    constexpr std::array<int, textureBranchCount> forward{0, 1, 2, 3, 4, 5};
    constexpr std::array<int, textureBranchCount> reverse{5, 4, 3, 2, 1, 0};

    struct Workload
    {
        int resident = -1;
        bool MultiTexture() const { return resident >= 0; }
        int BranchCount() const { return MultiTexture() ? textureBranchCount : 3; }
        int IdleParts() const { return MultiTexture() ? resident : 0; }
        std::uint32_t Digest() const { return MultiTexture() ? 0x37364386u : 0xa5f2048au; }

        std::span<const int> Order(bool reversed = false) const
        {
            return reversed ? std::span(reverse).last(BranchCount()) : std::span(forward).first(BranchCount());
        }
    };

    enum class Method { Serial, Graph, Execution, PackedGraph, PackedExecution };
    constexpr std::array<std::string_view, 5> methods{"serial", "graph", "execution", "packed-graph", "packed-execution"};
    enum Metric { Total, Read, Decode, Join, Resolve, Commit, MetricCount };
    constexpr std::array<std::string_view, MetricCount> metrics{
        "total_ns", "read_ns", "decode_ns", "join_ns", "resolve_ns", "commit_ns"};

    struct Release
    {
        void operator()(void* handle) const noexcept { ResourceRelease(handle); }
    };
    using PartHandle = std::unique_ptr<void, Release>;
    using Bundle = std::shared_ptr<void>;

    void Require(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    Workload ConfiguredWorkload()
    {
        char resident[2]{};
        SetLastError(ERROR_SUCCESS);
        auto length = GetEnvironmentVariableA("CA_TEXTURE_RESIDENT", resident, sizeof(resident));
        if (!length && GetLastError() == ERROR_ENVVAR_NOT_FOUND) return {};
        const std::string_view value = length == 1 ? resident : "";
        if (value != "0" && value != "2" && value != "3" && value != "4")
            throw std::invalid_argument("CA_TEXTURE_RESIDENT must be 0, 2, 3, or 4");
        return {value.front() - '0'};
    }

    bool IsPacked(Method method)
    {
        return method == Method::PackedGraph || method == Method::PackedExecution;
    }

    std::uint64_t Elapsed(Clock::time_point begin, Clock::time_point end)
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count();
    }

    struct SceneSlot
    {
        const DWORD owner = GetCurrentThreadId();
        std::uint64_t generation = 1;
        unsigned publications = 0;
        Bundle value;

        bool Publish(std::uint64_t expectedGeneration, Bundle result)
        {
            Require(GetCurrentThreadId() == owner, "Resource publication left the initializing thread");
            if (expectedGeneration != generation) return false;
            value = std::move(result);
            ++publications;
            return true;
        }

        void ReplaceScene()
        {
            ++generation;
            value.reset();
        }
    };

    struct Branch
    {
        Clock::time_point started{};
        Clock::time_point finished{};
        std::uint64_t readNs = 0;
        std::uint64_t decodeNs = 0;
        DWORD thread = 0;
        bool worker = false;
        bool loaded = false;
        int error = -1;
    };

    struct Batch
    {
        std::array<Branch, textureBranchCount> branches;
        std::array<std::uint64_t, MetricCount> times{};
        int resolutionError = 0;
        int cacheHits = 0;
        int jobs = 0;
        bool resolved = false;
        bool published = false;
    };

    template<class Work>
    std::array<bool, textureBranchCount> LoadJobs(CThreadManager& manager, Method method,
        Work load, std::span<const int> order, bool ordered)
    {
        std::array<bool, textureBranchCount> completed{};
        if (method == Method::Serial)
        {
            for (int branch : order) load(branch);
            return completed;
        }

        auto scope = manager.NewScheduler();
        const auto run = [load, &completed](int index) {
            load(index);
            completed[index] = true;
        };
        if (method == Method::Graph || method == Method::PackedGraph)
        {
            scope->NewTaskGraph()->Name("Resource bundle")->Func([run, order, ordered](TaskScheduler* graph) {
                CTask* previous = nullptr;
                for (int job : order)
                {
                    auto* task = graph->NewTask()->Name("Load resource branch")
                        ->Thread(CThreadManager::WorkerQueueName())->Functor([run, job] { run(job); });
                    if (ordered && previous) task->DependsOn(previous);
                    previous = task;
                }
            });
        }
        else
        {
            const ExecutionScheduler worker{scope, ExecutionTarget::Worker()};
            const auto job = [&](int index) {
                return ex::schedule(worker) | ex::then([run, index] { run(index); });
            };
            if (ordered)
            {
                for (int index : order)
                    Require(ex::sync_wait(job(index)).has_value(), "Ordered resource branch stopped");
            }
            else
            {
                const auto wait = [](auto sender) {
                    Require(ex::sync_wait(std::move(sender)).has_value(), "Resource sender join stopped");
                };
                switch (order.size())
                {
                case 1: wait(job(0)); break;
                case 2: wait(ex::when_all(job(0), job(1))); break;
                case 3: wait(ex::when_all(job(0), job(1), job(2))); break;
                case 4: wait(ex::when_all(job(0), job(1), job(2), job(3))); break;
                case 6: wait(ex::when_all(job(0), job(1), job(2), job(3), job(4), job(5))); break;
                default: throw std::runtime_error("Unsupported resource sender job count");
                }
            }
        }
        scope->WaitAll();
        scope->RethrowIfFailed();
        return completed;
    }

    int PlanJobs(int workers, int expectedJobs, std::array<std::uint32_t, textureBranchCount>& masks)
    {
        const int count = ResourcePlan(workers, masks.data(), textureBranchCount);
        Require(count == expectedJobs, "Resource plan returned the wrong job count");
        constexpr std::uint32_t allBranches = (std::uint32_t{1} << textureBranchCount) - 1;
        std::uint32_t covered = 0;
        for (int i = 0; i < count; ++i)
        {
            const auto mask = masks[i];
            Require(mask != 0 && (mask & ~allBranches) == 0 && (mask & covered) == 0,
                "Resource plan contains empty, overlapping, or out-of-range jobs");
            covered |= mask;
        }
        Require(covered == allBranches, "Resource plan did not cover all branches");
        return count;
    }

    Batch LoadAndPublish(CThreadManager& manager, Method method, const Workload& workload, SceneSlot& scene,
        int fault = 0, std::span<const int> forcedOrder = {})
    {
        Batch batch;
        std::array<PartHandle, textureBranchCount> parts;
        const auto activeParts = std::span(parts).first(workload.BranchCount());
        std::array<std::atomic<bool>, textureBranchCount> entered{};
        const auto generation = scene.generation;
        const int hitsBefore = workload.MultiTexture() ? ResourceCacheHits() : 0;
        const bool packed = IsPacked(method) && forcedOrder.empty();
        const auto workers = static_cast<int>(manager.BackgroundWorkerCount());
        const auto expectedJobs = packed ? (std::max)(1, (std::min)(workers, 4 - workload.resident))
            : method == Method::Serial ? 0 : workload.BranchCount();
        const auto begin = Clock::now();
        const auto load = [&](int index) {
            Require(!entered[index].exchange(true, std::memory_order_relaxed), "Resource branch ran twice");
            auto& sample = batch.branches[index];
            sample.thread = GetCurrentThreadId();
            sample.worker = manager.IsCurrentWorker();
            sample.started = Clock::now();
            parts[index].reset(ResourceLoad(index, fault, &sample.readNs, &sample.decodeNs, &sample.error));
            sample.loaded = bool(parts[index]);
            sample.finished = Clock::now();
        };
        std::array<bool, textureBranchCount> completed;
        if (packed)
        {
            std::array<std::uint32_t, textureBranchCount> masks{};
            const int count = PlanJobs(workers, expectedJobs, masks);
            completed = LoadJobs(manager, method, [&](int job) {
                for (auto remaining = masks[job]; remaining; remaining &= remaining - 1)
                    load(std::countr_zero(remaining));
            }, std::span(forward).first(count), false);
        }
        else
            completed = LoadJobs(manager, method, load,
                forcedOrder.empty() ? workload.Order() : forcedOrder, !forcedOrder.empty());
        const auto joined = Clock::now();

        Clock::time_point lastFinished = begin;
        for (const auto& sample : std::span(batch.branches).first(workload.BranchCount()))
        {
            lastFinished = (std::max)(lastFinished, sample.finished);
            batch.times[Read] += sample.readNs;
            batch.times[Decode] += sample.decodeNs;
        }

        const auto resolveBegin = Clock::now();
        PartHandle combined;
        if (std::all_of(activeParts.begin(), activeParts.end(), [](const PartHandle& part) { return bool(part); }))
        {
            batch.resolved = true;
            if (workload.MultiTexture())
            {
                std::array<void*, textureBranchCount> handles;
                std::transform(activeParts.begin(), activeParts.end(), handles.begin(),
                    [](const PartHandle& part) { return part.get(); });
                combined.reset(ResourceJoinMany(handles.data(), workload.BranchCount(), &batch.resolutionError));
            }
            else combined.reset(ResourceJoin(parts[0].get(), parts[1].get(), parts[2].get(), &batch.resolutionError));
        }
        const auto resolved = Clock::now();
        if (combined && batch.resolutionError == 0)
            batch.published = scene.Publish(generation, Bundle(std::move(combined)));
        const auto end = Clock::now();

        batch.times[Total] = Elapsed(begin, end);
        batch.times[Join] = Elapsed(lastFinished, joined);
        batch.times[Resolve] = Elapsed(resolveBegin, resolved);
        batch.times[Commit] = Elapsed(resolved, end);
        batch.jobs = static_cast<int>(std::count(completed.begin(), completed.end(), true));
        Require(batch.jobs == expectedJobs, "Unexpected number of resource jobs completed");
        if (workload.MultiTexture()) batch.cacheHits = ResourceCacheHits() - hitsBefore;
        return batch;
    }

    void VerifyBranches(const Batch& batch, Method method, const Workload& workload,
        DWORD owner, std::set<DWORD>* participants = nullptr)
    {
        for (const auto& sample : std::span(batch.branches).first(workload.BranchCount()))
        {
            Require(sample.thread != 0 && sample.started <= sample.finished, "A resource branch did not settle");
            Require(method == Method::Serial ? sample.thread == owner && !sample.worker
                : sample.thread != owner && sample.worker, "Resource load violated its queue permissions");
            if (participants) participants->insert(sample.thread);
        }
    }

    void VerifySuccess(const Batch& batch, Method method, const Workload& workload,
        const SceneSlot& scene, std::set<DWORD>* threads = nullptr)
    {
        VerifyBranches(batch, method, workload, scene.owner, threads);
        for (const auto& part : std::span(batch.branches).first(workload.BranchCount()))
            Require(part.loaded && part.error == 0, "A valid resource branch failed");
        Require(batch.resolved && batch.resolutionError == 0 && batch.published && scene.publications == 1,
            "Complete resource bundle was not published exactly once");
        Require(ResourceDigest(scene.value.get()) == workload.Digest(), "Resource digest differs from the fixture");
        Require(ResourceLive() == 1 && ResourceParts() == workload.BranchCount(),
            "Unexpected resource reference count after publication");
        Require(batch.cacheHits == workload.IdleParts(), "Resource batch did not have the configured number of cache hits");
    }

    void VerifyIdle(int residentParts)
    {
        Require(ResourceLive() == 0 && ResourceParts() == residentParts, "Unexpected resources remained alive");
    }

    void VerifyOrderAndFailures(CThreadManager& manager, Method method, const Workload& workload)
    {
        std::cerr << "stage completion-order\n";
        for (bool reversed : {false, true})
        {
            const auto order = workload.Order(reversed);
            SceneSlot scene;
            const auto batch = LoadAndPublish(manager, method, workload, scene, 0, order);
            VerifySuccess(batch, method, workload, scene);
            for (std::size_t i = 1; i < order.size(); ++i)
                Require(batch.branches[order[i - 1]].finished <= batch.branches[order[i]].started,
                    "Forced resource completion order was not observed");
        }
        VerifyIdle(workload.IdleParts());

        std::cerr << "stage resource-failures\n";
        SceneSlot scene;
        VerifySuccess(LoadAndPublish(manager, method, workload, scene), method, workload, scene);
        const auto* old = scene.value.get();
        for (int fault : {1, 2, 3})
        {
            const auto batch = LoadAndPublish(manager, method, workload, scene, fault);
            VerifyBranches(batch, method, workload, scene.owner);
            const int failedBranch = fault == 1 ? 1 : fault == 2 ? 0 : -1;
            for (int i : workload.Order())
            {
                const auto& part = batch.branches[i];
                const bool failed = i == failedBranch;
                Require(part.loaded == !failed && part.error == (failed ? fault : 0),
                    "Unexpected branch or error code for injected resource failure");
            }
            if (fault == 3)
                Require(batch.resolved && batch.resolutionError == 3, "Material reference error was not detected at resolution");
            else
                Require(!batch.resolved, "An invalid input reached resource resolution");
            const int expectedHits = workload.IdleParts() - (fault == 1 && workload.IdleParts() > 0 ? 1 : 0);
            Require(batch.cacheHits == expectedHits, "Resource failure used an unexpected cached texture");
            Require(!batch.published && scene.publications == 1 && scene.value.get() == old &&
                ResourceDigest(scene.value.get()) == workload.Digest(), "A failed batch replaced the previous bundle");
            Require(ResourceLive() == 1 && ResourceParts() == workload.BranchCount(), "Failed batch retained a resource");
            std::cerr << "verified fault=" << fault << " stage=" << (fault == 1 ? "read" : fault == 2 ? "decode" : "resolve")
                      << " resource=" << (fault == 1 ? "texture" : fault == 2 ? "mesh" : "material") << '\n';
        }
    }

    void VerifyConsumerLifetime(CThreadManager& manager, Method method, const Workload& workload)
    {
        std::cerr << "stage consumers\n";
        SceneSlot scene;
        VerifySuccess(LoadAndPublish(manager, method, workload, scene), method, workload, scene);
        auto stale = scene.value;
        const auto retiredGeneration = scene.generation;
        std::latch acquired(2);
        std::mutex mutex;
        std::condition_variable_any gate;
        bool readRemaining = false;
        bool firstCanceled = false;
        DWORD firstThread = 0, secondThread = 0;
        std::uint32_t firstDigest = 0, secondDigest = 0;

        // The two consumers own independent references to the same immutable bundle.
        std::jthread first([held = scene.value, &acquired, &mutex, &gate, &firstThread, &firstDigest, &firstCanceled]
            (std::stop_token stop) mutable {
                firstThread = GetCurrentThreadId();
                firstDigest = ResourceDigest(held.get());
                acquired.count_down();
                std::unique_lock lock(mutex);
                gate.wait(lock, stop, [] { return false; });
                firstCanceled = stop.stop_requested();
                lock.unlock();
                held.reset();
            });
        std::jthread second([held = scene.value, &acquired, &mutex, &gate, &readRemaining, &secondThread, &secondDigest]
            (std::stop_token stop) mutable {
                secondThread = GetCurrentThreadId();
                acquired.count_down();
                std::unique_lock lock(mutex);
                const bool proceed = gate.wait(lock, stop, [&] { return readRemaining; });
                lock.unlock();
                if (proceed) secondDigest = ResourceDigest(held.get());
                held.reset();
            });

        acquired.wait();
        scene.ReplaceScene();
        const bool staleRejected = !scene.Publish(retiredGeneration, std::move(stale));
        first.request_stop();
        first.join();
        const bool retained = ResourceLive() == 1 && ResourceParts() == workload.BranchCount();
        {
            std::lock_guard lock(mutex);
            readRemaining = true;
        }
        gate.notify_all();
        second.join();

        Require(firstThread && secondThread && firstThread != secondThread &&
            firstThread != scene.owner && secondThread != scene.owner, "Consumers did not run on distinct threads");
        Require(firstCanceled && staleRejected && !scene.value && scene.publications == 1,
            "Retired consumer published into the replacement scene");
        Require(retained && firstDigest == workload.Digest() && secondDigest == workload.Digest(),
            "Surviving consumer lost or changed its shared bundle");
        VerifyIdle(workload.IdleParts());
    }

    void Benchmark(CThreadManager& manager, Method method, const Workload& workload)
    {
        struct CacheGuard
        {
            bool active = false;
            ~CacheGuard() { if (active) ResourceConfigureTextures(-1); }
        } cache;
        VerifyIdle(0);
        if (workload.MultiTexture())
        {
            Require(ResourceConfigureTextures(workload.resident) == 1, "Could not preload resource texture cache");
            cache.active = true;
            Require(ResourceCacheHits() == 0, "Cache preload counted as a texture hit");
            VerifyIdle(workload.IdleParts());
        }

        std::cerr << "stage first-access\n";
        const auto once = [&](std::set<DWORD>* threads = nullptr) {
            SceneSlot scene;
            const auto batch = LoadAndPublish(manager, method, workload, scene);
            VerifySuccess(batch, method, workload, scene, threads);
            return batch;
        };
        const auto first = once();
        VerifyIdle(workload.IdleParts());
        std::cerr << "stage warmup\n";
        for (unsigned run = 0; run < warmupCount; ++run)
        {
            once();
            VerifyIdle(workload.IdleParts());
        }
        std::cerr << "stage stable\n";
        std::set<DWORD> participants;
        std::array<Batch, stableCount> samples;
        for (auto& sample : samples)
        {
            sample = once(&participants);
            VerifyIdle(workload.IdleParts());
        }
        Require(!participants.empty() && participants.size() <= manager.BackgroundWorkerCount() + 1,
            "Invalid resource compute participation count");

        VerifyOrderAndFailures(manager, method, workload);
        VerifyIdle(workload.IdleParts());
        VerifyConsumerLifetime(manager, method, workload);
        if (cache.active)
        {
            Require(ResourceConfigureTextures(-1) == 1, "Could not clear resource texture cache");
            cache.active = false;
            Require(ResourceCacheHits() == 0, "Texture cache hits remained after reset");
        }
        VerifyIdle(0);

        std::cout << "EXEC_RESULT {\"case\":\"" << (workload.MultiTexture() ? "textures" : "bundle")
                  << "\",\"variant\":\"" << methods[static_cast<int>(method)]
                  << "\",\"workers\":" << manager.BackgroundWorkerCount() << ",\"participants\":" << participants.size()
                  << ",\"main_participated\":" << participants.contains(GetCurrentThreadId())
                  << ",\"n\":" << workload.BranchCount() << ",\"checksum\":\""
                  << std::hex << std::setw(8) << std::setfill('0') << workload.Digest() << std::dec
                  << "\",\"metrics\":{";
        for (std::size_t metric = 0; metric < metrics.size(); ++metric)
        {
            if (metric) std::cout << ',';
            std::cout << '"' << metrics[metric] << "\":[" << samples.front().times[metric];
            for (std::size_t i = 1; i < samples.size(); ++i) std::cout << ',' << samples[i].times[metric];
            std::cout << "],\"first_" << metrics[metric] << "\":[" << first.times[metric] << ']';
        }
        std::cout << "},\"checks\":{\"verified\":1,\"remaining\":" << ResourceLive()
                  << ",\"remaining_parts\":" << ResourceParts() << ",\"orderings\":2,\"faults\":3"
                  << ",\"stale_writes\":0,\"consumers\":2,\"thread_affinity\":1,\"jobs_per_batch\":" << first.jobs;
        if (workload.MultiTexture())
            std::cout << ",\"cache_hits_per_batch\":" << first.cacheHits << ",\"published_parts\":" << workload.BranchCount();
        std::cout << "},\"threads\":[";
        const char* separator = "";
        for (auto thread : participants)
        {
            std::cout << separator << thread;
            separator = ",";
        }
        std::cout << "]}\n";
    }
}

int main(int argc, char** argv)
{
    if (argc != 3)
    {
        std::cerr << "Usage: ResourceExecution <1|4> <serial|graph|execution|packed-graph|packed-execution>\n";
        return 2;
    }
    const std::string_view budget = argv[1];
    const std::string_view variant = argv[2];
    const auto method = std::find(methods.begin(), methods.end(), variant);
    if ((budget != "1" && budget != "4") || method == methods.end())
    {
        std::cerr << "Invalid worker budget or resource execution variant\n";
        return 2;
    }

    try
    {
        const auto workload = ConfiguredWorkload();
        const auto path = static_cast<Method>(method - methods.begin());
        Require(!IsPacked(path) || workload.MultiTexture(), "Packed resource loading requires CA_TEXTURE_RESIDENT");
        Require(SetEnvironmentVariableA("CASCADED_WORKERS", argv[1]), "Could not set resource worker budget");
        cacore::CAModuleManager modules;
        cacore::IModuleManager* registry = &modules;
        CA_ADD_MODULE(registry, ThreadManager);
        registry->LinkModules();
        auto* manager = registry->GetInstance<CThreadManager>();
        Require(manager && manager->BackgroundWorkerCount() == (budget == "1" ? 1u : 4u),
            "ThreadManager did not provide the requested background budget");
        Benchmark(*manager, path, workload);
    }
    catch (const std::exception& error)
    {
        std::cerr << "ResourceExecution: " << error.what() << '\n';
        return 1;
    }
}
