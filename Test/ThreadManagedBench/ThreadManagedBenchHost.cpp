#include "pch.h"
#include <WorkerDispatcher.h>
#include <limits>

using namespace thread_management;

namespace
{
    struct ScriptDispatchContext
    {
        explicit ScriptDispatchContext(CThreadManager& manager)
            : manager(manager), mainScheduler(manager.NewScheduler()) {}

        CThreadManager& manager;
        int32_t mapFactor = 1;
        castl::shared_ptr<TaskScheduler> mainScheduler;
        std::mutex mutex;
        std::unique_ptr<WorkerDispatcher> dispatcher;
    };
}

extern "C" __declspec(dllexport) void* OpenManagedDispatcher(CThreadManager* manager) noexcept
{
    try { return manager ? new ScriptDispatchContext(*manager) : nullptr; }
    catch (...) { return nullptr; }
}

extern "C" __declspec(dllexport) void CloseManagedDispatcher(void* context)
{
    // The managed caller drains before closing this context and then closes the pool.
    delete static_cast<ScriptDispatchContext*>(context);
}

extern "C" __declspec(dllexport) int32_t ManagedBenchIsCurrentWorker(CThreadManager* manager)
{
    return manager->IsCurrentWorker();
}

// Called on a fresh, idle test dispatcher before the first scene. Only the budget
// query sees this multiplier. Scheduling and pool membership stay unchanged.
extern "C" __declspec(dllexport) int32_t ManagedBenchSetMapFactor(void* context, int32_t factor)
{
    if (!context || (factor != 1 && factor != 2 && factor != 4 && factor != 8)) return 0;
    auto& host = *static_cast<ScriptDispatchContext*>(context);
    if (host.dispatcher || host.manager.BackgroundWorkerCount() > 64) return 0;
    host.mapFactor = factor;
    return 1;
}

extern "C" __declspec(dllexport) int32_t PostManagedTask(
    void* context, uint64_t lane, uint64_t id, void (*run)(uint64_t)) noexcept
{
    try
    {
        auto& host = *static_cast<ScriptDispatchContext*>(context);
        const auto capacity = host.manager.BackgroundWorkerCount();
        if (!run) return static_cast<int32_t>(capacity) * host.mapFactor;
        if (!capacity) return 0;
        std::lock_guard lock(host.mutex);
        if (!host.dispatcher) host.dispatcher = std::make_unique<WorkerDispatcher>(host.manager);
        return host.dispatcher->Post(lane, [run, id] { run(id); }) ? 1 : 0;
    }
    catch (...) { return 0; }
}

extern "C" __declspec(dllexport) int32_t PostManagedMain(
    void* context, uint64_t id, void (*run)(uint64_t)) noexcept
{
    const int32_t failure = run ? 0 : -1;
    try
    {
        auto* host = static_cast<ScriptDispatchContext*>(context);
        if (!host) return failure;
        if (!run)
        {
            if (id > static_cast<uint64_t>((std::numeric_limits<int32_t>::max)())) return failure;
            return static_cast<int32_t>(host->manager.PumpMainThread(static_cast<uint32_t>(id)));
        }
        return host->mainScheduler->TryPost(ExecutionTarget::Main(), [run, id] { run(id); }) ==
            PostResult::Accepted ? 1 : 0;
    }
    catch (...) { return failure; }
}
