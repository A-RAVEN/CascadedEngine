#include <CACore/CAModuleManager.h>
#include <ThreadManager.h>
#include <WorkerDispatcher.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <string_view>
#include <thread>

using namespace thread_management;
using namespace std::chrono_literals;

namespace
{
    bool executors(CThreadManager& manager)
    {
        WorkerDispatcher dispatcher(manager);
        std::promise<void> entered, independent, release;
        auto gate = release.get_future();
        std::atomic<int> stage = 0;
        auto caller = std::this_thread::get_id();
        dispatcher.Post(1, [&] {
            if (std::this_thread::get_id() != caller) stage = 1;
            entered.set_value();
            gate.wait();
            ++stage;
        });
        auto started = entered.get_future();
        bool ok = started.wait_for(3s) == std::future_status::ready;
        dispatcher.Post(1, [&] { if (stage++ != 2) stage = -10; });
        dispatcher.Post(0, [&] { independent.set_value(); });
        ok = ok && independent.get_future().wait_for(3s) == std::future_status::ready && stage == 1;
        release.set_value();
        dispatcher.CloseAndJoin();
        return ok && stage == 3 && !dispatcher.Post(0, [] {});
    }
    bool queueCase(CThreadManager& manager, bool dedicated)
    {
        auto scheduler = manager.NewScheduler();
        auto* task = scheduler->NewTask();
        if (dedicated)
        {
            manager.AddTaskQueue("worker-four", {4});
            task->Thread("worker-four");
            // Allow startup notifications to drain before the single targeted wake.
            std::this_thread::sleep_for(250ms);
        }
        std::atomic<int> calls{0};
        bool correctWorker = false;
        task->Functor([&] {
            PWSTR name = nullptr;
            if (SUCCEEDED(GetThreadDescription(GetCurrentThread(), &name)))
            {
                correctWorker = std::wstring_view(name) == L"General Thread 4";
                LocalFree(name);
            }
            ++calls;
            std::printf("executing=%lu worker4=%d\n", GetCurrentThreadId(), correctWorker);
        });
        std::puts("waiting for queued task");
        scheduler->WaitAll();
        return calls == 1 && (!dedicated || correctWorker);
    }

    bool affinity(CThreadManager& manager, bool createOnMain)
    {
        auto shared = createOnMain ? manager.NewScheduler() : nullptr;
        const DWORD mainThread = GetCurrentThreadId();
        std::atomic<DWORD> executing{0};
        std::atomic<unsigned> calls{0};
        std::promise<void> entering, finished;
        auto done = finished.get_future();
        auto add = [&](TaskScheduler& scheduler) {
            scheduler.NewTask()->MainThread()->Functor([&] {
                executing = GetCurrentThreadId();
                ++calls;
            });
        };
        if (shared)
            add(*shared);
        std::thread visitor([&] {
            auto scheduler = shared ? shared : manager.NewScheduler();
            if (!shared)
                add(*scheduler);
            std::printf("main=%lu visitor=%lu entering wait\n", mainThread, GetCurrentThreadId());
            entering.set_value();
            scheduler->WaitAll();
            finished.set_value();
        });
        entering.get_future().wait();
        // Give an unauthorized waiter an opportunity to steal the task, then pump.
        while (done.wait_for(50ms) != std::future_status::ready)
        {
            auto pump = manager.NewScheduler();
            pump->NewTask()->MainThread();
            pump->WaitAll();
        }
        visitor.join();
        std::printf("executing=%lu calls=%u\n", executing.load(), calls.load());
        return executing == mainThread && calls == 1;
    }

    bool lateSignal(CThreadManager& manager)
    {
        auto scheduler = manager.NewScheduler();
        int calls = 0;
        int early = 0;
        // FIFO on the same thread makes these observations independent of elapsed time.
        scheduler->NewTask()->MainThread()->WaitOnEvent("ready")->Functor([&] { ++calls; });
        scheduler->NewTask()->MainThread()->SignalEvent("unrelated");
        scheduler->NewTask()->MainThread()->SignalEvent("ready")->Functor([&] { early = calls; });
        scheduler->NewTask()->MainThread()->SignalEvent("ready");
        scheduler->WaitAll();
        std::printf("before matching signal=%d final=%d\n", early, calls);
        return early == 0 && calls == 1;
    }

