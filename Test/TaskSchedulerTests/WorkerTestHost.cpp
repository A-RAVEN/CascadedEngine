#include "pch.h"
#include "ThreadManager_Impl.h"
#include <NativeWorkerScope.h>
#include <future>

using namespace thread_management;
#define TEST_API extern "C" __declspec(dllexport)
TEST_API CThreadManager* OpenPool(unsigned workers)
{
    auto* pool = new ThreadManager_Impl;
    pool->InitializeThreadCount(nullptr, workers + 1);
    return pool;
}

TEST_API void ClosePool(CThreadManager* pool) { delete static_cast<ThreadManager_Impl*>(pool); }
TEST_API const CaWorkerApi* Workers() { return NativeWorkerScope::Api(); }
TEST_API void* OpenScope(CThreadManager* pool) { return NativeWorkerScope::Create(pool); }
TEST_API void CloseScope(void* scope) { NativeWorkerScope::Destroy(scope); }

// Pause an actual Step at its first successful submission for retirement tests.
static std::atomic<bool> paused;
TEST_API void PauseStep()
{
    TaskScheduler_Impl::afterPublish = [] {
        TaskScheduler_Impl::afterPublish = nullptr;
        paused = true;
        paused.wait(true);
    };
}
TEST_API int StepPaused() { return paused.load(); }
TEST_API void ResumeStep()
{
    paused = false;
    paused.notify_all();
}

static std::atomic<int> calls;
static void Count(void*) { ++calls; }

TEST_API int CheckWorkers(CThreadManager* pool)
{
    using namespace std::chrono_literals;
    auto* api = Workers();
    NativeWorkerScope first(*pool), second(*pool);
    if (api->is_current_worker(&first) || !api->capacity(&first)) return 1;
    if (std::async(std::launch::async, [&] { return api->is_current_worker(&first); }).get()) return 2;
    {
        ThreadManager_Impl other;
        other.InitializeThreadCount(nullptr, 2);
        NativeWorkerScope foreign(other);
        struct Check { NativeWorkerScope *own, *other; bool ok; } check{&first, &foreign};
        if (!first.Post([](void* arg) {
            auto& c = *static_cast<Check*>(arg);
            c.ok = Workers()->is_current_worker(c.own) && !Workers()->is_current_worker(c.other);
        }, &check)) return 3;
        first.CloseAndJoin();
        if (!check.ok) return 4;
    }
    auto scheduler = pool->NewScheduler();
    auto payload = std::make_shared<int>(1);
    std::weak_ptr<int> weak = payload;
    TaskScheduler_Impl::rejectBeforePublish = true;
    bool accepted = scheduler->TryPostWorker([payload] { ++calls; });
    TaskScheduler_Impl::rejectBeforePublish = false;
    payload.reset();
    if (accepted || !weak.expired()) return 5;
    TaskScheduler_Impl::afterPublish = [] { while (calls == 0) std::this_thread::yield(); };
    accepted = scheduler->TryPostWorker([] { ++calls; });
    TaskScheduler_Impl::afterPublish = nullptr;
    scheduler->WaitAll();
    if (!accepted || calls != 1) return 6;

    std::promise<void> release;
    auto gate = release.get_future();
    if (!second.Post([](void* data) { static_cast<std::future<void>*>(data)->wait(); }, &gate)) return 7;
    NativeWorkerScope closing(*pool);
    std::atomic<int> submitted{0};
    std::thread producer([&] {
        while (closing.Post(Count, nullptr)) ++submitted;
    });
    while (!submitted) std::this_thread::yield();
    closing.CloseAndJoin();
    producer.join();
    bool ok = calls == 1 + submitted && second.Post(Count, nullptr);
    release.set_value();
    second.CloseAndJoin();
    return ok && calls == 2 + submitted ? 0 : 8;
}
