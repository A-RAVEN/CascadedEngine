#include "pch.h"
#include "ThreadManager_Impl.h"
#include <NativeWorkerScope.h>
#include <WorkerDispatcher.h>

#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>

using namespace thread_management;
using namespace std::chrono_literals;

namespace
{
    constexpr auto timeout = 3s;
    std::atomic<const char*> stage = "startup";

    void Require(bool ok, const char* failure)
    {
        if (ok) return;
        std::fprintf(stderr, "FAIL %s: %s\n", stage.load(), failure);
        std::fflush(stderr);
        std::_Exit(1);
    }

    void Stage(const char* name)
    {
        stage = name;
        std::fprintf(stderr, "stage %s\n", name);
    }

    template<class T>
    T Await(std::future<T>& value, const char* failure)
    {
        Require(value.wait_for(timeout) == std::future_status::ready, failure);
        return value.get();
    }

    template<class F>
    void WaitUntil(F ready, const char* failure)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!ready())
        {
            Require(std::chrono::steady_clock::now() < deadline, failure);
            std::this_thread::yield();
        }
    }

    template<class Exception, class F>
    void Expect(F run, const char* failure)
    {
        try { run(); }
        catch (const Exception&) { return; }
        Require(false, failure);
    }

    struct CallbackError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    void ExpectFailure(TaskScheduler& scheduler, std::string_view message)
    {
        try { scheduler.RethrowIfFailed(); }
        catch (const CallbackError& failure)
        {
            Require(failure.what() == message, "did not preserve the original callback error");
            return;
        }
        Require(false, "did not expose callback error");
    }

    void CapacityAndPump(unsigned workers)
    {
        ThreadManager_Impl pool;
        pool.InitializeThreadCount(nullptr, workers + 1);
        const auto owner = GetCurrentThreadId();
        Require(pool.BackgroundWorkerCount() == workers && !pool.IsCurrentWorker(),
            "capacity must exclude the main thread");
        auto scheduler = pool.NewScheduler();
        unsigned mainCalls = 0;
        auto mainWork = [&] {
            Require(GetCurrentThreadId() == owner && !pool.IsCurrentWorker(), "main work ran off the owner thread");
            ++mainCalls;
        };
        auto* a = scheduler->NewTask()->MainThread()->Functor(mainWork);
        auto* b = scheduler->NewTask()->MainThread()->Functor(mainWork);
        auto* c = scheduler->NewTask()->MainThread()->Functor(mainWork);
        scheduler->Execute({a, b, c}, false);

        if (workers)
        {
            std::promise<void> ran;
            auto done = ran.get_future();
            Require(scheduler->TryPostWorker([&] {
                Require(pool.IsCurrentWorker() && GetCurrentThreadId() != owner, "invalid worker identity");
                Expect<std::logic_error>([&] { pool.PumpMainThread(2); }, "worker was permitted to pump");
                ran.set_value();
            }), "background exclusive callback rejected");
            Await(done, "background work depended on the main thread pumping");
        }
        else
        {
            Require(!scheduler->TryPostWorker([] { Require(false, "worker callback ran with zero capacity"); }),
                "post accepted with zero workers");
            Require(NativeWorkerScope::Create(&pool) == nullptr, "native worker scope opened with zero capacity");
            WorkerDispatcher dispatcher(pool);
            Require(!dispatcher.Post(0, [] { Require(false, "dispatcher callback ran with zero capacity"); }),
                "dispatcher accepted with zero workers");
        }

        std::thread external([&] {
            Require(!pool.IsCurrentWorker(), "external thread identified as worker");
            Expect<std::logic_error>([&] { pool.PumpMainThread(2); }, "external thread was permitted to pump");
        });
        external.join();
        Require(pool.PumpMainThread(0) == 0 && mainCalls == 0, "zero budget consumed main work");
        Require(pool.PumpMainThread(2) == 2 && mainCalls == 2, "first pump did not consume exactly two tasks");
        Require(pool.PumpMainThread(2) == 1 && mainCalls == 3, "second pump did not consume exactly one task");
        Require(pool.PumpMainThread(2) == 0, "empty pump reported work");
        scheduler->WaitAll();
        scheduler->RethrowIfFailed();
    }

    void QueueValidation(ThreadManager_Impl& pool)
    {
        pool.AddTaskQueue("LifecycleDedicated", {2});
        Expect<std::invalid_argument>([&] { pool.AddTaskQueue("LifecycleDedicated", {1}); }, "duplicate queue accepted");
        Expect<std::invalid_argument>([&] { pool.AddTaskQueue("LifecycleRetry", {}); }, "empty membership accepted");
        Expect<std::invalid_argument>([&] { pool.AddTaskQueue("LifecycleRetry", {1, 1}); }, "duplicate members accepted");
        Expect<std::invalid_argument>([&] { pool.AddTaskQueue("LifecycleRetry", {1, 3}); }, "out-of-range member accepted");
        pool.AddTaskQueue("LifecycleRetry", {0, 1});

        auto rejected = [] { Require(false, "a rejected batch executed user work"); };
        std::weak_ptr<int> released;
        unsigned successful = 0;
        {
            auto scheduler = pool.NewScheduler();
            auto payload = std::make_shared<int>(7);
            released = payload;
            auto* valid = scheduler->NewTask()->MainThread()->Functor(rejected);
            auto* unknown = scheduler->NewTask()->Thread("LifecycleUnknown")->Functor([payload, rejected] { rejected(); });
            auto* dependent = scheduler->NewTask()->MainThread()->DependsOn(valid)->Functor(rejected);
            scheduler->NewTask()->MainThread()->Functor([&] { ++successful; });
            payload.reset();
            scheduler->Execute({valid, unknown, dependent}, false);
            scheduler->WaitAll();
            Expect<std::invalid_argument>([&] { scheduler->RethrowIfFailed(); }, "unknown queue error was not reported");
        }
        Require(successful == 1 && released.expired(), "rejected batch retained work or blocked unselected tasks");

        // A failed lookup must not reserve a queue ID or alter previous membership.
        pool.AddTaskQueue("LifecycleUnknown", {0});
        auto scheduler = pool.NewScheduler();
        std::atomic<unsigned> dedicated = 0;
        scheduler->NewTask()->Thread("LifecycleDedicated")->Functor([&] {
            PWSTR name = nullptr;
            Require(SUCCEEDED(GetThreadDescription(GetCurrentThread(), &name)), "worker name unavailable");
            const bool matches = std::wstring_view(name) == L"General Thread 2";
            LocalFree(name);
            Require(matches, "queue registration changed dedicated worker membership");
            ++dedicated;
        });
        scheduler->NewTask()->Thread("LifecycleUnknown")->Functor([&] { ++successful; });
        scheduler->WaitAll();
        scheduler->RethrowIfFailed();
        Require(dedicated == 1 && successful == 2, "valid queues stopped working after rejected registration or submission");
    }

    void TaskFailure(ThreadManager_Impl& pool)
    {
        auto scheduler = pool.NewScheduler();
        unsigned independent = 0;
        auto unexpected = [] { Require(false, "a failure released an event or dependent callback"); };
        auto* fail = scheduler->NewTask()->MainThread()->SignalEvent("LifecycleSuccessOnly")->Functor([] {
            throw CallbackError("first failure");
        });
        auto* second = scheduler->NewTask()->MainThread()->Functor([] { throw CallbackError("second failure"); });
        auto* dependent = scheduler->NewTask()->MainThread()->DependsOn(fail)->Functor(unexpected);
        auto* transitive = scheduler->NewTask()->MainThread()->DependsOn(dependent)->Functor(unexpected);
        auto* waiting = scheduler->NewTask()->MainThread()->WaitOnEvent("LifecycleSuccessOnly")->Functor(unexpected);
        scheduler->Execute({fail, dependent, transitive, waiting}, false);
        Require(pool.PumpMainThread(8) >= 1, "failed task was not pumped");
        scheduler->Execute({second}, false);
        Require(pool.PumpMainThread(8) >= 1, "second failure was not pumped");
        auto* next = scheduler->NewTask()->MainThread()->Functor([&] { ++independent; });
        scheduler->Execute({next}, false);
        pool.PumpMainThread(8);
        Require(independent == 1, "failure prevented independent work");
        scheduler->RequestCancel();
        scheduler->WaitAll();
        ExpectFailure(*scheduler, "first failure");
    }

    void GraphFailure(ThreadManager_Impl& pool)
    {
        pool.AddTaskQueue("LifecycleGraph", {1});
        auto scheduler = pool.NewScheduler();
        std::promise<void> entered, thrown, release;
        auto started = entered.get_future();
        auto failing = thrown.get_future();
        auto gate = release.get_future();
        std::atomic<bool> childDone = false;
        auto* graph = scheduler->NewTaskGraph()->Thread("LifecycleGraph")->Func([&](TaskScheduler* child) {
            auto* running = child->NewTask()->Thread("LifecycleDedicated")->Functor([&] {
                entered.set_value();
                Await(gate, "graph child was not released");
                childDone = true;
            });
            child->Execute({running}, false);
            Await(started, "graph child did not enter before construction failed");
            thrown.set_value();
            throw CallbackError("graph construction");
        });
        auto* dependent = scheduler->NewTask()->MainThread()->DependsOn(graph)->Functor([] {
            Require(false, "graph construction failure allowed a dependent to run");
        });
        scheduler->Execute({graph, dependent}, false);
        Await(failing, "graph did not fail after submitting its child");
        auto wait = std::async(std::launch::async, [&] {
            scheduler->WaitAll();
            Require(childDone, "outer wait returned before a graph child exited");
        });
        Require(wait.wait_for(30ms) == std::future_status::timeout, "outer wait returned while graph child was held");
        release.set_value();
        WaitUntil([&] {
            pool.PumpMainThread(4);
            return wait.wait_for(0s) == std::future_status::ready;
        }, "outer wait did not settle its graph and dependent");
        Await(wait, "outer wait did not finish after graph child exited");
        ExpectFailure(*scheduler, "graph construction");
    }

    void ParallelFailure(ThreadManager_Impl& pool)
    {
        auto scheduler = pool.NewScheduler();
        std::atomic<unsigned> seen = 0;
        auto* parallel = scheduler->NewTaskParallelFor()->JobCount(4)->Functor([&](uint32_t i) {
            Require(i < 4, "parallel iteration index out of range");
            const unsigned bit = 1u << i;
            Require((seen.fetch_or(bit) & bit) == 0, "parallel iteration ran twice");
            if (i == 0) throw CallbackError("parallel iteration 0");
        });
        scheduler->NewTask()->DependsOn(parallel)->Functor([] {
            Require(false, "parallel failure allowed a dependent to run");
        });
        scheduler->WaitAll();
        Require(seen == 15, "parallel failure suppressed independent iterations");
        ExpectFailure(*scheduler, "parallel iteration 0");
    }

    void SignalAndCancel(ThreadManager_Impl& pool, const char* event, bool signalFirst, bool concurrent)
    {
        auto waiting = pool.NewScheduler();
        auto signaling = pool.NewScheduler();
        auto payload = std::make_shared<int>(7);
        std::weak_ptr<int> retained = payload;
        std::atomic<unsigned> ran = 0;
        auto* waiter = waiting->NewTask()->Thread(CThreadManager::WorkerQueueName())->WaitOnEvent(event)
            ->Functor([payload, &ran] { ++ran; });
        auto* signal = signaling->NewTask()->MainThread()->SignalEvent(event);
        payload.reset();
        waiting->Execute({waiter}, false);
        Require(ran == 0, "an event waiter ran before the matching signal");

        if (concurrent)
        {
            std::barrier start(2);
            std::thread cancel([&] { start.arrive_and_wait(); waiting->RequestCancel(); });
            start.arrive_and_wait();
            signaling->Execute({signal}, true);
            cancel.join();
        }
        else if (signalFirst)
        {
            signaling->Execute({signal}, true);
            waiting->WaitAll();
            waiting->RequestCancel();
        }
        else
        {
            waiting->RequestCancel();
            waiting->WaitAll();
            signaling->Execute({signal}, true);
        }
        waiting->WaitAll();
        waiting->RethrowIfFailed();
        Require(waiting->CancellationRequested(), "cancellation request was not visible");
        Require(concurrent ? ran <= 1 : ran == unsigned(signalFirst), "unexpected event waiter invocation count");
        WaitUntil([&] { return retained.expired(); }, "settled event task retained its capture");
    }

    TaskScheduler* posted = nullptr;

    void AwaitCallback()
    {
        posted->WaitAll();
    }

    void WorkerPost(ThreadManager_Impl& pool)
    {
        auto scheduler = pool.NewScheduler();
        auto payload = std::make_shared<int>(7);
        std::weak_ptr<int> retained = payload;
        std::atomic<unsigned> invoked = 0;
        TaskScheduler_Impl::rejectBeforePublish = true;
        bool accepted = scheduler->TryPostWorker([p = std::move(payload), &invoked] { ++invoked; });
        TaskScheduler_Impl::rejectBeforePublish = false;
        Require(!accepted && retained.expired() && invoked == 0, "rejection retained or invoked a worker callback");

        posted = scheduler.get();
        TaskScheduler_Impl::afterPublish = AwaitCallback;
        accepted = scheduler->TryPostWorker([&] {
            Require(pool.IsCurrentWorker() && ++invoked == 1, "accepted callback lost affinity or ran twice");
        });
        TaskScheduler_Impl::afterPublish = nullptr;
        posted = nullptr;
        Require(accepted && invoked == 1, "accepted callback did not complete before the submitter returned");
        scheduler->WaitAll();
    }

    void WorkerWrappers(ThreadManager_Impl& pool)
    {
        auto count = [](void* value) { ++*static_cast<std::atomic<unsigned>*>(value); };
        std::atomic<unsigned> nativeCalls = 0;
        NativeWorkerScope scope(pool);
        WorkerDispatcher dispatcher(pool);
        auto first = std::make_shared<int>(1), second = std::make_shared<int>(2);
        std::weak_ptr<int> firstRetained = first, secondRetained = second;
        auto unexpected = [] { Require(false, "rejected dispatcher callback ran"); };
        TaskScheduler_Impl::rejectBeforePublish = true;
        const bool nativeRejected = !scope.Post(count, &nativeCalls);
        const bool independentRejected = !dispatcher.Post(0, [p = std::move(first), unexpected] { unexpected(); });
        const bool laneRejected = !dispatcher.Post(1, [p = std::move(second), unexpected] { unexpected(); });
        TaskScheduler_Impl::rejectBeforePublish = false;
        Require(nativeRejected && independentRejected && laneRejected && !nativeCalls &&
            firstRetained.expired() && secondRetained.expired(), "worker wrapper reported success or retained rejected work");

        std::promise<void> entered, release;
        auto started = entered.get_future();
        auto gate = release.get_future();
        std::atomic<unsigned> lane = 0;
        Require(dispatcher.Post(1, [&] {
            Require(pool.IsCurrentWorker() && ++lane == 1, "invalid serial lane start");
            entered.set_value();
            Await(gate, "serial lane was not released");
            ++lane;
        }), "rejected lane could not be used again");
        Await(started, "first lane callback did not enter");
        Require(dispatcher.Post(1, [&] { Require(++lane == 3, "same-lane callbacks overlapped"); }),
            "second same-lane callback rejected");
        Require(scope.Post(count, &nativeCalls), "native scope did not recover from rejection");
        scope.CloseAndJoin();
        Require(lane == 1 && nativeCalls == 1 && !scope.Post(count, &nativeCalls),
            "native scope could not drain independently or accepted work after close");
        release.set_value();
        dispatcher.CloseAndJoin();
        Require(lane == 3 && !dispatcher.Post(0, unexpected), "dispatcher lost accepted work or reopened");
    }

    void CloseAndJoin()
    {
        ThreadManager_Impl pool;
        pool.InitializeThreadCount(nullptr, 2);
        auto scheduler = pool.NewScheduler();
        std::promise<void> entered, release;
        auto started = entered.get_future();
        auto gate = release.get_future();
        auto* running = scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())->Functor([&] {
            entered.set_value();
            WaitUntil([&] { return scheduler->CancellationRequested(); }, "running task could not observe cancellation");
            Await(gate, "running task was not released");
            throw CallbackError("in-flight failure during close");
        });
        scheduler->Execute({running}, false);
        Await(started, "ordinary task did not start before closing");

        auto unexpected = [] { Require(false, "canceled ordinary work was invoked"); };
        auto* queued = scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())->Functor(unexpected);
        auto* waiting = scheduler->NewTask()->WaitOnEvent("LifecycleNoSignal")->Functor(unexpected);
        scheduler->Execute({queued, waiting}, false);
        scheduler->NewTask()->Functor(unexpected);
        auto payload = std::make_shared<int>(7);
        std::weak_ptr<int> retained = payload;
        std::atomic<unsigned> calls = 0;
        Require(scheduler->TryPostWorker([p = std::move(payload), &calls] { ++calls; }),
            "must-run callback rejected before close");

        auto closing = std::async(std::launch::async, [&] { scheduler->CloseAndWait(); });
        WaitUntil([&] { return scheduler->CancellationRequested(); }, "close did not request cancellation");
        Require(!scheduler->TryPostWorker(unexpected), "close admitted a new callback");
        Require(!retained.expired() && calls == 0 && closing.wait_for(0s) == std::future_status::timeout,
            "close returned before held work exited or dropped an accepted callback");
        release.set_value();
        Await(closing, "close did not finish after releasing the held task");
        Require(calls == 1, "already accepted callback did not run exactly once");
        WaitUntil([&] { return retained.expired(); }, "close retained a completed callback");
        Expect<std::logic_error>([&] { scheduler->NewTask(); }, "closed scheduler allowed new ordinary work");
        scheduler->WaitAll();
        ExpectFailure(*scheduler, "in-flight failure during close");
    }

    void SelfWait(ThreadManager_Impl& pool)
    {
        auto scheduler = pool.NewScheduler();
        std::atomic<unsigned> nested = 0;
        scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())->Functor([&] {
            Expect<std::logic_error>([&] { scheduler->WaitAll(); }, "self wait did not identify its scope");
        });
        scheduler->NewTaskGraph()->Func([&](TaskScheduler* child) {
            child->NewTask()->Functor([&] { ++nested; });
            child->WaitAll();
        });
        scheduler->WaitAll();
        scheduler->RethrowIfFailed();
        Require(nested == 1, "legitimate child wait failed");

        // The main queue only advances after the submitting handle is gone.
        // The final reference therefore belongs to the executing callback.
        auto last = pool.NewScheduler();
        auto* holder = last->NewTask()->MainThread()->Functor([keep = last, &nested] {
            ++nested;
        });
        last->Execute({holder}, false);
        last.reset();
        Require(pool.PumpMainThread(1) == 1 && nested == 2, "last callback reference could not retire");
    }
}

