#include "pch.h"
#include "ThreadManager_Impl.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace thread_management::task_latency
{
    using Tick = std::int64_t;
    constexpr unsigned maxWorkers = 64;

    struct Sample
    {
        cacore::NameHash name;
        const char* queue = "common";
        Tick create = 0;
        Tick submit = 0;
        Tick enqueue = 0;
        Tick start = 0;
        Tick callbackEnd = 0;
        Tick end = 0;
        Tick returned = 0;
        Tick joined = 0;
        unsigned id = 0;
        unsigned thread = 0;
        unsigned osThread = 0;
        std::atomic<unsigned> starts{0};
        std::vector<const Sample*> predecessors;
        const Sample* parent = nullptr;
        bool waitBeforePostReturn = false;
        std::atomic<bool> endedBeforeReturn{false};
    };

    // All names and slots are assigned before dispatch. The hot hooks do not
    // allocate or share a lock with other tasks or producer threads.
    static std::array<Sample, 4096> samples;
    struct alignas(64) IdleState
    {
        std::atomic<bool> idle{false};
    };
    static std::array<IdleState, maxWorkers + 1> idleWorkers;
    static thread_local Sample* postedSample = nullptr;
    static unsigned nextId = 1;
    static const auto origin = std::chrono::steady_clock::now();

    Tick Now() noexcept
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - origin).count();
    }

    Sample* Find(const cacore::NameHash& name) noexcept
    {
        const auto text = name.Get();
        if (text.size() < 2 || text[0] != '@')
            return nullptr;
        unsigned id = 0;
        const auto* end = text.data() + text.size();
        const auto [parsed, error] = std::from_chars(text.data() + 1, end, id);
        return error == std::errc{} && parsed == end && id && id < samples.size() ? &samples[id] : nullptr;
    }

    void Submitted(Sample* sample) noexcept
    {
        if (sample)
            sample->submit = Now();
    }

    void Enqueued(Sample* sample) noexcept
    {
        if (sample)
            sample->enqueue = Now();
    }

    void Started(Sample* sample, uint32_t thread) noexcept
    {
        if (!sample)
            return;
        const auto time = Now();
        if (sample->starts.fetch_add(1, std::memory_order_relaxed) == 0)
        {
            static thread_local const auto osThread = GetCurrentThreadId();
            sample->start = time;
            sample->thread = thread;
            sample->osThread = osThread;
        }
    }

    void CallbackEnded(Sample* sample) noexcept
    {
        if (sample)
            sample->callbackEnd = Now();
    }

    void Ended(Sample* sample) noexcept
    {
        if (!sample)
            return;
        sample->end = Now();
        if (!sample->callbackEnd)
            sample->callbackEnd = sample->end;
        if (sample->waitBeforePostReturn)
        {
            sample->endedBeforeReturn.store(true, std::memory_order_release);
            sample->endedBeforeReturn.notify_one();
        }
    }

    void WorkerIdle(uint32_t thread, bool idle) noexcept
    {
        idleWorkers[thread].idle.store(idle, std::memory_order_release);
    }

    const cacore::NameHash* PostedTaskName() noexcept
    {
        return postedSample ? &postedSample->name : nullptr;
    }

    void AfterPost() noexcept
    {
        if (postedSample && postedSample->waitBeforePostReturn)
            postedSample->endedBeforeReturn.wait(false, std::memory_order_acquire);
    }
}

namespace
{
    using namespace thread_management;
    using namespace thread_management::task_latency;
    constexpr unsigned rounds = 24;
    constexpr unsigned producerCount = 4;
    constexpr unsigned tasksPerProducer = 16;
    const auto& dedicatedQueue = CANAME("LatencyDedicated");
    const auto& isolatedQueue = CANAME("LatencyIsolated");
    std::array<unsigned, maxWorkers + 1> seenThreads{};

    void Verify(bool valid, const char* message, unsigned id = 0)
    {
        if (!valid)
        {
            std::cerr << message << " (task " << id << ")\n";
            std::exit(1);
        }
    }

