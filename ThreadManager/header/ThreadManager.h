#pragma once
#include <CASTL/CAString.h>
#include <CASTL/CAArrayRef.h>
#include <CASTL/CAFunctional.h>
#include <CASTL/CASharedPtr.h>
#include <HashKeys.h>

namespace caprof { struct IRuntime; }

namespace thread_management
{
	class CThreadManager;
	class TaskBase;
	class CTaskGraph;
	class TaskParallelFor;
	class CTask;

	enum class TaskNodeType
	{
		eGraph,
		eNode,
		eNodeParallel,
	};

	class TaskBase
	{
	public:
		virtual TaskNodeType GetType() const = 0;
	};

	// A named queue retains its registered membership, which may include main.
	struct ExecutionTarget
	{
		enum class Kind { Main, Worker, Named };
		Kind kind;
		cacore::NameHash name;

		static ExecutionTarget Main() { return {Kind::Main, {}}; }
		static ExecutionTarget Worker() { return {Kind::Worker, {}}; }
		static ExecutionTarget Named(const cacore::NameHash& name) { return {Kind::Named, name}; }
	};

	enum class PostResult { Accepted, InvalidTarget, NoWorkers, Closed, PublishFailed, EmptyCallback };

	class TaskScheduler
	{
	public:
		virtual ~TaskScheduler() = default;
		virtual CTask* NewTask() = 0;
		virtual TaskParallelFor* NewTaskParallelFor() = 0;
		virtual CTaskGraph* NewTaskGraph() = 0;
		// Wire dependencies before submitting their nodes. Each prepared node runs once.
		virtual void Execute(castl::array_ref<TaskBase*> nodes, bool wait = false) = 0;
		// Submit remaining prepared nodes and join outstanding batches. Registered workers
		// can service their own queues while waiting. Other callers only wait.
		virtual void WaitAll() = 0;
		// On Accepted the callback runs once, possibly before TryPost returns.
		// Otherwise the scheduler neither invokes nor retains it.
		virtual PostResult TryPost(const ExecutionTarget& target, castl::function<void()> work) noexcept = 0;
		bool TryPostWorker(castl::function<void()> work) noexcept
		{
			return TryPost(ExecutionTarget::Worker(), std::move(work)) == PostResult::Accepted;
		}
		// One scheduler is one cancellation/failure scope. Wire raw nodes before
		// publication, and stop editing them before closing. Posted callbacks
		// retain their exactly-once guarantee even during cancellation.
		virtual void RequestCancel() = 0;
		virtual bool CancellationRequested() const noexcept = 0;
		virtual void CloseAndWait() = 0;
		// After joining, rethrow the first exception captured in this scope.
		virtual void RethrowIfFailed() const = 0;
	};

	class CTask : public TaskBase
	{
	public:
		virtual TaskNodeType GetType() const override
		{
			return TaskNodeType::eNode;
		}

		virtual CTask* MainThread() = 0;
		virtual CTask* Thread(cacore::NameHash const& threadKey) = 0;
		virtual CTask* Name(cacore::NameHash name) = 0;
		virtual CTask* DependsOn(CTask* parentTask) = 0;
		virtual CTask* DependsOn(TaskParallelFor* parentTask) = 0;
		virtual CTask* DependsOn(CTaskGraph* parentTask) = 0;
		virtual CTask* WaitOnEvent(cacore::NameHash const& name) = 0;
		virtual CTask* SignalEvent(cacore::NameHash const& name) = 0;

		virtual CTask* Functor(castl::function<void()>&& functor) = 0;
	};

	class TaskParallelFor : public TaskBase
	{
	public:
		virtual TaskNodeType GetType() const override
		{
			return TaskNodeType::eNodeParallel;
		}

		virtual TaskParallelFor* Name(cacore::NameHash name) = 0;
		virtual TaskParallelFor* DependsOn(CTask* parentTask) = 0;
		virtual TaskParallelFor* DependsOn(TaskParallelFor* parentTask) = 0;
		virtual TaskParallelFor* DependsOn(CTaskGraph* parentTask) = 0;
		virtual TaskParallelFor* WaitOnEvent(cacore::NameHash const& name) = 0;
		virtual TaskParallelFor* SignalEvent(cacore::NameHash const& name) = 0;

		virtual TaskParallelFor* Functor(castl::function<void(uint32_t)> functor) = 0;
		virtual TaskParallelFor* JobCount(uint32_t jobCount) = 0;
	};

	class CTaskGraph : public TaskBase
	{
	public:
		virtual TaskNodeType GetType() const override
		{
			return TaskNodeType::eGraph;
		}

		virtual CTaskGraph* Name(cacore::NameHash name) = 0;
		virtual CTaskGraph* DependsOn(CTask* parentTask) = 0;
		virtual CTaskGraph* DependsOn(TaskParallelFor* parentTask) = 0;
		virtual CTaskGraph* DependsOn(CTaskGraph* parentTask) = 0;
		virtual CTaskGraph* WaitOnEvent(cacore::NameHash const& name) = 0;
		virtual CTaskGraph* SignalEvent(cacore::NameHash const& name) = 0;
		virtual CTaskGraph* MainThread() = 0;
		virtual CTaskGraph* Thread(cacore::NameHash const& threadKey) = 0;

		//延迟初始化函数
		virtual CTaskGraph* Func(castl::function<void(TaskScheduler*)> functor) = 0;
	};

	class CThreadManager
	{
	public:
		static cacore::NameHash const& MainThreadName()
		{
			return CANAME("MainThread");
		}
		static cacore::NameHash const& CommonTaskName()
		{
			return CANAME("CommonTask");
		}
		// threadNum includes the initializing main thread.
		virtual void InitializeThreadCount(caprof::IRuntime* profiler, uint32_t threadNum) = 0;
		virtual void AddTaskQueue(cacore::NameHash const& name, castl::array_ref<uint32_t> threadIndices) = 0;
		virtual void LoopFunction(castl::function<void(TaskScheduler*)> functor, cacore::NameHash const& waitingEvent) = 0;
		virtual castl::shared_ptr<TaskScheduler> NewScheduler() = 0;
		virtual void Run() = 0;
		virtual void LogStatus() const = 0;
		static cacore::NameHash const& WorkerQueueName() { return CANAME("EngineWorkers"); }
		virtual uint32_t BackgroundWorkerCount() const = 0;
		virtual bool IsCurrentWorker() const = 0;
		// The initializing thread may claim up to limit tasks from its main-thread queue.
		// Explicit waits inside those tasks retain normal scheduler cooperation.
		virtual uint32_t PumpMainThread(uint32_t limit) = 0;
	};
}
