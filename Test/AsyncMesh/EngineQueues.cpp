#include "MeshLoading.h"
#include <ThreadManager.h>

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

void EngineQueues::Post(Lane lane, std::function<void()> work)
{
    auto* task = impl->scheduler->NewTask();
    switch (lane)
    {
    case Lane::Workers: task->Thread("async-mesh-workers"); break;
    case Lane::First: task->Thread("async-mesh-first"); break;
    case Lane::Second: task->Thread("async-mesh-second"); break;
    }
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