    std::span<Sample> Prepare(unsigned count)
    {
        Verify(nextId + count <= samples.size(), "Sample capacity exceeded");
        auto batch = std::span(samples).subspan(nextId, count);
        for (auto& sample : batch)
        {
            sample.id = nextId++;
            auto name = "@" + std::to_string(sample.id);
            sample.name = cacore::NameHash(name.c_str());
        }
        return batch;
    }

    CTask* NewTask(TaskScheduler& scheduler, Sample& sample,
        const cacore::NameHash& queue = CThreadManager::CommonTaskName())
    {
        sample.create = Now();
        return scheduler.NewTask()->Name(sample.name)->Thread(queue)->Functor([] {});
    }

    CTaskGraph* NewGraph(TaskScheduler& scheduler, Sample& sample)
    {
        sample.create = Now();
        sample.queue = "isolated";
        return scheduler.NewTaskGraph()->Name(sample.name)->Thread(isolatedQueue);
    }

    void Submit(TaskScheduler& scheduler, castl::array_ref<TaskBase*> tasks, std::span<Sample> batch)
    {
        scheduler.Execute(tasks, false);
        const auto returned = Now();
        for (auto& sample : batch)
            sample.returned = returned;
    }

    void Join(TaskScheduler& scheduler, std::span<Sample> batch)
    {
        scheduler.WaitAll();
        const auto joined = Now();
        for (auto& sample : batch)
            sample.joined = joined;
    }

    void Post(TaskScheduler& scheduler, Sample& sample)
    {
        sample.queue = "worker";
        sample.create = Now();
        postedSample = &sample;
        const bool posted = scheduler.TryPostWorker([] {});
        sample.returned = Now();
        postedSample = nullptr;
        Verify(posted, "Worker post rejected", sample.id);
    }

    void Emit(const Sample& sample, const char* name, unsigned round, unsigned workers)
    {
        Verify(sample.starts.load() == 1, "Task did not start exactly once", sample.id);
        Verify(0 < sample.create && sample.create <= sample.submit && sample.submit <= sample.enqueue
                && sample.enqueue <= sample.start && sample.start <= sample.callbackEnd
                && sample.callbackEnd <= sample.end && sample.end <= sample.joined
                && sample.returned >= sample.submit && sample.returned <= sample.joined,
            "Task boundaries are out of order", sample.id);
        Verify(sample.thread <= workers && sample.osThread != 0, "Unknown worker", sample.id);
        const std::string_view queue = sample.queue;
        Verify(queue != "worker" || sample.thread > 0, "Worker queue ran on the main thread", sample.id);
        Verify(queue != "dedicated" || sample.thread == 1, "Dedicated queue ran on another thread", sample.id);
        Verify(queue != "isolated" || sample.thread == unsigned(workers != 0),
            "Nested graph ran outside its isolated worker", sample.id);
        auto& osThread = seenThreads[sample.thread];
        if (!osThread)
            osThread = sample.osThread;
        Verify(osThread == sample.osThread, "Worker index changed OS thread", sample.id);

        Tick predecessorEnd = 0;
        for (const auto* predecessor : sample.predecessors)
            predecessorEnd = std::max(predecessorEnd, predecessor->end);
        Verify(predecessorEnd <= sample.enqueue, "Task published before a predecessor completed", sample.id);
        if (sample.parent)
            Verify(sample.parent->start <= sample.create && sample.end <= sample.parent->end,
                "Child outlived the parent graph", sample.id);
        if (sample.waitBeforePostReturn)
            Verify(sample.end <= sample.returned, "Callback finished after gated post returned", sample.id);

        std::cout << "{\"case\":\"latency-" << name << "\",\"n\":1,\"phase\":\"stable\",\"checksum\":1"
                  << ",\"workers\":" << workers << ",\"round\":" << round << ",\"id\":" << sample.id
                  << ",\"queue\":\"" << sample.queue << "\",\"thread\":" << sample.thread
                  << ",\"os_thread\":" << sample.osThread << ",\"ns\":" << sample.start - sample.enqueue
                  << ",\"create_ns\":" << sample.create << ",\"submit_ns\":" << sample.submit
                  << ",\"enqueue_ns\":" << sample.enqueue << ",\"start_ns\":" << sample.start
                  << ",\"callback_end_ns\":" << sample.callbackEnd << ",\"end_ns\":" << sample.end
                  << ",\"return_ns\":" << sample.returned << ",\"join_ns\":" << sample.joined
                  << ",\"predecessor_end_ns\":" << predecessorEnd
                  << ",\"handoff_ns\":" << (predecessorEnd ? sample.start - predecessorEnd : 0)
                  << ",\"parent_id\":" << (sample.parent ? sample.parent->id : 0) << "}\n";
    }

