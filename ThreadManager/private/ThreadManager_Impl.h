#pragma once
void* __cdecl operator new[](size_t size, const char* name, int flags, unsigned debugFlags, const char* file, int line);
void* operator new[](size_t size, size_t alignment, size_t alignmentOffset, const char* name, int flags, unsigned debugFlags, const char* file, int line);
#define CASTL_STD_COMPATIBLE
#include <ThreadManager.h>
#include <CASTL/CAUnorderedMap.h>
#include <CASTL/CADeque.h>
#include <CASTL/CAVector.h>
#include <CASTL/CASharedPtr.h>
#include <CASTL/CAArrayRef.h>
#include <CASTL/CASemaphore.h>
#include <CACore/header/ThreadSafePool.h>
#include "TaskNode.h"
#include <CACore/CAModuleManager.h>
#include <Profiler/Profiler.h>
#include <array>
#include <optional>
#include <thread>
#include <exception>

namespace thread_management
{
	class TaskNodeAllocator;
	class GeneralTaskWorker;

	struct ThreadLocalData
	{
		castl::wstring threadName;
		uint32_t threadIndex{};
		uint32_t namedProfileGeneration{};
		ThreadManager_Impl* manager = nullptr;
	};

	enum class TaskProfileKind { Task, Graph, ParallelFor, Count };

	class TaskScheduler_Impl : public TaskScheduler, public TaskBaseObject
	{
	public:
		TaskScheduler_Impl(TaskBaseObject* owner, ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator);
		TaskScheduler_Impl(TaskScheduler_Impl const& other) = delete;
		void Finalize();
		bool IsFinished();
		void NotifyChildNodeFinish(TaskNode* childNode) override;
		virtual void Execute(castl::array_ref<TaskBase*> nodes, bool wait) override;
		virtual CTask* NewTask() override;
		virtual TaskParallelFor* NewTaskParallelFor() override;
		virtual CTaskGraph* NewTaskGraph() override;
		virtual void WaitAll() override;
		PostResult TryPost(const ExecutionTarget& target, castl::function<void()> work) noexcept override;
		void RequestCancel() override;
		bool CancellationRequested() const noexcept override;
		void CloseAndWait() override;
		void RethrowIfFailed() const override;
		void RecordFailure(std::exception_ptr failure);
		void FinishNested(TaskNode& parent);
		void ReleaseOwner();
		bool Includes(const TaskScheduler_Impl* scope) const noexcept;
#ifdef CA_WORKER_TESTS
        inline static thread_local bool rejectBeforePublish = false;
        inline static thread_local void (*afterPublish)() = nullptr;
#endif
		// 通过 TaskBaseObject 继承
		virtual uint64_t GetCurrentFrame() const override;
	private:
		void Submit(castl::array_ref<TaskBase*> nodes, bool submitAll);
		void WaitForCompletion();
		template<class T> T* Prepare(T* task);
		TaskBaseObject* m_Owner;
		// Parent stays alive while it joins its nested scheduler.
		TaskScheduler_Impl* m_Parent = nullptr;
		castl::atomic_bool m_Canceled{false};
		bool m_Closed = false;
		bool m_RetireWhenIdle = false;
		std::exception_ptr m_Failure;
		ThreadManager_Impl* m_OwningManager;
		TaskNodeAllocator* m_Allocator;
		mutable castl::mutex m_Mutex;
		castl::condition_variable m_Completed;
		castl::vector<GeneralTaskWorker*> m_WaitingWorkers;
		castl::atomic<int32_t> m_PendingTaskCount = 0;
		castl::vector<TaskBase*> m_SubTasks;


	};

	class CTask_Impl1 : public TaskNode, public CTask
	{
	public:
		CTask_Impl1(CTask_Impl1 const& other) = default;

		virtual CTask* MainThread() override;
		virtual CTask* Thread(cacore::NameHash const& threadKey) override;
		virtual CTask* Name(cacore::NameHash name) override;
		virtual CTask* DependsOn(CTask* parentTask) override;
		virtual CTask* DependsOn(TaskParallelFor* parentTask) override;
		virtual CTask* DependsOn(CTaskGraph* parentTask) override;
		virtual CTask* WaitOnEvent(cacore::NameHash const& name) override;
		virtual CTask* SignalEvent(cacore::NameHash const& name) override;
		virtual CTask* Functor(castl::function<void()>&& functor) override;
	public:
		CTask_Impl1(ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator);
		// 通过 CTask 继承
		void Initialize() { Initialize_Internal(); }
		void Release();
	private:
		//castl::mutex m_Mutex;
		castl::function<void()> m_Functor;
		// 通过 TaskNode 继承
		virtual void Execute_Internal() override;
	};