    bool earlySignal(CThreadManager& manager)
    {
        auto scheduler = manager.NewScheduler();
        int stage = 0;
        auto* signal = scheduler->NewTask()->MainThread()->SignalEvent("ready");
        auto* prerequisite = scheduler->NewTask()->MainThread()->DependsOn(signal)->Functor([&] { stage = 1; });
        scheduler->NewTask()->MainThread()->WaitOnEvent("ready")->DependsOn(prerequisite)->Functor([&] {
            stage = stage == 1 ? 2 : -1;
        });
        scheduler->WaitAll();
        std::printf("dependency stage=%d\n", stage);
        return stage == 2;
    }

    bool crossFrame(CThreadManager& manager)
    {
        auto first = manager.NewScheduler();
        first->NewTask()->SignalEvent("ready");
        first->WaitAll();
        bool ok = false;
        manager.LoopFunction([&](TaskScheduler*) {
            // Run advances the manager frame before executing the setup graph.
            manager.LoopFunction({}, "advance");
            ok = lateSignal(manager);
        }, "advance");
        manager.Run();
        return ok;
    }

    bool batches(CThreadManager& manager)
    {
        manager.AddTaskQueue("first-batch-worker", {1});
        auto scheduler = manager.NewScheduler();
        std::promise<void> started, secondDone, release;
        auto gate = release.get_future().share();
        std::atomic<int> first{0}, second{0};
        std::atomic<bool> firstDone{false};
        auto* a = scheduler->NewTask()->Thread("first-batch-worker")->Functor([&] {
            if (++first == 1)
                started.set_value();
            gate.wait();
            firstDone = true;
        });
        scheduler->Execute({a}, false);
        started.get_future().wait();
        std::puts("first batch holds worker 1, submitting to the common queue");
        auto* b = scheduler->NewTask()->Functor([&] {
            if (++second == 1)
                secondDone.set_value();
        });
        scheduler->Execute({b}, false);
        secondDone.get_future().wait();
        std::puts("second ran, first held, entering WaitAll");
        std::thread opener([&] { std::this_thread::sleep_for(150ms); release.set_value(); });
        scheduler->WaitAll();
        const bool doneOnReturn = firstDone.load();
        opener.join();
        std::printf("first=%d second=%d first_done_on_return=%d\n", first.load(), second.load(), doneOnReturn);
        return first == 1 && second == 1 && doneOnReturn;
    }

    bool mixed(CThreadManager& manager)
    {
        int first = 0, implicit = 0;
        auto scheduler = manager.NewScheduler();
        auto* submitted = scheduler->NewTask()->MainThread()->Functor([&] { ++first; });
        scheduler->NewTask()->MainThread()->Functor([&] { ++implicit; });
        scheduler->Execute({submitted}, false);
        std::puts("waiting for explicit and implicit nodes");
        scheduler->WaitAll();
        scheduler->WaitAll();
        scheduler.reset();
        std::printf("explicit=%d implicit=%d\n", first, implicit);
        return first == 1 && implicit == 1;
    }

