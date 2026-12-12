#pragma once
#include <NativeWorkers.h>
#include <ThreadManager.h>
#include <mutex>

namespace thread_management
{
class NativeWorkerScope
{
public:
    explicit NativeWorkerScope(CThreadManager& owner)
        : manager(owner), scheduler(owner.NewScheduler()) {}

    static void* Create(CThreadManager* manager) noexcept
    {
        try
        {
            if (manager && manager->BackgroundWorkerCount()) return new NativeWorkerScope(*manager);
        }
        catch (...) {}
        return nullptr;
    }

    static void Destroy(void* scope) noexcept
    {
        delete static_cast<NativeWorkerScope*>(scope);
    }

    static const CaWorkerApi* Api()
    {
        static const CaWorkerApi api{
            1, sizeof(CaWorkerApi),
            [](void* scope) -> uint32_t {
                return static_cast<NativeWorkerScope*>(scope)->manager.BackgroundWorkerCount();
            },
            [](void* scope) -> int32_t {
                return static_cast<NativeWorkerScope*>(scope)->manager.IsCurrentWorker();
            },
            [](void* scope, CaWorkerRun run, void* payload) -> int32_t {
                return static_cast<NativeWorkerScope*>(scope)->Post(run, payload);
            },
            [](void* scope) { static_cast<NativeWorkerScope*>(scope)->CloseAndJoin(); }
        };
        return &api;
    }

    bool Post(CaWorkerRun run, void* payload) noexcept
    {
        if (!run) return false;
        try
        {
            std::lock_guard guard(gate);
            return open && scheduler->TryPostWorker([run, payload] { run(payload); });
        }
        catch (...) { return false; }
    }

    void CloseAndJoin() noexcept
    {
        {
            std::lock_guard guard(gate);
            open = false;
        }
        scheduler->WaitAll();
    }

private:
    CThreadManager& manager;
    castl::shared_ptr<TaskScheduler> scheduler;
    std::mutex gate;
    bool open = true;
};
}
