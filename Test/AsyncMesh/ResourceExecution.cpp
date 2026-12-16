#include "ResourceFixture.h"
#include <CACore/CAModuleManager.h>
#include <ExecutionScheduler.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <latch>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace ex = stdexec;
using namespace thread_management;

namespace
{
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t stableCount = 24;
    constexpr unsigned warmupCount = 3;
    constexpr std::uint32_t expectedDigest = 0xa5f2048a;
    using Order = std::array<int, 3>;
    constexpr Order forward{0, 1, 2};
    constexpr Order reverse{2, 1, 0};

    enum class Method { Serial, Graph, Execution };
    constexpr std::array<std::string_view, 3> methods{"serial", "graph", "execution"};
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
        std::array<Branch, 3> branches;
        std::array<std::uint64_t, MetricCount> times{};
        int resolutionError = 0;
        bool resolved = false;
        bool published = false;
    };

    template<class Work>
    void LoadBranches(CThreadManager& manager, Method method, Work load, const Order* forcedOrder)
    {
        if (method == Method::Serial)
        {
            for (int branch : forcedOrder ? *forcedOrder : forward) load(branch);
            return;
        }

        auto scope = manager.NewScheduler();
        if (method == Method::Graph)
        {
            scope->NewTaskGraph()->Name("Resource bundle")->Func([load, forcedOrder](TaskScheduler* graph) {
                CTask* previous = nullptr;
                for (int branch : forcedOrder ? *forcedOrder : forward)
                {
                    auto* task = graph->NewTask()->Name("Load resource branch")
                        ->Thread(CThreadManager::WorkerQueueName())->Functor([load, branch] { load(branch); });
                    if (forcedOrder && previous) task->DependsOn(previous);
                    previous = task;
                }
            });
        }
        else
        {
            const ExecutionScheduler worker{scope, ExecutionTarget::Worker()};
            const auto branch = [&](int index) {
                return ex::schedule(worker) | ex::then([load, index] { load(index); });
            };
            if (forcedOrder)
            {
                for (int index : *forcedOrder)
                    Require(ex::sync_wait(branch(index)).has_value(), "Ordered resource branch stopped");
            }
            else
                Require(ex::sync_wait(ex::when_all(branch(0), branch(1), branch(2))).has_value(),
                    "Resource sender join stopped");
        }
        scope->WaitAll();
        scope->RethrowIfFailed();
    }

    Batch LoadAndPublish(CThreadManager& manager, Method method, SceneSlot& scene,
        int fault = 0, const Order* forcedOrder = nullptr)
    {
        Batch batch;
        std::array<PartHandle, 3> parts;
        std::array<std::atomic<bool>, 3> entered{};
        const auto generation = scene.generation;
        const auto begin = Clock::now();
        LoadBranches(manager, method, [&](int index) {
            Require(!entered[index].exchange(true, std::memory_order_relaxed), "Resource branch ran twice");
            auto& sample = batch.branches[index];
            sample.thread = GetCurrentThreadId();
            sample.worker = manager.IsCurrentWorker();
            sample.started = Clock::now();
            parts[index].reset(ResourceLoad(index, fault, &sample.readNs, &sample.decodeNs, &sample.error));
            sample.loaded = bool(parts[index]);
            sample.finished = Clock::now();
        }, forcedOrder);
        const auto joined = Clock::now();

        Clock::time_point lastFinished = begin;
        for (const auto& sample : batch.branches)
        {
            lastFinished = (std::max)(lastFinished, sample.finished);
            batch.times[Read] += sample.readNs;
            batch.times[Decode] += sample.decodeNs;
        }

        const auto resolveBegin = Clock::now();
        PartHandle combined;
        if (parts[0] && parts[1] && parts[2])
        {
            batch.resolved = true;
            combined.reset(ResourceJoin(parts[0].get(), parts[1].get(), parts[2].get(), &batch.resolutionError));
        }
        const auto resolved = Clock::now();
        if (combined && batch.resolutionError == 0)
            batch.published = scene.Publish(generation, Bundle(std::move(combined)));
        const auto end = Clock::now();

        batch.times[Total] = Elapsed(begin, end);
        batch.times[Join] = Elapsed(lastFinished, joined);
        batch.times[Resolve] = Elapsed(resolveBegin, resolved);
        batch.times[Commit] = Elapsed(resolved, end);
        return batch;
    }

    void VerifyBranches(const Batch& batch, Method method, DWORD owner, std::set<DWORD>* participants = nullptr)
    {
        for (const auto& sample : batch.branches)
        {
            Require(sample.thread != 0 && sample.started <= sample.finished, "A resource branch did not settle");
            Require(method == Method::Serial ? sample.thread == owner && !sample.worker
                : sample.thread != owner && sample.worker, "Resource load violated its queue permissions");
            if (participants) participants->insert(sample.thread);
        }
    }

    void VerifySuccess(const Batch& batch, Method method, const SceneSlot& scene, std::set<DWORD>* threads = nullptr)
    {
        VerifyBranches(batch, method, scene.owner, threads);
        for (const auto& part : batch.branches)
            Require(part.loaded && part.error == 0, "A valid resource branch failed");
        Require(batch.resolved && batch.resolutionError == 0 && batch.published && scene.publications == 1,
            "Complete resource bundle was not published exactly once");
        Require(ResourceDigest(scene.value.get()) == expectedDigest, "Resource digest differs from the fixture");
        Require(ResourceLive() == 1 && ResourceParts() == 3, "Unexpected resource reference count after publication");
    }

    void VerifyEmpty()
    {
        Require(ResourceLive() == 0 && ResourceParts() == 0, "Resource handle or branch remained alive");
    }

    void VerifyOrderAndFailures(CThreadManager& manager, Method method)
    {
        std::cerr << "stage completion-order\n";
        for (const auto* order : {&forward, &reverse})
        {
            SceneSlot scene;
            const auto batch = LoadAndPublish(manager, method, scene, 0, order);
            VerifySuccess(batch, method, scene);
            for (std::size_t i = 1; i < order->size(); ++i)
                Require(batch.branches[(*order)[i - 1]].finished <= batch.branches[(*order)[i]].started,
                    "Forced resource completion order was not observed");
        }
        VerifyEmpty();

        std::cerr << "stage resource-failures\n";
        SceneSlot scene;
        VerifySuccess(LoadAndPublish(manager, method, scene), method, scene);
        const auto* old = scene.value.get();
        for (int fault : {1, 2, 3})
        {
            const auto batch = LoadAndPublish(manager, method, scene, fault);
            VerifyBranches(batch, method, scene.owner);
            const int failedBranch = fault == 1 ? 1 : fault == 2 ? 0 : -1;
            for (int i : forward)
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
            Require(!batch.published && scene.publications == 1 && scene.value.get() == old &&
                ResourceDigest(scene.value.get()) == expectedDigest, "A failed batch replaced the previous bundle");
            Require(ResourceLive() == 1 && ResourceParts() == 3, "Failed batch retained a resource");
            std::cerr << "verified fault=" << fault << " stage=" << (fault == 1 ? "read" : fault == 2 ? "decode" : "resolve")
                      << " resource=" << (fault == 1 ? "texture" : fault == 2 ? "mesh" : "material") << '\n';
        }
    }

    void VerifyConsumerLifetime(CThreadManager& manager, Method method)
    {
        std::cerr << "stage consumers\n";
        SceneSlot scene;
        VerifySuccess(LoadAndPublish(manager, method, scene), method, scene);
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
        const bool retained = ResourceLive() == 1 && ResourceParts() == 3;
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
        Require(retained && firstDigest == expectedDigest && secondDigest == expectedDigest,
            "Surviving consumer lost or changed its shared bundle");
        VerifyEmpty();
    }

    void Benchmark(CThreadManager& manager, Method method)
    {
        std::cerr << "stage first-access\n";
        const auto once = [&](std::set<DWORD>* threads = nullptr) {
            SceneSlot scene;
            const auto batch = LoadAndPublish(manager, method, scene);
            VerifySuccess(batch, method, scene, threads);
            return batch;
        };
        const auto first = once();
        VerifyEmpty();
        std::cerr << "stage warmup\n";
        for (unsigned run = 0; run < warmupCount; ++run)
        {
            once();
            VerifyEmpty();
        }
        std::cerr << "stage stable\n";
        std::set<DWORD> participants;
        std::array<Batch, stableCount> samples;
        for (auto& sample : samples)
        {
            sample = once(&participants);
            VerifyEmpty();
        }
        Require(!participants.empty() && participants.size() <= manager.BackgroundWorkerCount() + 1,
            "Invalid resource compute participation count");

        VerifyOrderAndFailures(manager, method);
        VerifyEmpty();
        VerifyConsumerLifetime(manager, method);

        std::cout << "EXEC_RESULT {\"case\":\"bundle\",\"variant\":\"" << methods[static_cast<int>(method)]
                  << "\",\"workers\":" << manager.BackgroundWorkerCount() << ",\"participants\":" << participants.size()
                  << ",\"main_participated\":" << participants.contains(GetCurrentThreadId())
                  << ",\"n\":3,\"checksum\":\"a5f2048a\",\"metrics\":{";
        for (std::size_t metric = 0; metric < metrics.size(); ++metric)
        {
            if (metric) std::cout << ',';
            std::cout << '"' << metrics[metric] << "\":[" << samples.front().times[metric];
            for (std::size_t i = 1; i < samples.size(); ++i) std::cout << ',' << samples[i].times[metric];
            std::cout << "],\"first_" << metrics[metric] << "\":[" << first.times[metric] << ']';
        }
        std::cout << "},\"checks\":{\"verified\":1,\"remaining\":" << ResourceLive()
                  << ",\"remaining_parts\":" << ResourceParts() << ",\"orderings\":2,\"faults\":3"
                  << ",\"stale_writes\":0,\"consumers\":2,\"thread_affinity\":1},\"threads\":[";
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
        std::cerr << "Usage: ResourceExecution <1|4> <serial|graph|execution>\n";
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
        Require(SetEnvironmentVariableA("CASCADED_WORKERS", argv[1]), "Could not set resource worker budget");
        cacore::CAModuleManager modules;
        cacore::IModuleManager* registry = &modules;
        CA_ADD_MODULE(registry, ThreadManager);
        registry->LinkModules();
        auto* manager = registry->GetInstance<CThreadManager>();
        Require(manager && manager->BackgroundWorkerCount() == (budget == "1" ? 1u : 4u),
            "ThreadManager did not provide the requested background budget");
        Benchmark(*manager, static_cast<Method>(method - methods.begin()));
    }
    catch (const std::exception& error)
    {
        std::cerr << "ResourceExecution: " << error.what() << '\n';
        return 1;
    }
}