	class TaskParallelFor_Impl : public TaskNode, public TaskParallelFor
	{
	public:
		TaskParallelFor_Impl(TaskParallelFor_Impl const& other) = default;
		virtual TaskParallelFor* Name(cacore::NameHash name) override;
		virtual TaskParallelFor* DependsOn(CTask* parentTask) override;
		virtual TaskParallelFor* DependsOn(TaskParallelFor* parentTask) override;
		virtual TaskParallelFor* DependsOn(CTaskGraph* parentTask) override;
		virtual TaskParallelFor* WaitOnEvent(cacore::NameHash const& name) override;
		virtual TaskParallelFor* SignalEvent(cacore::NameHash const& name) override;
		virtual TaskParallelFor* Functor(castl::function<void(uint32_t)> functor) override;
		virtual TaskParallelFor* JobCount(uint32_t jobCount) override;

	public:
		TaskParallelFor_Impl(ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator);

		void Initialize() { Initialize_Internal(); }
		void Release();

		// 通过 TaskNode 继承
		virtual void NotifyChildNodeFinish(TaskNode* childNode) override;
		virtual void Execute_Internal() override;
	private:
		castl::function<void(uint32_t)> m_Functor;
		castl::atomic<uint32_t>m_JobCount{0};
	};

	class TaskGraph_Impl1 : public TaskNode, public CTaskGraph
	{
	public:
		TaskGraph_Impl1(TaskGraph_Impl1 const& other) = default;

		virtual CTaskGraph* Name(cacore::NameHash name) override;
		virtual CTaskGraph* DependsOn(CTask* parentTask) override;
		virtual CTaskGraph* DependsOn(TaskParallelFor* parentTask) override;
		virtual CTaskGraph* DependsOn(CTaskGraph* parentTask) override;
		virtual CTaskGraph* WaitOnEvent(cacore::NameHash const& name) override;
		virtual CTaskGraph* SignalEvent(cacore::NameHash const& name) override;
		virtual CTaskGraph* Func(castl::function<void(TaskScheduler*)> functor) override;
		virtual CTaskGraph* MainThread() override;
		virtual CTaskGraph* Thread(cacore::NameHash const& threadKey) override;
	public:
		TaskGraph_Impl1(ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator);
		void Initialize() { Initialize_Internal(); }
		void Release();
	protected:
		// 通过 TaskNode 继承
		virtual void NotifyChildNodeFinish(TaskNode* childNode) override;
		virtual void Execute_Internal() override;
	private:
		castl::function<void(TaskScheduler* scheduler)> m_ScheduleFunctor = nullptr;
	};

	class TaskNodeAllocator
	{
	public:
		TaskNodeAllocator(ThreadManager_Impl* owningManager);
		CTask_Impl1* NewTask(TaskBaseObject* owner);
		TaskParallelFor_Impl* NewTaskParallelFor(TaskBaseObject* owner);
		TaskGraph_Impl1* NewTaskGraph(TaskBaseObject* owner);
		void Release(TaskBase* node);
		void LogStatus() const;
	private:
		castl::atomic<uint32_t> m_Counter = 0;
		threadsafe_utils::TThreadSafePointerPool<CTask_Impl1> m_TaskPool;
		threadsafe_utils::TThreadSafePointerPool<TaskParallelFor_Impl> m_TaskParallelForPool;
		threadsafe_utils::TThreadSafePointerPool<TaskGraph_Impl1> m_TaskGraphPool;
		ThreadManager_Impl* m_OwningManager;
	};

	class SharedTaskQueue
	{
	public:
		SharedTaskQueue(ThreadManager_Impl* owningManager, castl::array_ref<uint32_t> worker);
		SharedTaskQueue(SharedTaskQueue const& other) = delete;
		SharedTaskQueue& operator= (SharedTaskQueue const& other) = delete;
		bool TryDeque(TaskNode*& outNode);
		void EnqueueTaskNodes(castl::array_ref<TaskNode*> const& nodeDeque);
	private:
		castl::shared_mutex m_QueueMutex;
		castl::deque<TaskNode*> m_Queue;
		castl::vector<size_t> m_WorkerIDs;
		ThreadManager_Impl* m_OwningManager = nullptr;
	};

	class GeneralTaskWorker
	{
	public:
		GeneralTaskWorker();
		GeneralTaskWorker(ThreadManager_Impl* owningManager);
		GeneralTaskWorker(GeneralTaskWorker&& other) noexcept;
		GeneralTaskWorker(GeneralTaskWorker const& other) = delete;
		GeneralTaskWorker& operator= (GeneralTaskWorker const& other) = delete;
		void Notify() noexcept;
		void Stop();
		void Reset();
		void SetThreadLocalData(ThreadLocalData const& threadLocalData);
		void WorkLoopWithThreadLocalData(ThreadLocalData const& threadLocalData);
		void WorkLoop();
		void InlineWorkLoop(TaskScheduler_Impl* taskScheduler);
		void ReserveQueueSlot();
		void AddQueue(SharedTaskQueue& queue);
	private:
		castl::mutex m_WorkerMutex;
		castl::condition_variable m_WorkerConditionalVariable;
		size_t m_NextQueue = 0;
		bool m_Stop = false;
		castl::vector<SharedTaskQueue*> m_Queues;
		ThreadManager_Impl* m_OwningManager = nullptr;
	};

