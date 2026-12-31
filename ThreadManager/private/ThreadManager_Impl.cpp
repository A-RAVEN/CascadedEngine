#include "pch.h"
#include "ThreadManager_Impl.h"
#include <DebugUtils.h>
#include <CASTL/CAChrono.h>
#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <limits>
#include <span>
#include <stdexcept>
#include <unordered_set>
#include <iostream>   // 旧头删掉之后要自己带（本文件用了 castl::cout / std::cerr）

namespace thread_management
{
    //CA_LIBRARY_INSTANCE_LOADING_FUNCTIONS(CThreadManager, ThreadManager_Impl)

    thread_local static ThreadLocalData g_ThreadLocalData;
    constexpr uint32_t MAIN_WORKER_ID = 0;

#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
    namespace task_latency
    {
        struct Sample;
        Sample* Find(const cacore::NameHash& name) noexcept;
        void Submitted(Sample* sample) noexcept;
        void Enqueued(Sample* sample) noexcept;
        void Started(Sample* sample, uint32_t thread) noexcept;
        void CallbackEnded(Sample* sample) noexcept;
        void Ended(Sample* sample) noexcept;
        void WorkerIdle(uint32_t thread, bool idle) noexcept;
        const cacore::NameHash* PostedTaskName() noexcept;
        void AfterPost() noexcept;

        // EnqueueReadyNode is the sole caller of EnqueueTaskNodes. Resolve the
        // sample outside the queue lock and timestamp the insertion inside it.
        static thread_local Sample* publishingSample = nullptr;
    }
#endif

#if CA_PROFILE_ENABLED
    namespace
    {
        caprof::Scope ProfileTask(ThreadManager_Impl& manager, const cacore::NameHash& name,
            TaskProfileKind kind, caprof::Site& fallback, const caprof::Marker& source)
        {
            auto* profiler = caprof::Active();
            if (!profiler || !(profiler->Capabilities() & caprof::Zones))
                return {};
            const auto id = manager.ProfileTaskMarker(*profiler, name, kind, source);
            return {profiler, id ? id : fallback.Resolve(*profiler, [&] { return source; })};
        }

        void ProfileWorkerName()
        {
            auto* profiler = caprof::Get();
            const auto generation = profiler ? profiler->Generation() : 0;
            if (!generation || g_ThreadLocalData.namedProfileGeneration == generation ||
                !(profiler->Capabilities() & caprof::Threads))
                return;
            g_ThreadLocalData.namedProfileGeneration = generation;
            char name[40];
            if (g_ThreadLocalData.threadIndex == MAIN_WORKER_ID)
                profiler->ThreadName("Main Thread");
            else
            {
                std::snprintf(name, sizeof(name), "General Thread %u", g_ThreadLocalData.threadIndex);
                profiler->ThreadName(name);
            }
        }
    }

    caprof::MarkerId ThreadManager_Impl::ProfileTaskMarker(caprof::IRuntime& profiler, const cacore::NameHash& name,
        TaskProfileKind kind, const caprof::Marker& source)
    {
        constexpr size_t maxNamedTaskBytes = 128;
        constexpr size_t maxNamedTaskMarkers = 128;
        const auto text = name.Get();
        if (text.empty() || text.size() > maxNamedTaskBytes || text == castl::string_view{"None"})
            return 0;

        auto& markers = m_ProfileMarkers[static_cast<size_t>(kind)];
        uint32_t generation;
        {
            castl::lock_guard lock(m_ProfileMarkerMutex);
            generation = profiler.Generation();
            if (!generation)
                return 0;
            if (generation != m_ProfileGeneration)
            {
                for (auto& cache : m_ProfileMarkers)
                    cache.clear();
                m_ProfileMarkerCount = 0;
                m_ProfileGeneration = generation;
            }
            if (auto found = markers.find(name); found != markers.end())
            {
                if (found->second.has_value())
                    return *found->second;
            }
            else
            {
                if (m_ProfileMarkerCount == maxNamedTaskMarkers)
                    return 0;
                markers.emplace(name, std::nullopt);
                ++m_ProfileMarkerCount;
            }
        }

        auto description = source;
        description.name = name.c_str();
        const auto id = profiler.RegisterMarker(description);
        if (id && uint32_t(id >> 32) != generation)
            return 0;
        castl::lock_guard lock(m_ProfileMarkerMutex);
        if (m_ProfileGeneration == generation)
        {
            auto& cached = markers.find(name)->second;
            if (id || !cached.has_value())
                cached = id;
        }
        return id;
    }

#define CA_PROFILE_SCHEDULED_TASK(kind, title) \
    static caprof::Site fallback; \
    const auto profileScope = ProfileTask(*m_OwningManager, m_Name, TaskProfileKind::kind, fallback, \
        {title, "Scheduler", __FUNCTION__, __FILE__, __LINE__})
#else
#define CA_PROFILE_SCHEDULED_TASK(kind, title) ((void)0)
#endif

    CTaskGraph* TaskGraph_Impl1::Name(cacore::NameHash name)
    {
        Name_Internal(name);
        return this;
    }

    CTaskGraph* TaskGraph_Impl1::DependsOn(CTask* parentTask)
    {
        CTask_Impl1* task = static_cast<CTask_Impl1*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }

    CTaskGraph* TaskGraph_Impl1::DependsOn(TaskParallelFor* parentTask)
    {
        TaskParallelFor_Impl* task = static_cast<TaskParallelFor_Impl*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }

    CTaskGraph* TaskGraph_Impl1::DependsOn(CTaskGraph* parentTask)
    {
        TaskGraph_Impl1* task = static_cast<TaskGraph_Impl1*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }

    CTaskGraph* TaskGraph_Impl1::WaitOnEvent(cacore::NameHash const& name)
    {
        WaitEvent_Internal(name);
        return this;
    }