    void Chain(ThreadManager_Impl& pool, std::span<Sample> batch)
    {
        const auto scheduler = pool.NewScheduler();
        std::vector<TaskBase*> tasks;
        tasks.reserve(batch.size());
        CTask* predecessor = nullptr;
        for (unsigned i = 0; i < batch.size(); ++i)
        {
            auto* task = NewTask(*scheduler, batch[i]);
            if (predecessor)
            {
                task->DependsOn(predecessor);
                batch[i].predecessors.push_back(&batch[i - 1]);
            }
            predecessor = task;
            tasks.push_back(task);
        }
        Submit(*scheduler, {tasks.size(), tasks.data()}, batch);
        Join(*scheduler, batch);
    }

    void Fan(ThreadManager_Impl& pool, std::span<Sample> batch)
    {
        const auto scheduler = pool.NewScheduler();
        auto* source = NewTask(*scheduler, batch.front());
        auto* sink = NewTask(*scheduler, batch.back());
        std::vector<TaskBase*> tasks{source};
        for (auto& sample : batch.subspan(1, batch.size() - 2))
        {
            auto* branch = NewTask(*scheduler, sample)->DependsOn(source);
            sink->DependsOn(branch);
            sample.predecessors.push_back(&batch.front());
            batch.back().predecessors.push_back(&sample);
            tasks.push_back(branch);
        }
        tasks.push_back(sink);
        Submit(*scheduler, {tasks.size(), tasks.data()}, batch);
        Join(*scheduler, batch);
    }

    void Nested(ThreadManager_Impl& pool, std::span<Sample> batch)
    {
        const auto scheduler = pool.NewScheduler();
        auto* root = NewGraph(*scheduler, batch[0])->Func([batch](TaskScheduler* outer) {
            auto* child = NewGraph(*outer, batch[1])->Func([batch](TaskScheduler* inner) {
                batch[2].queue = "isolated";
                auto* leaf = NewTask(*inner, batch[2], isolatedQueue);
                Submit(*inner, {leaf}, batch.subspan(2, 1));
            });
            batch[3].queue = "isolated";
            auto* sibling = NewTask(*outer, batch[3], isolatedQueue)->DependsOn(child);
            Submit(*outer, {child, sibling}, batch.subspan(1, 1));
            batch[3].returned = batch[1].returned;
        });
        batch[1].parent = &batch[0];
        batch[2].parent = &batch[1];
        batch[3].parent = &batch[0];
        batch[3].predecessors.push_back(&batch[1]);
        Submit(*scheduler, {root}, batch.first(1));
        Join(*scheduler, batch);
    }

    void CrossBatch(ThreadManager_Impl& pool, std::span<Sample> batch)
    {
        const auto scheduler = pool.NewScheduler();
        auto* root = NewTask(*scheduler, batch[0]);
        auto* follower = NewTask(*scheduler, batch[1])->DependsOn(root);
        batch[1].predecessors.push_back(&batch[0]);
        Submit(*scheduler, {follower}, batch.last(1));
        Submit(*scheduler, {root}, batch.first(1));
        Join(*scheduler, batch);
        Verify(batch[1].returned <= batch[0].enqueue, "Cross-batch wait did not straddle submissions", batch[1].id);
    }

