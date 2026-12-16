#include "pch.h"
#include "ThreadManager_Impl.h"
#include <ExecutionScheduler.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <future>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

namespace ex = stdexec;
using namespace thread_management;
using namespace std::chrono_literals;

static_assert(ex::scheduler<ExecutionScheduler>);

namespace
{
    constexpr auto timeout = 3s;
    std::atomic<const char*> stage = "startup";

    void Require(bool ok, const char* failure) noexcept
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

    enum class Terminal { Pending, Value, Error, Stopped };

    struct Completion
    {
        std::atomic<Terminal> terminal = Terminal::Pending;
        std::atomic<unsigned> deliveries = 0;
        int value = 0;
        DWORD thread = 0;
        std::exception_ptr error;
        void* owner = nullptr;
        void (*destroy)(void*) noexcept = nullptr;

        void Finish(Terminal kind, int result = 0, std::exception_ptr failure = {}) noexcept
        {
            Require(deliveries.fetch_add(1) == 0, "receiver was completed more than once");
            value = result;
            thread = GetCurrentThreadId();
            error = std::move(failure);
            if (destroy) destroy(owner);
            terminal.store(kind, std::memory_order_release);
        }
    };

    struct Receiver
    {
        using receiver_concept = ex::receiver_tag;

        Completion* completion;
        ex::inplace_stop_token token{};
        std::shared_ptr<int> capture{};

        auto get_env() const noexcept { return ex::prop{ex::get_stop_token, token}; }
        void set_value() && noexcept { completion->Finish(Terminal::Value); }
        void set_value(int value) && noexcept { completion->Finish(Terminal::Value, value); }
        void set_error(std::exception_ptr error) && noexcept { completion->Finish(Terminal::Error, 0, std::move(error)); }
        void set_stopped() && noexcept { completion->Finish(Terminal::Stopped); }
    };

    template<class Sender>
    void StartAndDestroy(Sender sender, Completion& completion, ex::inplace_stop_token token = {})
    {
        using Operation = ex::connect_result_t<Sender, Receiver>;
        auto payload = std::make_shared<int>(7);
        std::weak_ptr<int> retained = payload;
        std::unique_ptr<Operation> operation(new Operation(ex::connect(std::move(sender),
            Receiver{&completion, token, std::move(payload)})));
        // Destroy the exact operation from its receiver, even if start is still on the stack.
        completion.owner = &operation;
        completion.destroy = [](void* owner) noexcept { static_cast<std::unique_ptr<Operation>*>(owner)->reset(); };
        ex::start(*operation);
        Require(completion.terminal != Terminal::Pending && completion.deliveries == 1,
            "start returned before the forced early completion");
        Require(!operation && retained.expired(), "terminal receiver did not destroy the operation and its capture");
        completion.owner = nullptr;
        completion.destroy = nullptr;
    }

    thread_local unsigned publications = 0;
    thread_local TaskScheduler* earlyScope = nullptr;

    void CountPublication() { ++publications; }
    void AwaitEarlyCompletion() { earlyScope->WaitAll(); }

    bool CurrentThreadNamed(std::wstring_view expected)
    {
        PWSTR name = nullptr;
        Require(SUCCEEDED(GetThreadDescription(GetCurrentThread(), &name)) && name, "worker name unavailable");
        const bool matches = std::wstring_view(name) == expected;
        LocalFree(name);
        return matches;
    }