    CTaskGraph* TaskGraph_Impl1::SignalEvent(cacore::NameHash const& name)
    {
        SignalEvent_Internal(name);
        return this;
    }

    //CTaskGraph* TaskGraph_Impl1::SetupFunctor(castl::function<void(CTaskGraph* thisGraph)> functor)
    //{
    //    m_Functor = functor;
    //    return this;
    //}

    CTaskGraph* TaskGraph_Impl1::Func(castl::function<void(TaskScheduler*)> functor)
    {
        m_ScheduleFunctor = functor;
        return this;
    }

    CTaskGraph* TaskGraph_Impl1::MainThread()
    {
        m_ThreadKey = CThreadManager::MainThreadName();
        //m_RunOnMainThread = true;
        return this;
    }

    CTaskGraph* TaskGraph_Impl1::Thread(cacore::NameHash const& threadKey)
    {
        SetThreadKey_Internal(threadKey);
        return this;
    }

    TaskGraph_Impl1::TaskGraph_Impl1(ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator) :
        TaskNode(owningManager, allocator)
    {
    }

    void TaskGraph_Impl1::Release()
    {
        m_ScheduleFunctor = nullptr;
        Release_Internal();
    }

    void TaskGraph_Impl1::NotifyChildNodeFinish(TaskNode* childNode)
    {
    }
    void TaskGraph_Impl1::Execute_Internal()
    {
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
        auto* sample = task_latency::Find(m_Name);
        task_latency::Started(sample, g_ThreadLocalData.threadIndex);
#endif
        {
            CA_PROFILE_SCHEDULED_TASK(Graph, "Task graph");
            if (m_ScheduleFunctor != nullptr)
            {
                TaskScheduler_Impl taskScheduler(this, m_OwningManager, m_Allocator);
                try { m_ScheduleFunctor(&taskScheduler); }
                catch (...)
                {
                    taskScheduler.CloseAndWait();
                    throw;
                }
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
                task_latency::CallbackEnded(sample);
#endif
                taskScheduler.FinishNested(*this);
            }
        }
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
        task_latency::Ended(sample);
#endif
    }

    
    CTask* CTask_Impl1::MainThread()
    {
        m_ThreadKey = CThreadManager::MainThreadName();
        //m_RunOnMainThread = true;
        return this;
    }
    CTask* CTask_Impl1::Thread(cacore::NameHash const& threadKey)
    {
        SetThreadKey_Internal(threadKey);
        return this;
    }
    CTask* CTask_Impl1::Name(cacore::NameHash name)
    {
        Name_Internal(name);
        return this;
    }
    CTask* CTask_Impl1::DependsOn(CTask* parentTask)
    {
        CTask_Impl1* task = static_cast<CTask_Impl1*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }
    CTask* CTask_Impl1::DependsOn(TaskParallelFor* parentTask)
    {
        TaskParallelFor_Impl* task = static_cast<TaskParallelFor_Impl*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }
    CTask* CTask_Impl1::DependsOn(CTaskGraph* parentTask)
    {
        TaskGraph_Impl1* task = static_cast<TaskGraph_Impl1*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }
    CTask* CTask_Impl1::WaitOnEvent(cacore::NameHash const& name)
    {
        WaitEvent_Internal(name);
        return this;
    }
    CTask* CTask_Impl1::SignalEvent(cacore::NameHash const& name)
    {
        SignalEvent_Internal(name);
        return this;
    }

    CTask* CTask_Impl1::Functor(castl::function<void()>&& functor)
    {
        m_Functor = std::move(functor);
        return this;
    }
    CTask_Impl1::CTask_Impl1(ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator) :
        TaskNode(owningManager, allocator)
    {
    }

    void CTask_Impl1::Release()
    {
        m_Functor = nullptr;
        Release_Internal();
    }

    void CTask_Impl1::Execute_Internal()
    {
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
        auto* sample = task_latency::Find(m_Name);
        task_latency::Started(sample, g_ThreadLocalData.threadIndex);
#endif
        //castl::lock_guard<castl::mutex> guard(m_Mutex);
        if (m_Functor != nullptr)
        {
            CA_PROFILE_SCHEDULED_TASK(Task, "Task");
            m_Functor();
        }
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
        task_latency::Ended(sample);
#endif
    }

    ThreadManager_Impl::ThreadManager_Impl() : 
        m_TaskNodeAllocator(this)
    {
    }

    ThreadManager_Impl::~ThreadManager_Impl()
    {
        Stop();
        if (g_ThreadLocalData.manager == this)
            g_ThreadLocalData = {};
    }

    void ThreadManager_Impl::EnqueueSetupTask()
    {
        if (m_WaitingIdle)
            return;
        if (m_PrepareFunctor == nullptr)
        {
            m_WaitingIdle = true;
            return;
        }
        TaskGraph_Impl1* setupTaskGraph = NewTaskGraph();
        setupTaskGraph->Name("Setup");
        setupTaskGraph->SignalEvent(m_SetupEventName);
        setupTaskGraph->Func(m_PrepareFunctor);
        ++m_Frames;
        EnqueueTaskNode(setupTaskGraph);
    }

    bool ThreadManager_Impl::IsCurrentWorker() const
    {
        return g_ThreadLocalData.manager == this && g_ThreadLocalData.threadIndex != MAIN_WORKER_ID;
    }