    void EarlyPost(ThreadManager_Impl& pool, std::span<Sample> batch)
    {
        const auto scheduler = pool.NewScheduler();
        batch[0].waitBeforePostReturn = true;
        Post(*scheduler, batch[0]);
        Join(*scheduler, batch);
    }

    void WaitIdle(unsigned first, unsigned last)
    {
        for (unsigned thread = first; thread <= last; ++thread)
            while (!idleWorkers[thread].idle.load(std::memory_order_acquire))
                std::this_thread::yield();
    }

    void IdleShared(ThreadManager_Impl& pool, std::span<Sample> batch)
    {
        const auto scheduler = pool.NewScheduler();
        WaitIdle(1, pool.BackgroundWorkerCount());
        Post(*scheduler, batch[0]);
        Join(*scheduler, batch);
    }

    void IdleDedicated(ThreadManager_Impl& pool, std::span<Sample> batch)
    {
        const auto scheduler = pool.NewScheduler();
        batch[0].queue = "dedicated";
        auto* task = NewTask(*scheduler, batch[0], dedicatedQueue);
        WaitIdle(1, 1);
        Submit(*scheduler, {task}, batch);
        Join(*scheduler, batch);
    }

    void Producers(ThreadManager_Impl& pool, std::span<Sample> batch)
    {
        std::barrier start(static_cast<std::ptrdiff_t>(producerCount));
        std::array<std::jthread, producerCount> producers;
        for (unsigned p = 0; p < producerCount; ++p)
        {
            const auto ownBatch = batch.subspan(p * tasksPerProducer, tasksPerProducer);
            producers[p] = std::jthread([&pool, &start, ownBatch] {
                const auto scheduler = pool.NewScheduler();
                start.arrive_and_wait();
                for (auto& sample : ownBatch)
                    Post(*scheduler, sample);
                Join(*scheduler, ownBatch);
            });
        }
        for (auto& producer : producers)
            producer.join();
    }
}

int main(int argc, char** argv)
{
    unsigned workers = 0;
    if (argc != 2)
    {
        std::cerr << "Usage: TaskLatency.exe <background worker count>\n";
        return 2;
    }
    const std::string_view arg(argv[1]);
    const auto [end, error] = std::from_chars(arg.data(), arg.data() + arg.size(), workers);
    if (error != std::errc{} || end != arg.data() + arg.size() || workers > maxWorkers)
    {
        std::cerr << "Background worker count must be between 0 and " << maxWorkers << '\n';
        return 2;
    }

    ThreadManager_Impl pool;
    pool.InitializeThreadCount(nullptr, workers + 1);
    pool.AddTaskQueue(isolatedQueue, {unsigned(workers != 0)});
    seenThreads[0] = GetCurrentThreadId();
    if (workers)
        pool.AddTaskQueue(dedicatedQueue, {1u});

    struct Case
    {
        const char* name;
        unsigned tasks;
        bool needsBackground;
        void (*run)(ThreadManager_Impl&, std::span<Sample>);
    };
    const Case cases[] = {
        {"chain", 16, false, Chain},
        {"fan", 14, false, Fan},
        {"nested", 4, false, Nested},
        {"cross-batch", 2, false, CrossBatch},
        {"early-post", 1, true, EarlyPost},
        {"idle-shared", 1, true, IdleShared},
        {"idle-dedicated", 1, true, IdleDedicated},
        {"producers", producerCount * tasksPerProducer, true, Producers},
    };
    for (const auto& scenario : cases)
    {
        if (scenario.needsBackground && !workers)
            continue;
        std::cerr << "latency-" << scenario.name << " warmup\n";
        scenario.run(pool, Prepare(scenario.tasks));
        std::cerr << "latency-" << scenario.name << " stable\n";
        for (unsigned round = 0; round < rounds; ++round)
        {
            auto batch = Prepare(scenario.tasks);
            scenario.run(pool, batch);
            for (const auto& sample : batch)
                Emit(sample, scenario.name, round, workers);
        }
    }
    std::cerr << "latency shutdown\n";
    pool.Stop();
}
