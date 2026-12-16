#include <CACore/CAModuleManager.h>
#include <Profiler/Profiler.h>
#include <ThreadManager.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#define REQUIRE(...) do { if (!(__VA_ARGS__)) { \
    std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::abort(); \
} } while (0)

namespace
{
    using thread_management::CThreadManager;
    using thread_management::TaskScheduler;
    using namespace std::chrono_literals;

    constexpr const char* queues[] = {"profile-worker-1", "profile-worker-2", "profile-worker-3", "profile-worker-4"};
    constexpr unsigned workerCount = std::size(queues);
    constexpr std::string_view idle = "Worker queue wait";

    class Recorder final : public caprof::IBackend
    {
        struct Worker
        {
            std::string name;
            std::vector<caprof::MarkerId> stack;
        };

        std::mutex mutex;
        std::condition_variable updated;
        std::unordered_map<caprof::MarkerId, std::string> names;
        std::unordered_map<std::thread::id, Worker> workers;
        std::unordered_map<std::string, unsigned> finished;
        unsigned began = 0;
        bool nestedThrow = false;

    public:
        std::string_view Name() const noexcept override { return "scheduler-test"; }
        uint32_t Capabilities() const noexcept override { return caprof::Zones | caprof::Threads; }

        bool Register(caprof::MarkerId id, const caprof::Marker& marker) noexcept override
        {
            std::lock_guard lock(mutex);
            REQUIRE(names.emplace(id, marker.name).second);
            return true;
        }

        bool Begin(caprof::MarkerId id) noexcept override
        {
            std::lock_guard lock(mutex);
            const auto& name = names.at(id);
            auto& stack = workers[std::this_thread::get_id()].stack;
            if (name == "Throwing callback")
            {
                REQUIRE(!stack.empty() && names.at(stack.back()) == "Packaged exception task");
                nestedThrow = true;
            }
            stack.push_back(id);
            ++began;
            updated.notify_all();
            return true;
        }

        void End() noexcept override
        {
            std::lock_guard lock(mutex);
            auto& stack = workers.at(std::this_thread::get_id()).stack;
            REQUIRE(!stack.empty());
            ++finished[names.at(stack.back())];
            stack.pop_back();
        }

        void ThreadName(const char* name) noexcept override
        {
            std::lock_guard lock(mutex);
            workers[std::this_thread::get_id()].name = name;
        }

        void WaitForSleepingWorkers()
        {
            std::unique_lock lock(mutex);
            REQUIRE(updated.wait_for(lock, 5s, [&] {
                unsigned sleeping = 0;
                for (const auto& [id, worker] : workers)
                    if (worker.name.starts_with("General Thread ") && !worker.stack.empty() && names.at(worker.stack.back()) == idle)
                        ++sleeping;
                return sleeping == workerCount;
            }));
        }

        unsigned Completed(const char* name)
        {
            std::lock_guard lock(mutex);
            auto found = finished.find(name);
            return found == finished.end() ? 0 : found->second;
        }

        unsigned Registrations(const char* name)
        {
            std::lock_guard lock(mutex);
            unsigned count = 0;
            for (const auto& [id, saved] : names)
                count += saved == name;
            return count;
        }

        unsigned Begun()
        {
            std::lock_guard lock(mutex);
            return began;
        }

        void CheckBalanced(bool expectNestedThrow)
        {
            std::lock_guard lock(mutex);
            unsigned ended = 0;
            for (const auto& [thread, worker] : workers)
                REQUIRE(worker.stack.empty());
            for (const auto& [name, count] : finished)
                ended += count;
            REQUIRE(began == ended && nestedThrow == expectNestedThrow);
        }
    };

    void WakeWorkers(CThreadManager& manager, const char* name)
    {
        auto scheduler = manager.NewScheduler();
        for (const char* queue : queues)
            scheduler->NewTask()->Name(name)->Thread(queue)->Functor([] {});
        scheduler->WaitAll();
    }

    struct ExpectedError {};

    void VerifyParallelBudget(CThreadManager& manager, Recorder& recorder)
    {
        constexpr unsigned jobs = 1027;
        constexpr unsigned capacity = workerCount + 1;
        constexpr unsigned grain = (jobs + capacity * 8 - 1) / (capacity * 8);
        std::vector<std::thread::id> owners(jobs);
        auto scheduler = manager.NewScheduler();
        const auto before = recorder.Completed("Parallel For Task");
        scheduler->NewTaskParallelFor()->Name("Small range")->JobCount(31)->Functor([](uint32_t) {});
        scheduler->WaitAll();
        REQUIRE(recorder.Completed("Parallel For Task") == before);
        scheduler->NewTaskParallelFor()->Name("Large range")->JobCount(jobs)->Functor([&](uint32_t i) {
            owners.at(i) = std::this_thread::get_id();
        });
        scheduler->WaitAll();
        scheduler->RethrowIfFailed();
        const auto children = recorder.Completed("Parallel For Task") - before;
        REQUIRE(children == capacity);
        unsigned blocks = 0;
        for (unsigned i = 0; i < jobs; ++i)
        {
            REQUIRE(owners[i] != std::thread::id{});
            if (i % grain == 0) ++blocks;
            else REQUIRE(owners[i] == owners[i - 1]);
        }
        std::fprintf(stderr, "ParallelFor jobs=%u grain=%u blocks=%u child_nodes=%u\n",
            jobs, grain, blocks, children);
    }