    void ThreadManager_Impl::Init(cacore::IModuleManager* pManager)
    {
        constexpr uint32_t defaultWorkers = 4;
        char configured[16];
        SetLastError(ERROR_SUCCESS);
        const auto length = GetEnvironmentVariableA("CASCADED_WORKERS", configured, sizeof(configured));
        uint32_t backgroundWorkers = defaultWorkers;
        if (length != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND)
        {
            if (length == 0 || length >= sizeof(configured))
                throw std::invalid_argument("CASCADED_WORKERS must be a nonnegative background worker count");
            const auto* end = configured + length;
            const auto [parsed, error] = std::from_chars(configured, end, backgroundWorkers);
            if (error != std::errc{} || parsed != end || backgroundWorkers == (std::numeric_limits<uint32_t>::max)())
                throw std::invalid_argument("CASCADED_WORKERS must be a nonnegative background worker count");
        }
        InitializeThreadCount(pManager->GetInstance<caprof::IRuntime>(), backgroundWorkers + 1);
    }

    void ThreadManager_Impl::InitializeThreadCount(caprof::IRuntime* profiler, uint32_t threadNum)
    {
        if (threadNum == 0)
            throw std::invalid_argument("Thread count must include the main thread");
        if (!m_TaskWorkers.empty())
            throw std::logic_error("Thread manager is already initialized");

        m_Profiler = profiler;
        if (profiler)
            caprof::Bind(profiler);

        m_TaskWorkers.reserve(threadNum);
        m_WorkerThreads.reserve(threadNum);

        for (uint32_t i = 0; i < threadNum; ++i)
        {
            m_TaskWorkers.emplace_back(this);
        }

		castl::vector <uint32_t> generalThreadIDs;
        generalThreadIDs.resize(threadNum);
		for (uint32_t i = 0; i < threadNum; ++i)
		{
			generalThreadIDs[i] = i;
		}
        AddTaskQueue(CThreadManager::CommonTaskName(), generalThreadIDs);
        AddTaskQueue(CThreadManager::MainThreadName(), { MAIN_WORKER_ID });
        if (threadNum > 1)
        {
            castl::vector<uint32_t> background(generalThreadIDs.begin() + 1, generalThreadIDs.end());
            AddTaskQueue(CThreadManager::WorkerQueueName(), background);
        }

        try
        {
            for (uint32_t threadIndex = 1; threadIndex < threadNum; ++threadIndex)
            {
                ThreadLocalData threadLocalData;
                threadLocalData.threadName = L"General Thread " + castl::to_wstring(threadIndex);
                threadLocalData.threadIndex = threadIndex;
                m_WorkerThreads.emplace_back(&GeneralTaskWorker::WorkLoopWithThreadLocalData,
                    &m_TaskWorkers[threadIndex], threadLocalData);
            }
        }
        catch (...)
        {
            Stop();
            throw;
        }
        ThreadLocalData mainThreadData;
        mainThreadData.threadName = L"Main Thread";
        mainThreadData.threadIndex = MAIN_WORKER_ID;
        m_TaskWorkers[MAIN_WORKER_ID].SetThreadLocalData(mainThreadData);
        m_MainThread = std::this_thread::get_id();
    }
    void ThreadManager_Impl::AddTaskQueue(cacore::NameHash const& name, castl::array_ref<uint32_t> threadIDs)
    {
        if (!name.Valid() || name.Get().empty())
            throw std::invalid_argument("Task queue must have a name");
        if (threadIDs.empty())
            throw std::invalid_argument("Task queue must have an eligible worker");

        castl::unique_lock guard(m_Mutex);
        if (m_DedicateThreadMap.FindQueue(name))
            throw std::invalid_argument(std::string("Task queue name is already registered: ") + name.c_str());
        std::unordered_set<uint32_t> members;
        for (auto id : threadIDs)
        {
            if (id >= m_TaskWorkers.size())
                throw std::invalid_argument("Task queue contains an out-of-range worker index: " + std::to_string(id));
            if (!members.insert(id).second)
                throw std::invalid_argument("Task queue contains a duplicate worker index: " + std::to_string(id));
        }

        // Finish allocations before handing out references to the new queue.
        for (auto id : threadIDs)
            m_TaskWorkers[id].ReserveQueueSlot();
        const auto queueID = m_SharedTaskQueues.size();
        auto& queue = m_SharedTaskQueues.emplace_back(this, threadIDs);
        try
        {
            m_DedicateThreadMap.RegisterQueue(name, queueID);
        }
        catch (...)
        {
            m_SharedTaskQueues.pop_back();
            throw;
        }
        for (auto id : threadIDs)
            m_TaskWorkers[id].AddQueue(queue);
        if (name == CThreadManager::MainThreadName())
            m_MainQueue = &queue;
    }

    bool ThreadManager_Impl::HasQueue(cacore::NameHash const& name) const
    {
        if (!name.Valid())
            return false;
        castl::shared_lock guard(m_Mutex);
        return m_DedicateThreadMap.FindQueue(name).has_value();
    }
    CTask_Impl1* ThreadManager_Impl::NewTask()
    {
        ++m_PendingTaskCount;
        return m_TaskNodeAllocator.NewTask(this);
    }
    TaskParallelFor_Impl* ThreadManager_Impl::NewTaskParallelFor()
    {
        ++m_PendingTaskCount;
        return m_TaskNodeAllocator.NewTaskParallelFor(this);
    }
    TaskGraph_Impl1* ThreadManager_Impl::NewTaskGraph()
    {
        ++m_PendingTaskCount;
        return m_TaskNodeAllocator.NewTaskGraph(this);
    }

    void ThreadManager_Impl::LogStatus() const
    {
        m_TaskNodeAllocator.LogStatus();
    }

    void ThreadManager_Impl::LoopFunction(castl::function<void(TaskScheduler*)> functor, cacore::NameHash const& waitingEvent)
    {
        m_PrepareFunctor = functor;
        m_SetupEventName = waitingEvent;
    }

