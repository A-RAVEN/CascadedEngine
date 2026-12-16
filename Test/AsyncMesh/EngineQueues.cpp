#include "MeshLoading.h"
#include <ThreadManager.h>
#if CA_MESH_STDEXEC
#include <ExecutionScheduler.h>
#endif

namespace async_mesh
{
struct EngineQueues::Impl
{
    castl::shared_ptr<thread_management::TaskScheduler> scheduler;
};

EngineQueues::EngineQueues(thread_management::CThreadManager& manager)
    : impl(std::make_unique<Impl>())
{
    manager.AddTaskQueue("async-mesh-first", {1});
    manager.AddTaskQueue("async-mesh-second", {2});
    manager.AddTaskQueue("async-mesh-workers", {1, 2});
    impl->scheduler = manager.NewScheduler();
}

EngineQueues::~EngineQueues()
{
    Join();
}

static const char* QueueName(Lane lane)
{
    switch (lane)
    {
    case Lane::Workers: return "async-mesh-workers";
    case Lane::First: return "async-mesh-first";
    case Lane::Second: return "async-mesh-second";
    }
    throw std::invalid_argument("Unknown mesh lane");
}

#if CA_MESH_STDEXEC
thread_management::ExecutionScheduler EngineQueues::Scheduler(Lane lane) const
{
    return {impl->scheduler, thread_management::ExecutionTarget::Named(QueueName(lane))};
}
#endif

void EngineQueues::Post(Lane lane, std::function<void()> work)
{
    auto* task = impl->scheduler->NewTask()->Thread(QueueName(lane));
    task->Functor([work = std::move(work)]() mutable {
        // Drop operation captures before the scheduler advertises task completion.
        auto run = std::move(work);
        run();
    });
    impl->scheduler->Execute({task}, false);
}

void EngineQueues::Join()
{
    impl->scheduler->WaitAll();
}
}