    bool selection(CThreadManager& manager)
    {
        // Only main-queue work so the observed order is also the publication order.
        int sequence = 0;
        auto scheduler = manager.NewScheduler();
        auto other = manager.NewScheduler();
        auto record = [&](int id) { return [&, id] { sequence = sequence * 10 + id; }; };
        auto* foreign = other->NewTask()->MainThread()->Functor(record(9));
        auto* a = scheduler->NewTask()->MainThread()->Functor(record(1));
        auto* b = scheduler->NewTask()->MainThread()->Functor(record(2));
        auto* c = scheduler->NewTask()->MainThread()->Functor(record(3));
        auto* d = scheduler->NewTask()->MainThread()->Functor(record(4));
        scheduler->Execute({foreign}, true);
        scheduler->Execute({nullptr}, true);
        if (sequence) return false;
        scheduler->Execute({b}, false);
        scheduler->Execute({}, true);
        if (sequence != 2) return false;
        // Same length as the remaining list, but duplicates must not consume c.
        scheduler->Execute({d, d, a}, true);
        if (sequence != 241) return false;
        scheduler->Execute({nullptr, foreign, c, c}, true);
        other->WaitAll();
        if (sequence != 24139) return false;

        sequence = 0;
        a = scheduler->NewTask()->MainThread()->Functor(record(1));
        b = scheduler->NewTask()->MainThread()->Functor(record(2));
        c = scheduler->NewTask()->MainThread()->Functor(record(3));
        scheduler->Execute({c, a, b}, true);
        if (sequence != 312) return false;
        sequence = 0;
        a = scheduler->NewTask()->MainThread()->Functor(record(1));
        b = scheduler->NewTask()->MainThread()->Functor(record(2));
        c = scheduler->NewTask()->MainThread()->DependsOn(a)->Functor(record(3));
        scheduler->Execute({c}, false);
        scheduler->Execute({a, b}, true);
        if (sequence != 123) return false;

        sequence = 0;
        scheduler->NewTask()->MainThread()->Functor(record(1));
        b = scheduler->NewTask()->MainThread()->Functor(record(2));
        scheduler->NewTask()->MainThread()->Functor(record(3));
        scheduler->Execute({b}, true);
        scheduler->WaitAll();
        return sequence == 213;
    }

    bool nested(CThreadManager& manager)
    {
        auto scheduler = manager.NewScheduler();
        std::atomic<unsigned> mask{0}, calls{0};
        scheduler->NewTaskGraph()->Func([&](TaskScheduler* inner) {
            inner->NewTaskParallelFor()->JobCount(8)->Functor([&](uint32_t index) {
                mask.fetch_or(1u << index);
                ++calls;
            });
        });
        scheduler->WaitAll();
        return calls == 8 && mask == 255;
    }

    bool splitDependency(CThreadManager& manager)
    {
        int sequence = 0;
        auto scheduler = manager.NewScheduler();
        auto* a = scheduler->NewTask()->MainThread()->Functor([&] { sequence = sequence * 10 + 1; });
        auto* b = scheduler->NewTask()->MainThread()->Functor([&] { sequence = sequence * 10 + 2; });
        scheduler->NewTask()->MainThread()->DependsOn(a)->DependsOn(b)->Functor([&] {
            sequence = sequence * 10 + 3;
        });
        scheduler->Execute({b, a}, true);
        const int before = sequence;
        scheduler.reset(); // implicitly submit the dependent after both parents have finished
        std::printf("before implicit submission=%d final=%d\n", before, sequence);
        return before == 21 && sequence == 213;
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    cacore::CAModuleManager modules;
    cacore::IModuleManager* registry = &modules;
    CA_ADD_MODULE(registry, ThreadManager);
    registry->LinkModules();
    auto* manager = registry->GetInstance<CThreadManager>();
    if (!manager)
        return 2;
    std::string_view name(argv[1]);
    std::printf("case=%s entry\n", argv[1]);
    bool ok;
    if (name == "budget")
    {
        const auto* configured = std::getenv("CASCADED_WORKERS");
        const unsigned expected = configured ? std::strtoul(configured, nullptr, 10) : 4;
        std::printf("background workers = %u\n", manager->BackgroundWorkerCount());
        ok = manager->BackgroundWorkerCount() == expected;
    }
    else if (name == "common" || name == "dedicated") ok = queueCase(*manager, name == "dedicated");
    else if (name == "external" || name == "handoff") ok = affinity(*manager, name == "handoff");
    else if (name == "event-late") ok = lateSignal(*manager);
    else if (name == "event-early") ok = earlySignal(*manager);
    else if (name == "event-frame") ok = crossFrame(*manager);
    else if (name == "batches") ok = batches(*manager);
    else if (name == "mixed") ok = mixed(*manager);
    else if (name == "selection") ok = selection(*manager);
    else if (name == "nested") ok = nested(*manager);
    else if (name == "split-dependency") ok = splitDependency(*manager);
    else if (name == "executors") ok = executors(*manager);
    else return 2;
    std::puts(ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