    castl::shared_ptr<TaskScheduler> ThreadManager_Impl::NewScheduler()
    {
        TaskScheduler_Impl* newScheduler = new TaskScheduler_Impl(this, this, &m_TaskNodeAllocator);
        return castl::shared_ptr<TaskScheduler>(newScheduler, [](TaskScheduler* pScheduler)
            {
                static_cast<TaskScheduler_Impl*>(pScheduler)->ReleaseOwner();
            });
    }

    void ThreadManager_Impl::Run()
    {
        m_WaitingIdle = false;
        ResetMainThread();
        EnqueueSetupTask();
        ProcessingWorksMainThread();
    }

    uint32_t ThreadManager_Impl::PumpMainThread(uint32_t limit)
    {
        if (std::this_thread::get_id() != m_MainThread)
            throw std::logic_error("PumpMainThread requires the initializing thread");
        if (limit == 0)
            return 0;

        struct RestoreThreadData
        {
            std::optional<ThreadLocalData> previous;
            ~RestoreThreadData()
            {
                if (previous)
                    g_ThreadLocalData = std::move(*previous);
            }
        } binding;
        if (g_ThreadLocalData.manager != this)
        {
            binding.previous.emplace(std::move(g_ThreadLocalData));
            g_ThreadLocalData = {};
            g_ThreadLocalData.manager = this;
        }

        uint32_t processed = 0;
        TaskNode* node = nullptr;
        while (processed < limit && m_Running && m_MainQueue->TryDeque(node))
        {
#if CA_PROFILE_ENABLED
            ProfileWorkerName();
#endif
            CA_PROFILE_SCOPE("Worker execute");
            node->Run();
            ++processed;
        }
        return processed;
    }

    void ThreadManager_Impl::Stop()
    {
        {
			castl::unique_lock guard(m_Mutex);
			m_Running = false;
        }
        for (auto& worker : m_TaskWorkers)
        {
            worker.Stop();
        }
        for (std::thread& itrThread : m_WorkerThreads)
        {
            if (itrThread.joinable())
                itrThread.join();
        }
        if (m_Profiler && caprof::Get() == m_Profiler)
            caprof::Bind(nullptr);
        m_Profiler = nullptr;
    }

    void ThreadManager_Impl::WakeAll()
    {
        for (auto& workers : m_TaskWorkers)
        {
            workers.Notify();
        }
    }

    bool ThreadManager_Impl::IsRunning() noexcept
    {
        //castl::shared_lock lock_guard(m_Mutex);
        return m_Running;
    }

    void ThreadManager_Impl::EnqueueTaskNode(TaskNode* enqueueNode)
    {
        if (m_EventManager.WaitEventDone(enqueueNode))
            EnqueueReadyNode(enqueueNode);
    }

    void ThreadManager_Impl::EnqueueReadyNode(TaskNode* node)
    {
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
        task_latency::publishingSample = task_latency::Find(node->m_Name);
#endif
        castl::shared_lock guard(m_Mutex);
        const auto queueID = m_DedicateThreadMap.FindQueue(node->m_ThreadKey);
        if (!node->m_ThreadKey.Valid() || !queueID)
            throw std::invalid_argument("Task queue is not registered");
        m_SharedTaskQueues[*queueID].EnqueueTaskNodes({node});
    }

    void ThreadManager_Impl::SignalEvent(cacore::NameHash const& eventName, uint64_t signalFrame)
    {
        if (eventName == m_SetupEventName)
        {
            EnqueueSetupTask();
        }
        m_EventManager.SignalEvent(*this, eventName, signalFrame);
    }
    
    void ThreadManager_Impl::NotifyChildNodeFinish(TaskNode* childNode)
    {
        uint32_t resultCount =  m_PendingTaskCount.fetch_sub(1, castl::memory_order_seq_cst);
        if (resultCount == 1)
        {
            StopMainThread();
        }
    }
    
    void ThreadManager_Impl::ResetMainThread()
    {
        m_TaskWorkers[MAIN_WORKER_ID].Reset();
    }

    void ThreadManager_Impl::StopMainThread()
    {
		m_TaskWorkers[MAIN_WORKER_ID].Stop();
    }

    void ThreadManager_Impl::ProcessingWorksMainThread()
    {
        m_TaskWorkers[0].WorkLoop();
    }

    TaskParallelFor* TaskParallelFor_Impl::Name(cacore::NameHash name)
    {
        Name_Internal(name);
        return this;
    }

    TaskParallelFor* TaskParallelFor_Impl::DependsOn(CTask* parentTask)
    {
        CTask_Impl1* task = static_cast<CTask_Impl1*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }

    TaskParallelFor* TaskParallelFor_Impl::DependsOn(TaskParallelFor* parentTask)
    {
        TaskParallelFor_Impl* task = static_cast<TaskParallelFor_Impl*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }

    TaskParallelFor* TaskParallelFor_Impl::DependsOn(CTaskGraph* parentTask)
    {
        TaskGraph_Impl1* task = static_cast<TaskGraph_Impl1*>(parentTask);
        DependsOn_Internal(task);
        return this;
    }

    TaskParallelFor* TaskParallelFor_Impl::WaitOnEvent(cacore::NameHash const& name)
    {
        WaitEvent_Internal(name);
        return this;
    }

    TaskParallelFor* TaskParallelFor_Impl::SignalEvent(cacore::NameHash const& name)
    {
        SignalEvent_Internal(name);
        return this;
    }

    TaskParallelFor* TaskParallelFor_Impl::Functor(castl::function<void(uint32_t)> functor)
    {
        m_Functor = functor;
        return this;
    }

    TaskParallelFor* TaskParallelFor_Impl::JobCount(uint32_t jobCount)
    {
        m_JobCount.store(jobCount, castl::memory_order_release);
        return this;
    }

    TaskParallelFor_Impl::TaskParallelFor_Impl(ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator) :
        TaskNode(owningManager, allocator)
    {
    }