int main()
{
    std::promise<void> complete;
    auto done = complete.get_future();
    std::thread watchdog([&] {
        Require(done.wait_for(30s) == std::future_status::ready, "scheduler regression timed out");
    });

    try
    {
        Stage("zero background workers and main pump");
        CapacityAndPump(0);
        Stage("one background worker and main pump");
        CapacityAndPump(1);
        Stage("four background workers and main pump");
        CapacityAndPump(4);
        {
            ThreadManager_Impl pool;
            pool.InitializeThreadCount(nullptr, 3);
            Stage("queue registration and rejected batch");
            QueueValidation(pool);
            Stage("task failure, dependencies and events");
            TaskFailure(pool);
            Stage("graph construction failure with in-flight child");
            GraphFailure(pool);
            Stage("parallel iteration failure");
            ParallelFailure(pool);
            Stage("event signal and cancellation ordering");
            SignalAndCancel(pool, "LifecycleSignalFirst", true, false);
            SignalAndCancel(pool, "LifecycleCancelFirst", false, false);
            for (int i = 0; i < 16; ++i)
            {
                char event[40];
                std::snprintf(event, sizeof event, "LifecycleEventRace%d", i);
                SignalAndCancel(pool, event, false, true);
            }
            Stage("worker post rejection and early completion");
            WorkerPost(pool);
            Stage("native scope and serial dispatcher admission");
            WorkerWrappers(pool);
            Stage("self wait and legitimate nested wait");
            SelfWait(pool);
        }
        Stage("closing with in-flight and queued work");
        CloseAndJoin();
    }
    catch (const std::exception& failure) { Require(false, failure.what()); }
    catch (...) { Require(false, "unexpected non-standard exception"); }

    complete.set_value();
    watchdog.join();
    std::puts("PASS task lifecycle");
}