    void Composition(ThreadManager_Impl& pool)
    {
        pool.AddTaskQueue("ExecutionDedicated", {2});
        pool.AddTaskQueue("ExecutionOther", {2});
        auto scope = pool.NewScheduler();
        const ExecutionScheduler worker{scope, ExecutionTarget::Worker()};
        const ExecutionScheduler named{scope, ExecutionTarget::Named("ExecutionDedicated")};
        const ExecutionScheduler main{scope, ExecutionTarget::Main()};
        Require(worker == ExecutionScheduler{scope, ExecutionTarget::Worker()} &&
            named == ExecutionScheduler{scope, ExecutionTarget::Named("ExecutionDedicated")} &&
            worker != ExecutionScheduler{pool.NewScheduler(), ExecutionTarget::Worker()} &&
            worker != main && named != worker && named != ExecutionScheduler{scope, ExecutionTarget::Named("ExecutionOther")},
            "scheduler equality did not preserve scope and queue identity");
        const auto owner = GetCurrentThreadId();
        const auto work = [](int i) noexcept { return i * i + 11; };
        std::atomic<unsigned> mask = 0;
        std::promise<void> namedRan;
        auto ready = namedRan.get_future();
        auto branch = [&](int i, unsigned bit) noexcept {
            Require(pool.IsCurrentWorker() && GetCurrentThreadId() != owner, "when_all branch ran outside engine workers");
            Require((mask.fetch_or(bit) & bit) == 0, "when_all branch ran twice");
            return work(i);
        };
        Completion result;
        publications = 0;
        TaskScheduler_Impl::afterPublish = CountPublication;
        Require(ex::get_completion_scheduler<ex::set_value_t>(ex::get_env(ex::schedule(worker))) == worker,
            "schedule sender advertised a different completion scheduler");
        auto pipeline = ex::when_all(
            ex::schedule(worker) | ex::then([&]() noexcept { return branch(3, 1); }),
            ex::schedule(worker) | ex::then([&]() noexcept { return branch(5, 2); }))
            | ex::then([&](int a, int b) noexcept {
                Require(pool.IsCurrentWorker() && mask == 3, "when_all joined early or outside the worker queue");
                return a + b;
            })
            | ex::continues_on(named)
            | ex::then([&](int sum) noexcept {
                Require(pool.IsCurrentWorker() && CurrentThreadNamed(L"General Thread 2"),
                    "named continuation violated registered queue membership");
                namedRan.set_value();
                return sum * 2;
            })
            | ex::continues_on(main)
            | ex::then([&](int value) noexcept {
                Require(GetCurrentThreadId() == owner && !pool.IsCurrentWorker(), "main continuation ran off the owner");
                return value + 1;
            });
        auto operation = ex::connect(std::move(pipeline), Receiver{&result});
        TaskScheduler_Impl::afterPublish = nullptr;
        Require(publications == 0, "schedule or connect published work before start");
        scope->WaitAll();
        Require(mask == 0 && result.deliveries == 0, "connected pipeline executed before start");

        ex::start(operation);
        Require(ready.wait_for(timeout) == std::future_status::ready, "worker or named stage needed the main pump");
        ready.get();
        Require(result.deliveries == 0, "main continuation executed before the owner pumped");
        WaitUntil([&] {
            pool.PumpMainThread(1);
            return result.terminal != Terminal::Pending;
        }, "main continuation did not complete during pumping");
        scope->WaitAll();
        scope->RethrowIfFailed();
        Require(result.terminal == Terminal::Value && result.deliveries == 1 && result.thread == owner &&
            result.value == (work(3) + work(5)) * 2 + 1, "pipeline completion differed from direct computation");
    }

    auto UnexpectedWork() noexcept
    {
        return ex::then([]() noexcept { Require(false, "a stopped or failed schedule ran business work"); });
    }

    void ImmediateStop(ThreadManager_Impl& pool)
    {
        auto scope = pool.NewScheduler();
        const ExecutionScheduler main{scope, ExecutionTarget::Main()};
        ex::inplace_stop_source source;
        source.request_stop();
        Completion prestopped;
        publications = 0;
        TaskScheduler_Impl::afterPublish = CountPublication;
        StartAndDestroy(ex::schedule(main) | UnexpectedWork(), prestopped, source.get_token());
        TaskScheduler_Impl::afterPublish = nullptr;
        Require(prestopped.terminal == Terminal::Stopped && publications == 0 && pool.PumpMainThread(1) == 0,
            "pre-stopped schedule published work or reported the wrong terminal state");

        scope->CloseAndWait();
        Completion closed;
        StartAndDestroy(ex::schedule(main) | UnexpectedWork(), closed);
        Require(closed.terminal == Terminal::Stopped, "closed scope did not report stopped");
        scope->RethrowIfFailed();
    }

    enum class StopCause { Receiver, Scope, Close };

    void QueuedStop(ThreadManager_Impl& pool, StopCause cause)
    {
        auto scope = pool.NewScheduler();
        ex::inplace_stop_source source;
        Completion result;
        std::weak_ptr<int> retained;
        {
            auto payload = std::make_shared<int>(7);
            retained = payload;
            const ExecutionScheduler main{scope, ExecutionTarget::Main()};
            auto operation = ex::connect(ex::schedule(main) | UnexpectedWork(),
                Receiver{&result, source.get_token(), std::move(payload)});
            ex::start(operation);
            Require(result.deliveries == 0 && !retained.expired(), "schedule completed before its queued callback was eligible");

            std::future<void> closing;
            if (cause == StopCause::Close)
            {
                closing = std::async(std::launch::async, [&] { scope->CloseAndWait(); });
                WaitUntil([&] { return scope->CancellationRequested(); }, "external close did not request cancellation");
                Require(closing.wait_for(30ms) == std::future_status::timeout,
                    "external close did not wait for the accepted main callback");
            }
            if (cause == StopCause::Scope) scope->RequestCancel();
            else source.request_stop();

            Require(pool.PumpMainThread(4) == 1, "queued main callback was not retired by the owner pump");
            scope->WaitAll();
            if (closing.valid())
            {
                Require(closing.wait_for(timeout) == std::future_status::ready, "external close did not settle after pumping");
                closing.get();
            }
            Require(result.terminal == Terminal::Stopped && result.deliveries == 1,
                "queued schedule did not complete with exactly one stopped signal");
        }
        Require(retained.expired(), "settled operation retained its receiver capture");
        scope->RethrowIfFailed();
    }