    void TaskParallelFor_Impl::Release()
    {
        m_JobCount.store(0, castl::memory_order_seq_cst);
        m_Functor = nullptr;
        Release_Internal();
    }

    void TaskParallelFor_Impl::NotifyChildNodeFinish(TaskNode* childNode)
    {

    }

    // Eight chunks per eligible worker leave room to rebalance clustered work.
    // Widen before computing the ceiling and the (possibly truncated) tail.
    static constexpr uint64_t ParallelGrain(uint64_t count, uint64_t capacity)
    {
        const uint64_t limit = capacity * 8;
        return (count + limit - 1) / limit;
    }
    static_assert(ParallelGrain(UINT32_MAX, 2) == 268435456);
    static_assert(ParallelGrain(UINT32_MAX, UINT32_MAX) == 1);

    void TaskParallelFor_Impl::Execute_Internal()
    {
        CA_PROFILE_SCHEDULED_TASK(ParallelFor, "Parallel for");
        const uint64_t count = m_JobCount.load();
        if (!count || !m_Functor) return;

        TaskScheduler_Impl children(this, m_OwningManager, m_Allocator);
        // FinishNested joins all readers before this frame and the prototype retire.
        const auto run = [&](uint64_t begin, uint64_t end) {
            for (auto i = begin; i < end && !Skipped(); ++i)
            {
                try
                {
                    auto item = m_Functor; // Each index owns its mutable captures.
                    item(static_cast<uint32_t>(i));
                }
                catch (...)
                {
                    children.RecordFailure(std::current_exception());
                }
            }
        };
        const uint64_t capacity = uint64_t(m_OwningManager->BackgroundWorkerCount()) + 1;
        if (count <= 32 || capacity == 1)
        {
            run(0, count);
            children.RethrowIfFailed();
            return;
        }

        const uint64_t grain = ParallelGrain(count, capacity);
        std::atomic<uint64_t> cursor{0};
        try
        {
            for (uint64_t lane = 0; lane < (std::min)(capacity, count); ++lane)
                children.NewTask()->Name("Parallel For Task")->Functor([&] {
                    while (!Skipped())
                    {
                        const auto first = cursor.fetch_add(grain, std::memory_order_relaxed);
                        if (first >= count) break;
                        run(first, (std::min)(first + grain, count));
                    }
                });
        }
        catch (...)
        {
            children.CloseAndWait();
            throw;
        }
        children.FinishNested(*this);
    }
    TaskNodeAllocator::TaskNodeAllocator(ThreadManager_Impl* owningManager) :  
        m_OwningManager(owningManager)
        , m_TaskGraphPool()
        , m_TaskPool()
        , m_TaskParallelForPool()
    {
    }
    CTask_Impl1* TaskNodeAllocator::NewTask(TaskBaseObject* owner)
    {
        auto result = m_TaskPool.Alloc(m_OwningManager, this);
        result->SetOwner(owner);
        ++m_Counter;
        castl::atomic_thread_fence(castl::memory_order_release);
        return result;
    }
    TaskParallelFor_Impl* TaskNodeAllocator::NewTaskParallelFor(TaskBaseObject* owner)
    {
        auto result = m_TaskParallelForPool.Alloc(m_OwningManager, this);
        result->SetOwner(owner);
        ++m_Counter;
        //CA_ASSERT(result->m_Owner != nullptr, "NULL Owner");
        return result;
    }
    TaskGraph_Impl1* TaskNodeAllocator::NewTaskGraph(TaskBaseObject* owner)
    {
        auto result = m_TaskGraphPool.Alloc(m_OwningManager, this);
        result->SetOwner(owner);
        ++m_Counter;
        //CA_ASSERT(result->m_Owner != nullptr, "NULL Owner");
        return result;
    }
   
    void TaskNodeAllocator::Release(TaskBase* childNode)
    {
        castl::atomic_thread_fence(castl::memory_order_acq_rel);
        CA_ASSERT(dynamic_cast<TaskNode*>(childNode)->GetState() != TaskNodeState::eInvalid, "Release Invalid Node");
        switch (childNode->GetType())
        {
        case TaskNodeType::eGraph:
        {
            m_TaskGraphPool.Release(static_cast<TaskGraph_Impl1*>(childNode));
            --m_Counter;
            break;
        }
        case TaskNodeType::eNode:
        {
            m_TaskPool.Release(static_cast<CTask_Impl1*>(childNode));
            --m_Counter;
            break;
        }
        case TaskNodeType::eNodeParallel:
        {
            m_TaskParallelForPool.Release(static_cast<TaskParallelFor_Impl*>(childNode));
            --m_Counter;
            break;
        }
        default:
            CA_LOG_ERR("Invalid TaskNode Type");
            break;
        }
    }

    void TaskNodeAllocator::LogStatus() const
    {
        std::cout << "tasks: " << m_TaskGraphPool.GetPoolSize() << ";  " << m_TaskGraphPool.GetEmptySpaceSize() << std::endl;
        std::cout << "parallelTasks: " << m_TaskParallelForPool.GetPoolSize() << ";  " << m_TaskParallelForPool.GetEmptySpaceSize() << std::endl;
        std::cout << "taskGraphs: " << m_TaskGraphPool.GetPoolSize() << ";  " << m_TaskGraphPool.GetEmptySpaceSize() << std::endl;
    }

    void TaskNodeEventManager::SignalEvent(ThreadManager_Impl& threadManager, cacore::NameHash const& eventKey, uint64_t signalFrame)
    {
        castl::vector<TaskNode*> ready;
        {
            castl::lock_guard guard(m_Mutex);
            auto& event = m_Events[eventKey];
            event.hasSignal = true;
            event.signaledFrame = (std::max)(event.signaledFrame, signalFrame);
            std::erase_if(event.waiting, [&](TaskNode* node) {
                if (node->GetCurrentFrame() > event.signaledFrame)
                    return false;
                ready.push_back(node);
                return true;
            });
        }
        for (auto* node : ready)
            threadManager.EnqueueReadyNode(node);
    }

