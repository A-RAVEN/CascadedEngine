#include "pch.h"
#include <WorkerDispatcher.h>

using namespace thread_management;

namespace
{
    struct ScriptDispatchContext
    {
        CThreadManager& manager;
        std::mutex mutex;
        std::unique_ptr<WorkerDispatcher> dispatcher;
    };
}

extern "C" __declspec(dllexport) void* OpenManagedDispatcher(CThreadManager* manager) noexcept
{
    try { return new ScriptDispatchContext{*manager}; }
    catch (...) { return nullptr; }
}

extern "C" __declspec(dllexport) void CloseManagedDispatcher(void* context)
{
    delete static_cast<ScriptDispatchContext*>(context);
}

extern "C" __declspec(dllexport) int32_t ManagedBenchIsCurrentWorker(CThreadManager* manager)
{
    return manager->IsCurrentWorker();
}

extern "C" __declspec(dllexport) int32_t PostManagedTask(
    void* context, uint64_t lane, uint64_t id, void (*run)(uint64_t)) noexcept
{
    try
    {
        auto& host = *static_cast<ScriptDispatchContext*>(context);
        const auto capacity = host.manager.BackgroundWorkerCount();
        if (!run) return static_cast<int32_t>(capacity);
        if (!capacity) return 0;
        std::lock_guard lock(host.mutex);
        if (!host.dispatcher) host.dispatcher = std::make_unique<WorkerDispatcher>(host.manager);
        return host.dispatcher->Post(lane, [run, id] { run(id); }) ? 1 : 0;
    }
    catch (...) { return 0; }
}
