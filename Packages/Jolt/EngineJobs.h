#pragma once
#include <NativeWorkers.h>
#include <Jolt/Jolt.h>
#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsUpdateContext.h>
#include <algorithm>
#include <atomic>
#ifdef CA_JOLT_TESTS
#include "../../Test/Jolt/JobObservation.h"
#endif

namespace cascaded_jolt
{
class EngineJobs final : public JPH::JobSystemWithBarrier
{
public:
    EngineJobs(const CaWorkerApi& api, void* scope, unsigned limit = 256)
        : JobSystemWithBarrier(JPH::cMaxPhysicsBarriers), workers(api), scope(scope), limit(limit)
    {
        pool.Init(JPH::cMaxPhysicsJobs + limit, 256);
    }

    void BeginStep()
    {
        unsigned count = workers.capacity(scope);
        if (!workers.is_current_worker(scope)) ++count;
        concurrency = std::min<int>(count, JPH::PhysicsUpdateContext::cMaxConcurrency);
    }

    int GetMaxConcurrency() const override { return concurrency; }

    JobHandle CreateJob(const char* name, JPH::ColorArg color, const JobFunction& work,
                        JPH::uint32 dependencies = 0) override
    {
#ifdef CA_JOLT_TESTS
        JobFunction observed;
        if (observation)
            observed = [this, work] { observation->Measure(work, workers.is_current_worker(scope) != 0); };
        auto slot = pool.ConstructObject(name, color, this, observation ? observed : work, dependencies);
        if (observation) observation->Created();
#else
        auto slot = pool.ConstructObject(name, color, this, work, dependencies);
#endif
        // The pool reserves a full simulation step plus all outstanding queue refs.
        if (slot == Pool::cInvalidObjectIndex) std::terminate();
        auto* job = &pool.Get(slot);
        JobHandle handle(job);
        if (!dependencies) QueueJob(job);
        return handle;
    }

    void Join() { workers.close_and_join(scope); }
#ifdef CA_JOLT_TESTS
    JobObservation* observation = nullptr;
    unsigned Outstanding() const { return pending.load(); }
#endif

private:
    using Pool = JPH::FixedSizeFreeList<Job>;
    Pool pool;
    const CaWorkerApi& workers;
    void* scope;
    const unsigned limit;
    std::atomic<unsigned> pending{0};
    int concurrency = 1;

    void FreeJob(Job* job) override
    {
        pool.DestructObject(job);
#ifdef CA_JOLT_TESTS
        if (observation) --observation->live;
#endif
    }

    static void Run(void* payload)
    {
        auto* job = static_cast<Job*>(payload);
        auto* owner = static_cast<EngineJobs*>(job->GetJobSystem());
#ifdef CA_JOLT_TESTS
        JobObservation::Source source(JobObservation::Queue);
        if (owner->observation) ++owner->observation->callbacks;
#endif
        job->Execute();
        job->Release();
        --owner->pending;
    }

    bool Reserve()
    {
        auto count = pending.load();
        while (count < limit)
            if (pending.compare_exchange_weak(count, count + 1)) return true;
        return false;
    }

    void QueueJob(Job* job) override
    {
        if (concurrency > 1 && Reserve())
        {
            job->AddRef();
            if (workers.post(scope, Run, job)) return;
            --pending;
            job->Release();
        }
        // The producer holds a reference through QueueJob. Never wait for a
        // slot: the only eligible consumer may be inside this very update.
#ifdef CA_JOLT_TESTS
        JobObservation::Source source(JobObservation::Inline);
#endif
        job->Execute();
    }

    void QueueJobs(Job** jobs, JPH::uint count) override
    {
        for (JPH::uint i = 0; i < count; ++i) QueueJob(jobs[i]);
    }
};
}