    bool TaskNodeEventManager::WaitEventDone(TaskNode* node)
    {
        if (!node->m_EventName.Valid())
            return true;
        castl::lock_guard guard(m_Mutex);
        if (node->Skipped()) return true;
        auto& event = m_Events[node->m_EventName];
        if (event.hasSignal && event.signaledFrame >= node->GetCurrentFrame())
            return true;
        event.waiting.push_back(node);
        return false;
    }

    void TaskNodeEventManager::CancelWaits(ThreadManager_Impl& manager)
    {
        // Claim a waiter under the same lock as SignalEvent. Never run callbacks
        // or notify workers while holding the event lock.
        castl::vector<TaskNode*> removed;
        {
            castl::lock_guard lock(m_Mutex);
            for (auto& [name, event] : m_Events)
                std::erase_if(event.waiting, [&](TaskNode* node) {
                    if (!node->Skipped()) return false;
                    removed.push_back(node);
                    return true;
                });
        }
        for (auto* node : removed) manager.EnqueueReadyNode(node);
    }

    TaskScheduler_Impl::TaskScheduler_Impl(TaskBaseObject* owner, ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator)
        : m_Owner(owner), m_OwningManager(owningManager), m_Allocator(allocator)
    {
        if (auto* graph = dynamic_cast<TaskNode*>(owner)) m_Parent = graph->m_Scope;
    }

    bool TaskScheduler_Impl::Includes(const TaskScheduler_Impl* scope) const noexcept
    {
        for (auto* s = this; s; s = s->m_Parent)
            if (s == scope) return true;
        return false;
    }

    bool TaskScheduler_Impl::CancellationRequested() const noexcept
    {
        for (auto* s = this; s; s = s->m_Parent)
            if (s->m_Canceled.load()) return true;
        return false;
    }

    void TaskScheduler_Impl::RequestCancel()
    {
        if (!m_Canceled.exchange(true)) m_OwningManager->CancelWaits();
    }

    void TaskScheduler_Impl::CloseAndWait()
    {
        if (TaskNode::WaitingOnSelf(this)) throw std::logic_error("Cannot close the current task scope");
        {
            castl::lock_guard guard(m_Mutex);
            m_Closed = true;
        }
        RequestCancel();
        Finalize();
    }

    void TaskScheduler_Impl::RecordFailure(std::exception_ptr failure)
    {
        castl::lock_guard guard(m_Mutex);
        if (!m_Failure) m_Failure = std::move(failure);
    }

    void TaskScheduler_Impl::RethrowIfFailed() const
    {
        castl::lock_guard guard(m_Mutex);
        if (m_Failure) std::rethrow_exception(m_Failure);
    }

    void TaskScheduler_Impl::FinishNested(TaskNode& parent)
    {
        Finalize();
        if (CancellationRequested()) parent.m_Blocked = true;
        RethrowIfFailed();
    }

    void TaskScheduler_Impl::ReleaseOwner()
    {
        if (TaskNode::WaitingOnSelf(this))
        {
            // A published callback may hold the last shared reference. The
            // active node keeps the count nonzero until after this returns.
            Submit({}, true);
            castl::lock_guard guard(m_Mutex);
            m_RetireWhenIdle = true;
            return;
        }
        Finalize();
        delete this;
    }

    PostResult TaskScheduler_Impl::TryPost(const ExecutionTarget& target, castl::function<void()> work) noexcept
    {
        if (!work) return PostResult::EmptyCallback;
        // Never register this node in m_SubTasks: Finalize cannot retry a rejected post.
        CTask_Impl1* task = nullptr;
        try
        {
            castl::unique_lock lock(m_Mutex);
            if (m_Closed) return PostResult::Closed;
            const cacore::NameHash* queue = nullptr;
            switch (target.kind)
            {
            case ExecutionTarget::Kind::Main:
                queue = &CThreadManager::MainThreadName();
                break;
            case ExecutionTarget::Kind::Worker:
                if (!m_OwningManager->BackgroundWorkerCount()) return PostResult::NoWorkers;
                queue = &CThreadManager::WorkerQueueName();
                break;
            case ExecutionTarget::Kind::Named:
                if (!m_OwningManager->HasQueue(target.name)) return PostResult::InvalidTarget;
                queue = &target.name;
                break;
            default:
                return PostResult::InvalidTarget;
            }
            task = m_Allocator->NewTask(this);
            task->m_MustRun = true;
            task->Thread(*queue)->Functor(std::move(work));
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
            if (const auto* name = task_latency::PostedTaskName())
                task->Name(*name);
#endif
            task->m_Running.store(TaskNodeState::ePending);
            ++m_PendingTaskCount;
            try
            {
#ifdef CA_WORKER_TESTS
                if (rejectBeforePublish) throw std::bad_alloc();
#endif
                // One deque insertion commits the task. Notifications are noexcept.
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
                task_latency::Submitted(task_latency::Find(task->m_Name));
#endif
                m_OwningManager->EnqueueReadyNode(task);
            }
            catch (...)
            {
                --m_PendingTaskCount;
                throw;
            }
        }
        catch (...)
        {
            if (task) task->ReleaseSelf();
            return PostResult::PublishFailed;
        }
#ifdef CA_WORKER_TESTS
        if (afterPublish) afterPublish();
#endif
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
        task_latency::AfterPost();
#endif
        return PostResult::Accepted;
    }