    void RunProfiledTasks(CThreadManager& manager)
    {
        std::atomic<unsigned> mask{0};
        auto scheduler = manager.NewScheduler();
        scheduler->NewTaskGraph()->Name("Scheduler graph")->Thread(queues[0])->Func([&](TaskScheduler* graph) {
            graph->NewTaskParallelFor()->Name("Scheduler parallel for")->JobCount(8)->Functor([&](uint32_t i) {
                mask.fetch_or(1u << i);
            });
        });
        auto work = std::make_shared<std::packaged_task<void()>>([] {
            CA_PROFILE_SCOPE("Throwing callback");
            throw ExpectedError{};
        });
        auto result = work->get_future();
        scheduler->NewTask()->Name("Packaged exception task")->Thread(queues[1])->Functor([work] { (*work)(); });
        scheduler->WaitAll();
        REQUIRE(mask == 255);
        try
        {
            result.get();
            REQUIRE(false);
        }
        catch (const ExpectedError&) {}
    }

    void RunManyNames(CThreadManager& manager)
    {
        auto scheduler = manager.NewScheduler();
        for (unsigned i = 0; i < 160; ++i)
        {
            const auto name = "Distinct job " + std::to_string(i);
            scheduler->NewTask()->Name(name.c_str())->Thread(queues[0])->Functor([] {});
        }
        scheduler->WaitAll();
    }
}

int main()
{
    Recorder first, second;
    {
        cacore::CAModuleManager modules;
        cacore::IModuleManager* registry = &modules;
        CA_ADD_MODULE(registry, ProfilerRuntime);
        CA_ADD_MODULE(registry, ThreadManager);
        registry->LinkModules();
        auto* runtime = registry->GetInstance<caprof::IRuntime>();
        auto* pool = registry->GetInstance<CThreadManager>();
        REQUIRE(runtime && pool && pool->BackgroundWorkerCount() == workerCount);
        for (unsigned i = 0; i < workerCount; ++i)
            pool->AddTaskQueue(queues[i], {i + 1});

        caprof::IBackend* candidates[] = {&first};
        REQUIRE(runtime->Start(first.Name(), candidates));
        // Verify DLL instrumentation independently of the host executable's binding.
        REQUIRE(caprof::Get() == nullptr);
        WakeWorkers(*pool, "Dedicated worker task");
        first.WaitForSleepingWorkers();
        REQUIRE(first.Completed("Dedicated worker task") == workerCount);

        caprof::Bind(runtime);
        RunProfiledTasks(*pool);
        VerifyParallelBudget(*pool, first);
        RunManyNames(*pool);
        first.WaitForSleepingWorkers();
        REQUIRE(first.Completed("Scheduler graph") == 1 && first.Completed("Scheduler parallel for") == 1);
        REQUIRE(first.Completed("Packaged exception task") == 1 && first.Completed("Throwing callback") == 1);
        REQUIRE(first.Completed("Distinct job 0") == 1 && first.Completed("Distinct job 1") == 1);
        REQUIRE(first.Completed("Distinct job 159") == 0 && first.Completed("Task") > 0);

        runtime->Stop();
        REQUIRE(runtime->Drain(1) == workerCount);
        REQUIRE(!runtime->Start(first.Name(), candidates));
        const auto begun = first.Begun();
        WakeWorkers(*pool, "Wake after stopping");
        REQUIRE(runtime->Drain(1000) == 0);
        REQUIRE(first.Begun() == begun && first.Registrations("Wake after stopping") == 0);
        first.CheckBalanced(true);

        candidates[0] = &second;
        REQUIRE(runtime->Start(second.Name(), candidates));
        WakeWorkers(*pool, "Dedicated worker task");
        second.WaitForSleepingWorkers();
        REQUIRE(second.Completed("Dedicated worker task") == workerCount);
        REQUIRE(second.Registrations("Dedicated worker task") == 1);
        runtime->Stop();
        REQUIRE(runtime->Drain(1) == workerCount);
        caprof::Bind(nullptr);
        // Registry teardown joins sleeping workers before destroying the runtime.
    }
    second.CheckBalanced(false);
    REQUIRE(second.Completed("Worker queue wait") >= workerCount);
    std::puts("ThreadManagerProfilerTests PASS");
}