    void ExpectDispatchError(TaskScheduler& scope, Completion& result, PostResult expected)
    {
        Require(result.terminal == Terminal::Error && result.error, "dispatch rejection did not deliver an exception");
        try { std::rethrow_exception(result.error); }
        catch (const DispatchError& failure)
        {
            Require(failure.result == expected, "dispatch error lost the specific rejection reason");
            scope.WaitAll();
            scope.RethrowIfFailed();
            return;
        }
        catch (...) { Require(false, "dispatch rejection delivered the wrong exception type"); }
    }

    void DispatchErrors(ThreadManager_Impl& pool)
    {
        auto scope = pool.NewScheduler();
        const ExecutionScheduler unknown{scope, ExecutionTarget::Named("ExecutionUnknown")};
        Completion invalid;
        StartAndDestroy(ex::schedule(unknown) | UnexpectedWork(), invalid);
        ExpectDispatchError(*scope, invalid, PostResult::InvalidTarget);

        const ExecutionScheduler worker{scope, ExecutionTarget::Worker()};
        Completion failed;
        TaskScheduler_Impl::rejectBeforePublish = true;
        StartAndDestroy(ex::schedule(worker) | UnexpectedWork(), failed);
        TaskScheduler_Impl::rejectBeforePublish = false;
        ExpectDispatchError(*scope, failed, PostResult::PublishFailed);
    }

    void NoWorkers()
    {
        ThreadManager_Impl pool;
        pool.InitializeThreadCount(nullptr, 1);
        auto scope = pool.NewScheduler();
        Completion result;
        StartAndDestroy(ex::schedule(ExecutionScheduler{scope, ExecutionTarget::Worker()}) | UnexpectedWork(), result);
        ExpectDispatchError(*scope, result, PostResult::NoWorkers);
    }

    struct BusinessError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    void EarlyCompletion(ThreadManager_Impl& pool)
    {
        const auto owner = GetCurrentThreadId();
        auto scope = pool.NewScheduler();
        const ExecutionScheduler worker{scope, ExecutionTarget::Worker()};
        earlyScope = scope.get();
        TaskScheduler_Impl::afterPublish = AwaitEarlyCompletion;
        Completion value;
        StartAndDestroy(ex::schedule(worker) | ex::then([&]() noexcept {
            Require(pool.IsCurrentWorker() && GetCurrentThreadId() != owner, "early value ran off the target queue");
            return 42;
        }), value);
        Completion error;
        StartAndDestroy(ex::schedule(worker) | ex::then([&]() -> int {
            Require(pool.IsCurrentWorker() && GetCurrentThreadId() != owner, "throwing then ran off the target queue");
            throw BusinessError("controlled then exception");
        }), error);
        TaskScheduler_Impl::afterPublish = nullptr;
        earlyScope = nullptr;
        Require(value.terminal == Terminal::Value && value.value == 42, "early value did not survive self-destruction");
        Require(error.terminal == Terminal::Error && error.error, "then exception did not reach the receiver");
        scope->WaitAll();
        scope->RethrowIfFailed();
        try { std::rethrow_exception(error.error); }
        catch (const BusinessError& failure)
        {
            Require(std::string_view(failure.what()) == "controlled then exception", "then exception lost its payload");
            return;
        }
        catch (...) { Require(false, "then exception type changed"); }
    }
}

int main()
{
    std::promise<void> finished;
    auto done = finished.get_future();
    std::thread watchdog([&] {
        Require(done.wait_for(30s) == std::future_status::ready, "execution scheduler tests timed out");
    });
    try
    {
        Stage("worker scheduler without background capacity");
        NoWorkers();
        {
            ThreadManager_Impl pool;
            pool.InitializeThreadCount(nullptr, 3);
            Stage("scheduler identity, lazy connect and queue composition");
            Composition(pool);
            Stage("pre-stopped receiver and close rejection");
            ImmediateStop(pool);
            Stage("receiver stop after queueing");
            QueuedStop(pool, StopCause::Receiver);
            Stage("scope cancellation after queueing");
            QueuedStop(pool, StopCause::Scope);
            Stage("queued receiver stop racing external close");
            QueuedStop(pool, StopCause::Close);
            Stage("invalid target and rejected publication");
            DispatchErrors(pool);
            Stage("early value and then error with operation destruction");
            EarlyCompletion(pool);
        }
    }
    catch (const std::exception& failure) { Require(false, failure.what()); }
    catch (...) { Require(false, "unexpected non-standard exception"); }
    finished.set_value();
    watchdog.join();
    std::puts("PASS execution scheduler");
}
