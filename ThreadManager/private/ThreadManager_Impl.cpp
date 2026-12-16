#include "pch.h"
#include "ThreadManager_Impl.h"
#include <DebugUtils.h>
#include <CASTL/CAChrono.h>
#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>
#include <algorithm>
#include <cstdio>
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
                m_ScheduleFunctor(&taskScheduler);
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
                task_latency::CallbackEnded(sample);
#endif
                taskScheduler.Finalize();
            }
        }
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
        task_latency::Ended(sample);
#endif
        FinalizeExecution_Internal();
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
        m_Functor = functor;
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
        FinalizeExecution_Internal();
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
		InitializeThreadCount(
			pManager->GetInstance<caprof::IRuntime>(),
			castl::max(1u, 5u));
    }

    void ThreadManager_Impl::InitializeThreadCount(caprof::IRuntime* profiler, uint32_t threadNum)
    {
        m_Profiler = profiler;
        if (profiler)
            caprof::Bind(profiler);

        m_TaskWorkers.reserve(threadNum);
        m_WorkerThreads.reserve(threadNum);

        for (uint32_t i = 0; i < threadNum; ++i)
        {
            m_TaskWorkers.emplace_back(this);
        }
        for (uint32_t threadIndex = 1; threadIndex < threadNum; ++threadIndex)
        {
            ThreadLocalData threadLocalData;
            threadLocalData.threadName = L"General Thread " + castl::to_wstring(threadIndex);
            threadLocalData.threadIndex = threadIndex;
            m_WorkerThreads.emplace_back(&GeneralTaskWorker::WorkLoopWithThreadLocalData, &m_TaskWorkers[threadIndex], threadLocalData);
        }
        {
            ThreadLocalData threadLocalData;
            threadLocalData.threadName = L"Main Thread";
            threadLocalData.threadIndex = 0;
            m_TaskWorkers[0].SetThreadLocalData(threadLocalData);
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
    }
    void ThreadManager_Impl::AddTaskQueue(cacore::NameHash const& name, castl::array_ref<uint32_t> threadIDs)
    {
        castl::unique_lock guard(m_Mutex);
        const auto queueID = m_SharedTaskQueues.size();
        auto& queue = m_SharedTaskQueues.emplace_back(this, threadIDs);
        for (auto id : threadIDs)
            m_TaskWorkers[id].AddQueue(queue);
        m_DedicateThreadMap.SetThreadIndex(name, queueID);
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
                pScheduler->WaitAll();
                delete pScheduler;
            });
    }

    void ThreadManager_Impl::Run()
    {
        m_WaitingIdle = false;
        ResetMainThread();
        EnqueueSetupTask();
        ProcessingWorksMainThread();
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
        auto queueID = m_DedicateThreadMap.GetThreadIndex(node->m_ThreadKey);
        m_SharedTaskQueues[queueID].EnqueueTaskNodes({node});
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
        //m_TaskList.clear();
        Release_Internal();
    }

    void TaskParallelFor_Impl::NotifyChildNodeFinish(TaskNode* childNode)
    {

    }

    void TaskParallelFor_Impl::Execute_Internal()
    {
        CA_PROFILE_SCHEDULED_TASK(ParallelFor, "Parallel for");
        if (m_JobCount > 0 && m_Functor != nullptr)
        {
            TaskScheduler_Impl taskScheduler(this, m_OwningManager, m_Allocator);
            for (uint32_t taskId = 0; taskId < m_JobCount; ++taskId)
            {
                taskScheduler.NewTask()
                    ->Name("Parallal For Task")
                    ->Functor([functor = m_Functor, taskId]()
                    {
                        functor(taskId);
                    });
            }
            taskScheduler.Finalize();
        }
        FinalizeExecution_Internal();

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

    /*void DedicateTaskQueue::Stop()
    {
        {
            castl::lock_guard<castl::mutex> guard(m_Mutex);
            m_Stop = true;
            m_ConditionalVariable.notify_all();
        }
    }
    void DedicateTaskQueue::NotifyAll()
    {
        castl::lock_guard<castl::mutex> guard(m_Mutex);
        m_ConditionalVariable.notify_all();
    }
    void DedicateTaskQueue::Reset()
    {
        castl::lock_guard<castl::mutex> guard(m_Mutex);
		m_Stop = false;
    }
    void DedicateTaskQueue::InlineWorkLoop(TaskScheduler_Impl* taskScheduler)
    {
        castl::atomic_thread_fence(castl::memory_order_acq_rel);
        while (!(m_Stop || taskScheduler->IsFinished()))
        {
            TaskNode* pNode = nullptr;
            {
                castl::unique_lock<castl::mutex> lock(m_Mutex);
                m_ConditionalVariable.wait_for(lock, std::chrono::seconds(3), [this, taskScheduler]()
                    {
                        if (m_Stop)
                            return true;
                        if (!m_Queue.empty())
                            return true;
                        if (taskScheduler->IsFinished())
                            return true;
                        else
                            return false;
                    });
                if (m_Stop || taskScheduler->IsFinished())
                {
                    return;
                }
                if (m_Queue.empty())
                    continue;
                pNode = m_Queue.front();
                m_Queue.pop_front();
            }
            if (pNode)
            {
                pNode->Execute_Internal();
                pNode->ReleaseSelf();
            }
        }
    }
    void DedicateTaskQueue::WorkLoop(ThreadLocalData const& threadLocalData)
    {
        g_ThreadLocalData = threadLocalData;

        HRESULT r;
        r = SetThreadDescription(
            GetCurrentThread(),
            g_ThreadLocalData.threadName.c_str()
        );

        while (!m_Stop)
        {
            TaskNode* pNode = nullptr;
            {
                castl::unique_lock<castl::mutex> lock(m_Mutex);
                m_ConditionalVariable.wait(lock, [this]()
                    {
                        return m_Stop || !m_Queue.empty();
                    });
                if (m_Queue.empty() || m_Stop)
                {
                    continue;
                }
                pNode = m_Queue.front();
                m_Queue.pop_front();
            }
            if (pNode)
            {
                pNode->Execute_Internal();
                pNode->ReleaseSelf();
            }
        }
    }*/
    //void DedicateTaskQueue::EnqueueTaskNodes(castl::array_ref<TaskNode*> const& nodeDeque)
    //{
    //    {
    //        castl::lock_guard<castl::mutex> guard(m_Mutex);
    //        EnqueueTaskNodes_NoLock(nodeDeque);
    //        m_ConditionalVariable.notify_all();
    //    }
    //}
    //void DedicateTaskQueue::EnqueueTaskNodes_NoLock(castl::array_ref<TaskNode*> const& nodeDeque)
    //{
    //    for (TaskNode* itrNode : nodeDeque)
    //    {
    //        m_Queue.push_back(itrNode);
    //    }
    //}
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
        auto& event = m_Events[node->m_EventName];
        if (event.hasSignal && event.signaledFrame >= node->GetCurrentFrame())
            return true;
        event.waiting.push_back(node);
        return false;
    }

    TaskScheduler_Impl::TaskScheduler_Impl(TaskBaseObject* owner, ThreadManager_Impl* owningManager, TaskNodeAllocator* allocator)
        : m_Owner(owner), m_OwningManager(owningManager), m_Allocator(allocator)
    {
    }

    bool TaskScheduler_Impl::TryPostWorker(castl::function<void()> work) noexcept
    {
        if (!work || !m_OwningManager->BackgroundWorkerCount()) return false;
        // Never register this node in m_SubTasks: Finalize cannot retry a rejected post.
        CTask_Impl1* task = nullptr;
        try
        {
            castl::unique_lock lock(m_Mutex);
            task = m_Allocator->NewTask(this);
            task->Thread(CThreadManager::WorkerQueueName())->Functor(std::move(work));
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
            return false;
        }
#ifdef CA_WORKER_TESTS
        if (afterPublish) afterPublish();
#endif
#if defined(CA_TASK_LATENCY) && CA_TASK_LATENCY
        task_latency::AfterPost();
#endif
        return true;
    }

    void TaskScheduler_Impl::Submit(castl::array_ref<TaskBase*> nodes, bool submitAll)
    {
        castl::vector<TaskBase*> batch;
        {
            castl::unique_lock guard(m_Mutex);
            if (submitAll)
                batch.swap(m_SubTasks);
            else
            {
                // Remove prepared nodes before publishing: a worker can recycle
                // them as soon as its functor completes.
                std::unordered_set<TaskBase*> remaining(m_SubTasks.begin(), m_SubTasks.end());
                batch.reserve(nodes.size());
                for (auto* node : nodes)
                {
                    if (remaining.erase(node))
                        batch.push_back(node);
                }
                std::erase_if(m_SubTasks, [&](TaskBase* node) { return !remaining.contains(node); });
            }
            m_PendingTaskCount += static_cast<int32_t>(batch.size());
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
        castl::lock_guard lock(m_Mutex);
        if (--m_PendingTaskCount == 0)
        {
            m_Completed.notify_all();
            for (auto* worker : m_WaitingWorkers)
                worker->Notify();
        }
    }

    CTask* TaskScheduler_Impl::NewTask()
    {
        auto result = m_Allocator->NewTask(this);
        {
            castl::unique_lock guard(m_Mutex);
            m_SubTasks.push_back(result);
        }
        return result;
    }
    TaskParallelFor* TaskScheduler_Impl::NewTaskParallelFor()
    {
        auto result = m_Allocator->NewTaskParallelFor(this);
        {
            castl::unique_lock guard(m_Mutex);
            m_SubTasks.push_back(result);
        }
        return result;
    }
    CTaskGraph* TaskScheduler_Impl::NewTaskGraph()
    {
        auto result = m_Allocator->NewTaskGraph(this);
        {
            castl::unique_lock guard(m_Mutex);
            m_SubTasks.push_back(result);
        }
        return result;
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
            {
                CA_PROFILE_SCOPE("Worker queue wait");
                castl::unique_lock lock(m_WorkerMutex);
                m_WorkerConditionalVariable.wait(lock, [&] {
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
                });
            }
            if (!node)
                return;
#if CA_PROFILE_ENABLED
            ProfileWorkerName();
#endif
            CA_PROFILE_SCOPE("Worker execute");
            node->Execute_Internal();
            node->ReleaseSelf();
        }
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
