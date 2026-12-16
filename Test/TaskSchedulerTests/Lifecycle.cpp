#include "pch.h"
#include "ThreadManager_Impl.h"
#include <NativeWorkerScope.h>
#include <WorkerDispatcher.h>

#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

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

    void AwaitWithPump(ThreadManager_Impl& pool, std::future<void>& wait, const char* failure)
    {
        WaitUntil([&] {
            pool.PumpMainThread(4);
            return wait.wait_for(0s) == std::future_status::ready;
        }, failure);
        wait.get();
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

    bool CurrentThreadNamed(std::wstring_view expected)
    {
        PWSTR name = nullptr;
        Require(SUCCEEDED(GetThreadDescription(GetCurrentThread(), &name)) && name, "worker name unavailable");
        const bool matches = std::wstring_view(name) == expected;
        LocalFree(name);
        return matches;
    }

    void RequireRejectedPost(TaskScheduler& scheduler, const ExecutionTarget& target, PostResult expected)
    {
        auto payload = std::make_shared<int>(1);
        std::weak_ptr<int> retained = payload;
        auto result = scheduler.TryPost(target, [keep = std::move(payload)] {
            Require(false, "rejected post invoked its callback");
        });
        Require(result == expected, "post returned an incorrect rejection reason");
        Require(retained.expired(), "rejected post retained its callback");
    }

    void DispatchTargets(ThreadManager_Impl& pool, unsigned workers)
    {
        const auto owner = GetCurrentThreadId();
        const auto workerName = L"General Thread " + std::to_wstring(workers);
        if (workers) pool.AddTaskQueue("LifecycleDispatchDedicated", {workers});
        auto scheduler = pool.NewScheduler();
        std::array<unsigned, 3> mainCalls{};
        unsigned pumped = 0;
        std::atomic<unsigned> workerCalls = 0, namedCalls = 0;
        std::promise<void> submitted, workerRan, namedRan;
        auto submission = submitted.get_future();
        auto workerDone = workerRan.get_future();
        auto namedDone = namedRan.get_future();
        auto waiting = std::async(std::launch::async, [&] {
            Require(!pool.IsCurrentWorker() && GetCurrentThreadId() != owner, "dispatch was not submitted externally");
            for (unsigned i = 0; i < mainCalls.size(); ++i)
            {
                const auto target = !workers && i == 2 ? ExecutionTarget::Named(CThreadManager::MainThreadName()) :
                    ExecutionTarget::Main();
                Require(scheduler->TryPost(target, [&, i] {
                    Require(GetCurrentThreadId() == owner && !pool.IsCurrentWorker(), "main post ran off the owner thread");
                    Require(++mainCalls[i] == 1, "main post ran twice");
                    ++pumped;
                }) == PostResult::Accepted, "main post was rejected");
            }
            if (workers)
            {
                Require(scheduler->TryPost(ExecutionTarget::Worker(), [&] {
                    Require(pool.IsCurrentWorker() && GetCurrentThreadId() != owner && ++workerCalls == 1,
                        "worker post lost affinity or ran twice");
                    workerRan.set_value();
                }) == PostResult::Accepted, "worker post was rejected");
                Require(scheduler->TryPost(ExecutionTarget::Named("LifecycleDispatchDedicated"), [&] {
                    Require(pool.IsCurrentWorker() && CurrentThreadNamed(workerName) && ++namedCalls == 1,
                        "named post violated queue membership or ran twice");
                    namedRan.set_value();
                }) == PostResult::Accepted, "registered named post was rejected");
            }
            else
                RequireRejectedPost(*scheduler, ExecutionTarget::Worker(), PostResult::NoWorkers);
            submitted.set_value();
            scheduler->WaitAll();
        });
        Await(submission, "external thread did not finish posting");
        if (workers)
        {
            Await(workerDone, "worker post depended on a main-thread pump");
            Await(namedDone, "dedicated named post depended on a main-thread pump");
        }
        Require(waiting.wait_for(30ms) == std::future_status::timeout, "external wait did not cover pending main posts");
        Require(pool.PumpMainThread(0) == 0 && pumped == 0, "zero budget executed a main post");
        Require(pool.PumpMainThread(2) == 2 && pumped == 2, "first pump missed its main post budget");
        Require(pool.PumpMainThread(2) == 1 && pumped == 3, "second pump missed the remaining main post");
        Await(waiting, "external wait did not settle after the main pump");
        scheduler->RethrowIfFailed();
        Require(pool.PumpMainThread(2) == 0 && workerCalls == unsigned(workers > 0) && namedCalls == unsigned(workers > 0),
            "dispatch did not settle each accepted callback once");
    }

    void DispatchRejection(ThreadManager_Impl& pool)
    {
        auto scheduler = pool.NewScheduler();
        const cacore::NameHash retryQueue("LifecycleDispatchRetry");
        Require(scheduler->TryPost(ExecutionTarget::Main(), {}) == PostResult::EmptyCallback, "empty post was not rejected");
        RequireRejectedPost(*scheduler, ExecutionTarget::Named(cacore::NameHash{}), PostResult::InvalidTarget);
        RequireRejectedPost(*scheduler, ExecutionTarget::Named(retryQueue), PostResult::InvalidTarget);
        pool.AddTaskQueue(retryQueue, {0});

        // Re-enter from the rejected capture's deleter. Rollback must release it outside the admission lock.
        unsigned retried = 0;
        auto payload = std::shared_ptr<int>(new int(1), [&](int* value) {
            delete value;
            TaskScheduler_Impl::rejectBeforePublish = false;
            Require(scheduler->TryPost(ExecutionTarget::Named(retryQueue), [&] { ++retried; }) == PostResult::Accepted,
                "rollback prevented a new post on the same scope");
        });
        std::weak_ptr<int> retained = payload;
        TaskScheduler_Impl::rejectBeforePublish = true;
        auto result = scheduler->TryPost(ExecutionTarget::Main(), [keep = std::move(payload)] {
            Require(false, "unpublished callback ran");
        });
        TaskScheduler_Impl::rejectBeforePublish = false;
        Require(result == PostResult::PublishFailed && retained.expired(), "publish failure did not release its callback");
        scheduler->WaitAll();
        scheduler->RethrowIfFailed();
        Require(retried == 1, "rollback did not settle the retry exactly once");
    }

    uint32_t IndexWork(uint32_t i, bool skew)
    {
        uint32_t value = i ^ 0x24681357u;
        const uint32_t rounds = skew && (i == 17 || i % 1024 >= 1016) ? 512 : 19;
        for (uint32_t round = 0; round < rounds; ++round)
            value = (value ^ (value >> 13)) * 0x9e3779b1u + round;
        return value;
    }

    void ParallelCoverage(ThreadManager_Impl& pool, uint32_t n, bool skew = false)
    {
        const DWORD owner = GetCurrentThreadId();
        std::vector<std::atomic_uint> seen(n);
        std::vector<uint32_t> results(n);
        std::vector<DWORD> threads(n);
        auto scheduler = pool.NewScheduler();
        scheduler->NewTaskParallelFor()->JobCount(n)->Functor([&, calls = 0u](uint32_t i) mutable {
            // A regression sharing this callback among indices must still have a defined counter access.
            Require(std::atomic_ref<unsigned>(calls).fetch_add(1) == 0,
                "parallel indices shared a mutable callback copy");
            Require(i < n, "parallel iteration ran outside its index range");
            Require(seen[i].fetch_add(1) == 0, "parallel iteration ran twice");
            threads[i] = GetCurrentThreadId();
            Require(threads[i] == owner ? !pool.IsCurrentWorker() : pool.IsCurrentWorker(),
                "parallel index ran on an ineligible thread");
            results[i] = IndexWork(i, skew);
        });
        scheduler->WaitAll();
        scheduler->RethrowIfFailed();

        std::map<DWORD, unsigned> counts;
        for (uint32_t i = 0; i < n; ++i)
        {
            Require(seen[i] == 1 && results[i] == IndexWork(i, skew), "parallel coverage or serial comparison failed");
            ++counts[threads[i]];
        }
        const auto workers = pool.BackgroundWorkerCount();
        Require(counts.size() <= workers + 1, "parallel run exceeded the participating thread budget");
        std::fprintf(stderr, "parallel workers=%u indices=%u skew=%d", workers, n, skew);
        for (const auto& [thread, count] : counts)
            std::fprintf(stderr, " thread=%lu%s:%u", thread, thread == owner ? "(main)" : "", count);
        std::fputc('\n', stderr);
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

        DispatchTargets(pool, workers);
        for (uint32_t size : {0u, 1u, 3u, 37u, 4099u})
            ParallelCoverage(pool, size);
        ParallelCoverage(pool, 4099, true);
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
            scheduler->Execute({valid, unknown, dependent, valid}, true);
            Expect<std::invalid_argument>([&] { scheduler->RethrowIfFailed(); }, "unknown queue error was not reported");
            Require(successful == 0, "rejected selection consumed an unselected task");
            auto* retry = scheduler->NewTask()->MainThread()->Functor([&] { ++successful; });
            scheduler->Execute({retry, retry}, true);
            Require(successful == 1, "same scheduler could not accept a new task after rejection");
            scheduler->WaitAll();
        }
        Require(successful == 2 && released.expired(), "rejected batch retained work or blocked unselected tasks");

        // A failed lookup must not reserve a queue ID or alter previous membership.
        pool.AddTaskQueue("LifecycleUnknown", {0});
        auto scheduler = pool.NewScheduler();
        std::atomic<unsigned> dedicated = 0;
        scheduler->NewTask()->Thread("LifecycleDedicated")->Functor([&] {
            Require(CurrentThreadNamed(L"General Thread 2"), "queue registration changed dedicated worker membership");
            ++dedicated;
        });
        scheduler->NewTask()->Thread("LifecycleUnknown")->Functor([&] { ++successful; });
        scheduler->WaitAll();
        scheduler->RethrowIfFailed();
        Require(dedicated == 1 && successful == 3, "valid queues stopped working after rejected registration or submission");
    }

    void PartialBusy(ThreadManager_Impl& pool)
    {
        const DWORD owner = GetCurrentThreadId();
        auto scheduler = pool.NewScheduler();
        std::promise<DWORD> firstEntered, secondFinished;
        std::promise<void> release;
        auto firstStarted = firstEntered.get_future();
        auto secondDone = secondFinished.get_future();
        auto gate = release.get_future();
        std::atomic<unsigned> first = 0, second = 0;
        std::atomic<bool> firstDone = false;
        unsigned unselected = 0, joined = 0;
        auto* a = scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())->Functor([&] {
            Require(pool.IsCurrentWorker() && ++first == 1, "first partial selection lost affinity or ran twice");
            firstEntered.set_value(GetCurrentThreadId());
            Await(gate, "first partial selection was not released");
            firstDone = true;
        });
        auto* b = scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())->Functor([&] {
            Require(pool.IsCurrentWorker() && ++second == 1, "second partial selection lost affinity or ran twice");
            secondFinished.set_value(GetCurrentThreadId());
        });
        scheduler->NewTask()->MainThread()->Functor([&] {
            Require(GetCurrentThreadId() == owner, "unselected main task ran on an ineligible thread");
            ++unselected;
        });
        scheduler->NewTask()->MainThread()->DependsOn(a)->DependsOn(b)->Functor([&] {
            Require(firstDone && second == 1, "cross-batch join preceded a prerequisite");
            ++joined;
        });

        scheduler->Execute({a, a}, false);
        const DWORD firstThread = Await(firstStarted, "first partial selection did not occupy a shared worker");
        scheduler->Execute({b, b}, false);
        const DWORD secondThread = Await(secondDone, "an idle eligible worker did not consume the second selection");
        Require(firstThread != secondThread && !firstDone && pool.PumpMainThread(4) == 0,
            "partial selection repeated a worker or released unselected main work");
        Require(unselected == 0 && joined == 0, "partial selection consumed an unselected task");

        auto waiting = std::async(std::launch::async, [&] { scheduler->WaitAll(); });
        WaitUntil([&] {
            pool.PumpMainThread(4);
            return unselected == 1;
        }, "WaitAll did not submit the unselected main task");
        Require(joined == 0 && waiting.wait_for(30ms) == std::future_status::timeout,
            "cross-batch wait returned before the held selection finished");
        release.set_value();
        AwaitWithPump(pool, waiting, "cross-batch wait did not finish");
        scheduler->RethrowIfFailed();
        Require(first == 1 && second == 1 && joined == 1 && unselected == 1, "partial work did not settle exactly once");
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
        AwaitWithPump(pool, wait, "outer wait did not settle its graph and dependent");
        ExpectFailure(*scheduler, "graph construction");
    }

    void ParallelReadiness(ThreadManager_Impl& pool, uint32_t n, bool signalFirst)
    {
        char begin[48], end[48];
        std::snprintf(begin, sizeof begin, "LifecycleParallelStart%u-%d", n, signalFirst);
        std::snprintf(end, sizeof end, "LifecycleParallelFinish%u-%d", n, signalFirst);
        auto scheduler = pool.NewScheduler();
        auto signaling = pool.NewScheduler();
        const DWORD owner = GetCurrentThreadId();
        std::atomic<bool> dependencyReady = false, signaled = false, tailDone = false;
        std::atomic<unsigned> calls = 0;
        unsigned dependents = 0, completions = 0;
        std::promise<void> dependencyEntered, tailEntered, release;
        auto dependencyStarted = dependencyEntered.get_future();
        auto tailStarted = tailEntered.get_future();
        auto gate = release.get_future();

        auto* prerequisite = scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())->Functor([&] {
            dependencyReady = true;
            dependencyEntered.set_value();
        });
        auto* signal = signaling->NewTask()->Thread(CThreadManager::WorkerQueueName())->SignalEvent(begin)->Functor([&] {
            signaled = true;
        });
        auto* parallel = scheduler->NewTaskParallelFor()->JobCount(n)->DependsOn(prerequisite)
            ->WaitOnEvent(begin)->SignalEvent(end)->Functor([&](uint32_t i) {
                Require(dependencyReady && signaled, "parallel iteration bypassed a dependency or start event");
                Require(GetCurrentThreadId() == owner || pool.IsCurrentWorker(), "external waiter executed a parallel index");
                Require(i < n, "parallel index exceeded the ready range");
                ++calls;
                if (i == n - 1)
                {
                    tailEntered.set_value();
                    Await(gate, "last parallel index was not released");
                    tailDone = true;
                }
            });
        auto afterTail = [&] {
            Require(tailDone && calls == n, "parallel completion became visible before every index exited");
        };
        auto* dependent = scheduler->NewTask()->MainThread()->DependsOn(parallel)->Functor([&] { afterTail(); ++dependents; });
        auto* completed = scheduler->NewTask()->MainThread()->WaitOnEvent(end)->Functor([&] { afterTail(); ++completions; });
        scheduler->Execute({parallel, dependent, completed}, false);
        Require(calls == 0, "unready batch started parallel work");
        if (signalFirst)
        {
            signaling->Execute({signal}, true);
            Require(calls == 0, "start event alone released the parallel batch");
            scheduler->Execute({prerequisite}, false);
        }
        else
        {
            scheduler->Execute({prerequisite}, false);
            Await(dependencyStarted, "parallel prerequisite did not run");
            Require(calls == 0, "prerequisite alone released the parallel batch");
            signaling->Execute({signal}, false);
        }

        auto waiting = std::async(std::launch::async, [&] { scheduler->WaitAll(); });
        Await(tailStarted, "ready parallel batch did not reach its last index");
        pool.PumpMainThread(4);
        Require(dependents == 0 && completions == 0 && waiting.wait_for(30ms) == std::future_status::timeout,
            "parallel batch completed while the last index was held");
        release.set_value();
        AwaitWithPump(pool, waiting, "parallel batch did not finish after the last index was released");
        scheduler->RethrowIfFailed();
        signaling->WaitAll();
        signaling->RethrowIfFailed();
        Require(dependents == 1 && completions == 1, "successful parallel batch did not release exactly one dependent and event");
    }

    template<uint32_t n>
    void ParallelFailure(ThreadManager_Impl& pool)
    {
        auto scheduler = pool.NewScheduler();
        auto observer = pool.NewScheduler();
        std::array<std::atomic_uint, n> seen{};
        std::promise<void> tailEntered, release;
        auto tailStarted = tailEntered.get_future();
        auto gate = release.get_future();
        auto* observed = observer->NewTask()->MainThread()->WaitOnEvent("LifecycleParallelFailed")->Functor([] {
            Require(false, "parallel failure emitted a success event");
        });
        observer->Execute({observed}, false);
        auto* parallel = scheduler->NewTaskParallelFor()->JobCount(n)->SignalEvent("LifecycleParallelFailed")->Functor([&](uint32_t i) {
            Require(i < n && seen[i].fetch_add(1) == 0, "parallel failure produced an invalid or repeated index");
            if (i == 0) throw CallbackError("parallel iteration 0");
            if (i == n - 1)
            {
                tailEntered.set_value();
                Await(gate, "last index in the failing batch was not released");
            }
        });
        auto* dependent = scheduler->NewTask()->MainThread()->DependsOn(parallel)->Functor([] {
            Require(false, "parallel failure allowed a dependent to run");
        });
        scheduler->Execute({parallel, dependent}, false);
        auto waiting = std::async(std::launch::async, [&] { scheduler->WaitAll(); });
        Await(tailStarted, "parallel failure suppressed the final independent index");
        pool.PumpMainThread(4);
        Require(waiting.wait_for(30ms) == std::future_status::timeout, "failed parallel batch returned before the last index exited");
        release.set_value();
        AwaitWithPump(pool, waiting, "failed parallel batch did not settle");
        ExpectFailure(*scheduler, "parallel iteration 0");
        for (const auto& count : seen) Require(count == 1, "parallel failure suppressed an independent index");
        pool.PumpMainThread(4);
        observer->RequestCancel();
        observer->WaitAll();
    }

    void ParallelCancellation()
    {
        ThreadManager_Impl pool;
        pool.InitializeThreadCount(nullptr, 2);
        auto scheduler = pool.NewScheduler();
        auto observer = pool.NewScheduler();
        std::promise<void> entered, release;
        auto started = entered.get_future();
        auto gate = release.get_future();
        std::atomic<unsigned> calls = 0;
        auto* observed = observer->NewTask()->MainThread()->WaitOnEvent("LifecycleParallelCanceled")->Functor([] {
            Require(false, "canceled parallel batch emitted a success event");
        });
        observer->Execute({observed}, false);
        auto* parallel = scheduler->NewTaskParallelFor()->JobCount(37)->SignalEvent("LifecycleParallelCanceled")
            ->Functor([&](uint32_t i) {
                Require(i < 37 && calls.fetch_add(1) == 0, "an index started after cancellation");
                entered.set_value();
                Await(gate, "in-flight canceled index was not released");
                Require(scheduler->CancellationRequested(), "in-flight index could not observe cancellation");
            });
        auto* dependent = scheduler->NewTask()->MainThread()->DependsOn(parallel)->Functor([] {
            Require(false, "canceled parallel batch allowed a dependent to run");
        });
        scheduler->Execute({parallel, dependent}, false);
        auto waiting = std::async(std::launch::async, [&] { scheduler->WaitAll(); });
        Await(started, "parallel batch did not begin before cancellation");
        scheduler->RequestCancel();
        pool.PumpMainThread(4);
        Require(waiting.wait_for(30ms) == std::future_status::timeout, "wait returned while a canceled index was still held");
        release.set_value();
        AwaitWithPump(pool, waiting, "canceled parallel batch did not settle");
        scheduler->RethrowIfFailed();
        Require(calls == 1, "canceled parallel batch invoked a queued index");
        pool.PumpMainThread(4);
        observer->RequestCancel();
        observer->WaitAll();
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

        std::atomic<unsigned> nested = 0;
        posted = scheduler.get();
        TaskScheduler_Impl::afterPublish = AwaitCallback;
        auto result = scheduler->TryPost(ExecutionTarget::Worker(), [&] {
            Require(pool.IsCurrentWorker() && ++invoked == 1, "accepted callback lost affinity or ran twice");
            Expect<std::logic_error>([&] { scheduler->WaitAll(); }, "dispatch callback could wait on itself");
            Require(scheduler->TryPost(ExecutionTarget::Worker(), [&] {
                Require(pool.IsCurrentWorker() && ++nested == 1, "reentrant callback lost affinity or ran twice");
            }) == PostResult::Accepted, "reentrant post was rejected");
        });
        TaskScheduler_Impl::afterPublish = nullptr;
        posted = nullptr;
        Require(result == PostResult::Accepted && invoked == 1 && nested == 1,
            "accepted and reentrant callbacks did not finish before the submitter returned");
        scheduler->WaitAll();
        scheduler->RethrowIfFailed();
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

    void CloseAndJoin(bool cancelFirst)
    {
        ThreadManager_Impl pool;
        pool.InitializeThreadCount(nullptr, 2);
        const DWORD owner = GetCurrentThreadId();
        auto scheduler = pool.NewScheduler();
        std::promise<void> entered, release;
        auto started = entered.get_future();
        auto gate = release.get_future();
        std::atomic<unsigned> running = 0;
        auto hold = [&] {
            Require(pool.IsCurrentWorker() && ++running == 1, "held callback lost affinity or ran twice");
            entered.set_value();
            WaitUntil([&] { return scheduler->CancellationRequested(); }, "running task could not observe cancellation");
            Await(gate, "running task was not released");
            throw CallbackError("in-flight failure during close");
        };
        if (cancelFirst)
            Require(scheduler->TryPost(ExecutionTarget::Worker(), hold) == PostResult::Accepted,
                "held worker post was rejected");
        else
        {
            auto* task = scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())->Functor(hold);
            scheduler->Execute({task}, false);
        }
        Await(started, "held work did not start before closing");

        auto unexpected = [] { Require(false, "canceled ordinary work was invoked"); };
        auto* queued = scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName())->Functor(unexpected);
        auto* waiting = scheduler->NewTask()->WaitOnEvent("LifecycleNoSignal")->Functor(unexpected);
        scheduler->Execute({queued, waiting}, false);
        scheduler->NewTask()->Functor(unexpected);
        if (cancelFirst) scheduler->RequestCancel();

        auto payload = std::make_shared<int>(7);
        std::weak_ptr<int> retained = payload;
        std::atomic<unsigned> calls = 0;
        Require(scheduler->TryPost(ExecutionTarget::Worker(), [p = std::move(payload), &calls, &pool] {
            Require(pool.IsCurrentWorker() && ++calls == 1, "queued worker post lost affinity or ran twice");
        }) == PostResult::Accepted, "cancellation rejected a worker post before close");

        unsigned acceptedMain = 1, mainCalls = 0;
        auto mainWork = [&] {
            Require(GetCurrentThreadId() == owner, "external closer executed a main post");
            ++mainCalls;
        };
        Require(scheduler->TryPost(ExecutionTarget::Main(), mainWork) == PostResult::Accepted,
            "cancellation rejected a main post before close");

        std::barrier startClose(2);
        auto closing = std::async(std::launch::async, [&] {
            startClose.arrive_and_wait();
            scheduler->CloseAndWait();
        });
        startClose.arrive_and_wait();
        WaitUntil([&] {
            auto once = std::make_shared<bool>(false);
            std::weak_ptr<bool> remaining = once;
            auto result = scheduler->TryPost(ExecutionTarget::Main(), [once = std::move(once), &mainWork] {
                mainWork();
                Require(!*once, "post racing with close was invoked twice");
                *once = true;
            });
            if (result == PostResult::Closed)
            {
                Require(remaining.expired(), "closed scope retained rejected work");
                return true;
            }
            Require(result == PostResult::Accepted, "post racing with close returned an unexpected result");
            ++acceptedMain;
            std::this_thread::sleep_for(1ms);
            return false;
        }, "close never stopped admission");
        RequireRejectedPost(*scheduler, ExecutionTarget::Worker(), PostResult::Closed);
        Require(!scheduler->TryPostWorker(unexpected), "close admitted a new callback");
        Require(pool.PumpMainThread(1) == 1 && mainCalls == 1, "main post could not progress during close");
        Require(!retained.expired() && calls == 0 && closing.wait_for(30ms) == std::future_status::timeout,
            "close returned before held work exited or dropped an accepted callback");
        release.set_value();
        AwaitWithPump(pool, closing, "close did not finish after releasing the held callback");
        Require(running == 1 && calls == 1 && mainCalls == acceptedMain, "close did not settle all accepted posts exactly once");
        Require(retained.expired(), "close retained a completed callback");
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
        Require(last->TryPost(ExecutionTarget::Main(), [keep = last, &nested] {
            ++nested;
        }) == PostResult::Accepted, "callback holding the final scope reference was rejected");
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
            Stage("partial selection with busy and idle shared workers");
            PartialBusy(pool);
            Stage("task failure, dependencies and events");
            TaskFailure(pool);
            Stage("graph construction failure with in-flight child");
            GraphFailure(pool);
            Stage("parallel dependencies, events and last-index completion");
            for (uint32_t size : {1u, 37u})
            {
                ParallelReadiness(pool, size, false);
                ParallelReadiness(pool, size, true);
            }
            Stage("parallel iteration failure");
            ParallelFailure<4>(pool);
            ParallelFailure<37>(pool);
            Stage("event signal and cancellation ordering");
            SignalAndCancel(pool, "LifecycleSignalFirst", true, false);
            SignalAndCancel(pool, "LifecycleCancelFirst", false, false);
            for (int i = 0; i < 16; ++i)
            {
                char event[40];
                std::snprintf(event, sizeof event, "LifecycleEventRace%d", i);
                SignalAndCancel(pool, event, false, true);
            }
            Stage("dispatch rejection reasons and rollback reentry");
            DispatchRejection(pool);
            Stage("worker post early completion and callback reentry");
            WorkerPost(pool);
            Stage("native scope and serial dispatcher admission");
            WorkerWrappers(pool);
            Stage("self wait and legitimate nested wait");
            SelfWait(pool);
        }
        Stage("parallel cancellation with an in-flight index");
        ParallelCancellation();
        Stage("closing with in-flight and queued work");
        CloseAndJoin(false);
        Stage("posting after cancellation and racing close");
        CloseAndJoin(true);
    }
    catch (const std::exception& failure) { Require(false, failure.what()); }
    catch (...) { Require(false, "unexpected non-standard exception"); }

    complete.set_value();
    watchdog.join();
    std::puts("PASS task lifecycle");
}