	class DedicateThreadMap
	{
	public:
		std::optional<size_t> FindQueue(cacore::NameHash const& name) const
		{
			castl::lock_guard lock(m_Mutex);
			auto found = m_DedicateThreadMapping.find(name);
			if (found == m_DedicateThreadMapping.end())
				return std::nullopt;
			return found->second;
		}
		void RegisterQueue(cacore::NameHash const& name, size_t index)
		{
			castl::lock_guard lock(m_Mutex);
			m_DedicateThreadMapping.emplace(name, index);
		}
	private:
		mutable castl::mutex m_Mutex;
		castl::unordered_map<cacore::NameHash, size_t> m_DedicateThreadMapping;
	};

	class TaskNodeEventManager
	{
		struct TaskWaitList
		{
			castl::vector<TaskNode*> waiting;
			uint64_t signaledFrame = 0;
			bool hasSignal = false;
		};
		castl::mutex m_Mutex;
		castl::unordered_map<cacore::NameHash, TaskWaitList> m_Events;
	public:
		void SignalEvent(ThreadManager_Impl& threadManager, cacore::NameHash const& eventKey, uint64_t signalFrame);
		bool WaitEventDone(TaskNode* node);
		void CancelWaits(ThreadManager_Impl& manager);
	};


	class ThreadManager_Impl : public TaskBaseObject, public CThreadManager
	{
	public:
		void Init(cacore::IModuleManager* pManager);
		virtual void InitializeThreadCount(caprof::IRuntime* profiler, uint32_t threadNum) override;
#if CA_PROFILE_ENABLED
		caprof::MarkerId ProfileTaskMarker(caprof::IRuntime& profiler, const cacore::NameHash& name,
			TaskProfileKind kind, const caprof::Marker& source);
#endif
		uint32_t BackgroundWorkerCount() const override { return static_cast<uint32_t>(m_WorkerThreads.size()); }
		bool IsCurrentWorker() const override;
		void AddTaskQueue(cacore::NameHash const& name, castl::array_ref<uint32_t> threadIDs) override;
		bool HasQueue(cacore::NameHash const& name) const;
		CTask_Impl1* NewTask();
		TaskParallelFor_Impl* NewTaskParallelFor();
		TaskGraph_Impl1* NewTaskGraph();
		virtual void LogStatus() const override;
		virtual uint64_t GetCurrentFrame() const override { return m_Frames; }
		virtual void LoopFunction(castl::function<void(TaskScheduler*)> functor, cacore::NameHash const& waitingEvent) override;
		virtual castl::shared_ptr<TaskScheduler> NewScheduler() override;
		virtual void Run() override;
		uint32_t PumpMainThread(uint32_t limit) override;
		void Stop();
		void WakeAll();
		bool IsRunning() noexcept;
		constexpr GeneralTaskWorker& GetTaskWorker(size_t workerID) { return m_TaskWorkers[workerID]; }
	public:
		ThreadManager_Impl();
		~ThreadManager_Impl();

		void SignalEvent(cacore::NameHash const& eventName, uint64_t signalFrame);

		void EnqueueSetupTask();
		void EnqueueTaskNode(TaskNode* node);
		void EnqueueReadyNode(TaskNode* node);
		void CancelWaits() { m_EventManager.CancelWaits(*this); }

		virtual void NotifyChildNodeFinish(TaskNode* childNode) override;

		constexpr castl::shared_mutex& GetMutex() { return m_Mutex; }
	private:
		void ResetMainThread();
		void StopMainThread();
		void ProcessingWorksMainThread();
	private:
		//
		castl::function<void(TaskScheduler*)> m_PrepareFunctor = nullptr;
		cacore::NameHash m_SetupEventName;

		castl::vector<std::thread> m_WorkerThreads;
		caprof::IRuntime* m_Profiler = nullptr;
#if CA_PROFILE_ENABLED
		castl::mutex m_ProfileMarkerMutex;
		using ProfileMarkerCache = castl::unordered_map<cacore::NameHash, std::optional<caprof::MarkerId>>;
		std::array<ProfileMarkerCache, static_cast<size_t>(TaskProfileKind::Count)> m_ProfileMarkers;
		uint32_t m_ProfileGeneration = 0;
		size_t m_ProfileMarkerCount = 0;
#endif
		mutable castl::shared_mutex m_Mutex;
		castl::atomic<uint64_t> m_Frames = 0u;
		castl::atomic_bool m_Running = true;

		TaskNodeAllocator m_TaskNodeAllocator;
		DedicateThreadMap m_DedicateThreadMap;
		TaskNodeEventManager m_EventManager;

		castl::vector<GeneralTaskWorker> m_TaskWorkers;
		castl::deque<SharedTaskQueue> m_SharedTaskQueues; // worker queue references remain stable
		std::thread::id m_MainThread;
		SharedTaskQueue* m_MainQueue = nullptr;

		castl::atomic<bool> m_WaitingIdle = false;
		castl::atomic<uint32_t> m_PendingTaskCount = 0;

	};
}
