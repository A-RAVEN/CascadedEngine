#pragma once
#include <ThreadManager.h>
#include <deque>
#include <mutex>
#include <unordered_map>

namespace thread_management
{
// Callbacks must return normally. A nonzero lane orders only its own callbacks.
// Any background worker can drain it; the owner joins after closing admission.
class WorkerDispatcher
{
public:
    explicit WorkerDispatcher(CThreadManager& manager) : scheduler(manager.NewScheduler()) {}
    WorkerDispatcher(const WorkerDispatcher&) = delete;
    ~WorkerDispatcher() { CloseAndJoin(); }

    bool Post(uint64_t lane, castl::function<void()> work)
    {
        std::lock_guard lock(mutex);
        if (closed) return false;
        if (lane == 0)
        {
            Submit(std::move(work));
            return true;
        }
        auto [entry, first] = lanes.try_emplace(lane);
        try
        {
            entry->second.push_back(std::move(work));
            if (first) Submit([this, lane] { Drain(lane); });
        }
        catch (...)
        {
            if (first) lanes.erase(entry);
            throw;
        }
        return true;
    }

    void CloseAndJoin()
    {
        {
            std::lock_guard lock(mutex);
            closed = true;
        }
        scheduler->WaitAll();
    }

private:
    void Submit(castl::function<void()> work)
    {
        auto* task = scheduler->NewTask()->Thread(CThreadManager::WorkerQueueName());
        task->Functor(std::move(work));
        scheduler->Execute({task}, false);
    }

    void Drain(uint64_t lane)
    {
        for (;;)
        {
            castl::function<void()> work;
            {
                std::lock_guard lock(mutex);
                auto entry = lanes.find(lane);
                if (entry->second.empty())
                {
                    lanes.erase(entry);
                    return;
                }
                work = std::move(entry->second.front());
                entry->second.pop_front();
            }
            work();
        }
    }

    std::mutex mutex;
    bool closed = false;
    std::unordered_map<uint64_t, std::deque<castl::function<void()>>> lanes;
    castl::shared_ptr<TaskScheduler> scheduler;
};
}