    void TaskScheduler_Impl::Submit(castl::array_ref<TaskBase*> nodes, bool submitAll)
    {
        if (!submitAll && nodes.size() == 0) return;

        // Detach before publishing. Workers may recycle a node immediately after it
        // runs, so the two publication loops must not borrow either input array.
        TaskBase* single = nullptr;
        castl::vector<TaskBase*> detached;
        std::span<TaskBase* const> batch;
        {
            castl::unique_lock guard(m_Mutex);
            if (m_SubTasks.empty()) return;
            if (!submitAll && nodes.size() == 1)
            {
                auto it = std::find(m_SubTasks.begin(), m_SubTasks.end(), nodes.front());
                if (it == m_SubTasks.end()) return;
                single = *it;
                m_SubTasks.erase(it);
                batch = {&single, 1};
            }
            else if (submitAll || (nodes.size() == m_SubTasks.size() &&
                     std::equal(nodes.begin(), nodes.end(), m_SubTasks.begin())))
            {
                detached.swap(m_SubTasks);
                batch = detached;
            }
            else
            {
                // Arbitrary subsets may reorder, repeat or include unrelated nodes.
                std::unordered_set<TaskBase*> remaining(m_SubTasks.begin(), m_SubTasks.end());
                detached.reserve((std::min)(nodes.size(), m_SubTasks.size()));
                for (auto* node : nodes)
                {
                    if (remaining.erase(node))
                        detached.push_back(node);
                }
                std::erase_if(m_SubTasks, [&](TaskBase* node) { return !remaining.contains(node); });
                batch = detached;
            }
            m_PendingTaskCount += static_cast<int32_t>(batch.size());
        }
        for (auto* item : batch)
        {
            auto* node = dynamic_cast<TaskNode*>(item);
            if (m_OwningManager->HasQueue(node->m_ThreadKey)) continue;
            RecordFailure(std::make_exception_ptr(std::invalid_argument(
                std::string("Unregistered task queue: ") +
                (node->m_ThreadKey.Valid() ? node->m_ThreadKey.c_str() : "<invalid>"))));
            // Retire the whole rejected batch through the normal dependency
            // path. These nodes have no user code or success signals to run.
            for (auto* rejected : batch)
            {
                auto* skip = dynamic_cast<TaskNode*>(rejected);
                skip->m_Blocked = true;
                skip->m_ThreadKey = CThreadManager::CommonTaskName();
            }
            break;
        }
        for (auto* item : batch)
        {
            auto* node = dynamic_cast<TaskNode*>(item);
            node->m_Running.store(TaskNodeState::ePending);
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
            task_latency::Submitted(task_latency::Find(node->m_Name));
#endif
            node->SatisfyPrerequisite();
        }
    }

    void TaskScheduler_Impl::Execute(castl::array_ref<TaskBase*> nodes, bool wait)
    {
        Submit(nodes, false);
        if (wait)
            WaitForCompletion();
    }

    void TaskScheduler_Impl::Finalize()
    {
        Submit({}, true);
        WaitForCompletion();
    }

    bool TaskScheduler_Impl::IsFinished()
    {
        return m_PendingTaskCount == 0;
    }

    void TaskScheduler_Impl::WaitForCompletion()
    {
        if (TaskNode::WaitingOnSelf(this)) throw std::logic_error("Cannot wait on the current task scope");
        castl::unique_lock lock(m_Mutex);
        if (IsFinished())
            return;
        if (g_ThreadLocalData.manager != m_OwningManager)
        {
            CA_PROFILE_SCOPE("Task completion wait");
            m_Completed.wait(lock, [this] { return IsFinished(); });
            return;
        }

        auto& worker = m_OwningManager->GetTaskWorker(g_ThreadLocalData.threadIndex);
        m_WaitingWorkers.push_back(&worker);
        lock.unlock();
        worker.InlineWorkLoop(this);
        lock.lock();
        // Helping can enter a second wait on the same worker. Drop only this registration.
        m_WaitingWorkers.erase(std::find(m_WaitingWorkers.begin(), m_WaitingWorkers.end(), &worker));
    }

    void TaskScheduler_Impl::NotifyChildNodeFinish(TaskNode*)
    {
        castl::unique_lock lock(m_Mutex);
        if (--m_PendingTaskCount == 0)
        {
            m_Completed.notify_all();
            for (auto* worker : m_WaitingWorkers)
                worker->Notify();
            if (m_RetireWhenIdle)
            {
                lock.unlock();
                delete this;
            }
        }
    }

    template<class T> T* TaskScheduler_Impl::Prepare(T* task)
    {
        try
        {
            castl::unique_lock guard(m_Mutex);
            if (m_Closed) throw std::logic_error("Task scope is closed");
            m_SubTasks.push_back(task);
            return task;
        }
        catch (...)
        {
            task->ReleaseSelf();
            throw;
        }
    }
    CTask* TaskScheduler_Impl::NewTask()
    {
        return Prepare(m_Allocator->NewTask(this));
    }
    TaskParallelFor* TaskScheduler_Impl::NewTaskParallelFor()
    {
        return Prepare(m_Allocator->NewTaskParallelFor(this));
    }
    CTaskGraph* TaskScheduler_Impl::NewTaskGraph()
    {
        return Prepare(m_Allocator->NewTaskGraph(this));
    }
    void TaskScheduler_Impl::WaitAll()
    {
        Finalize();
    }
    uint64_t TaskScheduler_Impl::GetCurrentFrame() const
    {
        return m_Owner->GetCurrentFrame();
    }
    GeneralTaskWorker::GeneralTaskWorker()
    {
    }
    GeneralTaskWorker::GeneralTaskWorker(ThreadManager_Impl* owningManager) :
        m_OwningManager(owningManager)
    {
    }
    GeneralTaskWorker::GeneralTaskWorker(GeneralTaskWorker&& other) noexcept :
        m_OwningManager(other.m_OwningManager)
		, m_WorkerConditionalVariable()
        , m_Queues(std::move(other.m_Queues))
    {
    }
    void GeneralTaskWorker::Notify() noexcept
    {
        castl::unique_lock<castl::mutex> lock(m_WorkerMutex);
        m_WorkerConditionalVariable.notify_one();
    }
    void GeneralTaskWorker::Stop()
    {
        {
            castl::unique_lock<castl::mutex> lock(m_WorkerMutex);
            m_Stop = true;
        }
        Notify();
    }
    void GeneralTaskWorker::Reset()
	{
		castl::unique_lock<castl::mutex> lock(m_WorkerMutex);
		m_Stop = false;
    }
    void GeneralTaskWorker::SetThreadLocalData(ThreadLocalData const& threadLocalData)
    {
        g_ThreadLocalData = threadLocalData;
        g_ThreadLocalData.manager = m_OwningManager;

        HRESULT r;
        r = SetThreadDescription(
            GetCurrentThread(),
            g_ThreadLocalData.threadName.c_str()
        );
    }
    void GeneralTaskWorker::WorkLoopWithThreadLocalData(ThreadLocalData const& threadLocalData)
    {
		SetThreadLocalData(threadLocalData);
		WorkLoop();
    }
    void GeneralTaskWorker::WorkLoop()
    {
        InlineWorkLoop(nullptr);
    }

    void GeneralTaskWorker::InlineWorkLoop(TaskScheduler_Impl* scheduler)
    {
        for (;;)
        {
#if CA_PROFILE_ENABLED
            ProfileWorkerName();
#endif
            TaskNode* node = nullptr;
            while (!node)
            {
                auto ready = [&] {
                    if (!m_OwningManager->IsRunning() ||
                        (scheduler ? scheduler->IsFinished() : m_Stop))
                        return true;
                    for (size_t i = 0; i < m_Queues.size(); ++i)
                    {
                        auto index = m_NextQueue;
                        m_NextQueue = (index + 1) % m_Queues.size();
                        if (m_Queues[index]->TryDeque(node))
                        {
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
                            task_latency::WorkerIdle(g_ThreadLocalData.threadIndex, false);
#endif
                            return true;
                        }
                    }
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
                    if (!scheduler)
                        task_latency::WorkerIdle(g_ThreadLocalData.threadIndex, true);
#endif
                    return false;
                };
#if CA_PROFILE_ENABLED
                bool const profilingWait = (caprof::Active() != nullptr);
#else
                bool const profilingWait = false;
#endif
                // Unbounded wait when profiler is OFF happens OUTSIDE CA_PROFILE_SCOPE so a concurrent
                // Start("builtin") can never race into an active scope stuck in unbounded CV wait (zero TOCTOU).
                if (!profilingWait)
                {
                    castl::unique_lock lock(m_WorkerMutex);
                    m_WorkerConditionalVariable.wait(lock, ready);
                    break;
                }
                {
                    CA_PROFILE_SCOPE("Worker queue wait");
                    castl::unique_lock lock(m_WorkerMutex);
                    while (!m_WorkerConditionalVariable.wait_for(lock, std::chrono::milliseconds(5), ready))
                    {
#if CA_PROFILE_ENABLED
                        if (caprof::Active() == nullptr)
                            break;
#endif
                    }
                }
                if (node || !m_OwningManager->IsRunning() || (scheduler ? scheduler->IsFinished() : m_Stop))
                    break;
            }
            if (!node)
                return;
#if CA_PROFILE_ENABLED
            ProfileWorkerName();
#endif
            CA_PROFILE_SCOPE("Worker execute");
            node->Run();
        }
    }

    void GeneralTaskWorker::ReserveQueueSlot()
    {
        castl::lock_guard lock(m_WorkerMutex);
        if (m_Queues.size() == m_Queues.capacity())
            m_Queues.reserve(m_Queues.empty() ? 1 : 2 * m_Queues.size());
    }

    void GeneralTaskWorker::AddQueue(SharedTaskQueue& queue)
    {
        castl::lock_guard lock(m_WorkerMutex);
        m_Queues.push_back(&queue);
        m_WorkerConditionalVariable.notify_one();
    }

	SharedTaskQueue::SharedTaskQueue(ThreadManager_Impl* owningManager, castl::array_ref<uint32_t> worker) :
        m_OwningManager(owningManager)
    {
		m_WorkerIDs.resize(worker.size());
		for (size_t i = 0; i < worker.size(); ++i)
		{
			m_WorkerIDs[i] = worker.data()[i];
		}
    }

    bool SharedTaskQueue::TryDeque(TaskNode*& outNode)
    {
        {
            castl::shared_lock lock(m_QueueMutex);
			if (m_Queue.empty())
				return false;
        }
        {
			castl::unique_lock lock(m_QueueMutex);
			if (m_Queue.empty())
				return false;
			outNode = m_Queue.front();
			m_Queue.pop_front();
            return true;
        }
        return false;
    }
    void SharedTaskQueue::EnqueueTaskNodes(castl::array_ref<TaskNode*> const& nodeDeque)
    {
        if (nodeDeque.empty())
            return;

        bool wasEmpty;
        {
            castl::unique_lock lock(m_QueueMutex);
            wasEmpty = m_Queue.empty();
            for (auto* node : nodeDeque)
            {
                m_Queue.push_back(node);
#if CA_TASK_LATENCY
                task_latency::Enqueued(task_latency::publishingSample);
#endif
            }
        }
        // A particular member may be busy in another task. Wake the eligible
        // group on the first insertion; further insertions share that wakeup.
        if (wasEmpty)
        {
            for (auto workerID : m_WorkerIDs)
                m_OwningManager->GetTaskWorker(workerID).Notify();
        }
    }
}
CA_MODULE_INSTANCE(thread_management::CThreadManager, thread_management::ThreadManager_Impl, ThreadManager);
