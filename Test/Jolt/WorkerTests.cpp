#include "World.h"
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <windows.h>
#include <cstdio>
#include <future>
#include <map>
#include <set>

using namespace cascaded_jolt;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

static void Check(bool ok, const char* reason)
{
    if (!ok) { std::fprintf(stderr, "FAIL %s\n", reason); std::exit(1); }
}

template<class T> T Entry(HMODULE dll, const char* name)
{
    auto fn = GetProcAddress(dll, name);
    Check(fn != nullptr, name);
    return reinterpret_cast<T>(fn);
}

struct Host
{
    HMODULE dll;
    void* (*open)(unsigned) = Entry<decltype(open)>(dll, "OpenPool");
    void (*close)(void*) = Entry<decltype(close)>(dll, "ClosePool");
    void* (*create)(void*) = Entry<decltype(create)>(dll, "OpenScope");
    void (*destroy)(void*) = Entry<decltype(destroy)>(dll, "CloseScope");
    const CaWorkerApi& api = *Entry<const CaWorkerApi* (*)()>(dll, "Workers")();
};

struct Pool
{
    Host& host;
    void* manager;
    void* scope;
    Pool(Host& host, unsigned count) : host(host), manager(host.open(count)), scope(host.create(manager)) {}
    ~Pool() { host.destroy(scope); host.close(manager); }
};

static JPH::BodyID Populate(World& world, int count)
{
    world.Box({0, -0.5f, 0}, {100, 0.5f, 100}, false);
    JPH::BodyID first;
    for (int i = 0; i < count; ++i)
    {
        auto id = world.Box({float(i % 32) * 2, 0.5f + float(i / 1024), float(i / 32 % 32) * 2},
                            JPH::Vec3::sReplicate(0.5f), true, false);
        Check(!id.IsInvalid(), "box");
        if (!i) first = id;
    }
    world.physics.OptimizeBroadPhase();
    return first;
}

static void Update(World& world, JPH::TempAllocator& temp, JPH::JobSystem& jobs)
{
    Check(world.physics.Update(1.0f / 60, 1, &temp, &jobs) == JPH::EPhysicsUpdateError::None, "update");
}

static unsigned Report(JobObservation& stats)
{
    using Event = std::pair<std::thread::id, int>;
    std::multimap<Clock::time_point, Event> timeline;
    unsigned source[3]{};
    std::set<std::thread::id> workers;
    for (auto& sample : stats.samples)
    {
        ++source[sample.source];
        if (!sample.worker || sample.start == sample.end) continue;
        workers.insert(sample.thread);
        timeline.emplace(sample.start, Event{sample.thread, 1});
        timeline.emplace(sample.end, Event{sample.thread, -1});
    }
    std::map<std::thread::id, int> depths;
    unsigned peak = 0;
    for (auto i = timeline.begin(); i != timeline.end();)
    {
        auto time = i->first;
        do
        {
            auto [id, delta] = i->second;
            if (!(depths[id] += delta)) depths.erase(id);
            ++i;
        } while (i != timeline.end() && i->first == time);
        peak = std::max(peak, unsigned(depths.size()));
    }
    Check(stats.created == stats.samples.size() && stats.live == 0, "jobs executed and reclaimed");
    unsigned callbacks = stats.callbacks;
    std::printf("jobs=%u peak_live=%u live=0 workers=%zu overlap=%u queue=%u inline=%u barrier=%u callbacks=%u empty=%.2f%%\n",
        stats.created.load(), stats.peak.load(), workers.size(), peak, source[0], source[1], source[2], callbacks,
        callbacks ? 100.0 * (callbacks - source[0]) / callbacks : 0.0);
    return peak;
}

static void Single(Host& host)
{
    Pool pool(host, 1);
    JobObservation stats;
    EngineJobs jobs(host.api, pool.scope);
    jobs.observation = &stats;
    jobs.BeginStep();
    Check(jobs.GetMaxConcurrency() == 2, "external caller");
    JPH::TempAllocatorMalloc temp;
    World world, reference;
    auto id = Populate(world, 1);
    auto ref = Populate(reference, 1);
    JPH::JobSystemSingleThreaded serial(JPH::cMaxPhysicsJobs);
    std::packaged_task<void()> run([&] {
        for (int i = 0; i < 4096; ++i)
        {
            jobs.BeginStep();
            Check(jobs.GetMaxConcurrency() == 1, "worker counted twice");
            Update(world, temp, jobs);
            Check(!jobs.Outstanding(), "single worker backlog");
        }
    });
    auto done = run.get_future();
    Check(host.api.post(pool.scope, [](void* p) { (*static_cast<decltype(run)*>(p))(); }, &run), "submit loop");
    Check(done.wait_for(30s) == std::future_status::ready, "4096 step timeout");
    done.get();
    jobs.Join();
    for (int i = 0; i < 4096; ++i) Update(reference, temp, serial);
    auto position = world.physics.GetBodyInterface().GetPosition(id);
    Check(position.IsClose(reference.physics.GetBodyInterface().GetPosition(ref), 1e-6f), "serial result");
    std::printf("single 4096 y=%.6f outstanding=%u ", position.GetY(), jobs.Outstanding());
    Check(Report(stats) == 1, "inline worker");
}

// Hold queue references across updates while the barrier performs the actual work.
struct Delayed
{
    std::vector<std::pair<CaWorkerRun, void*>> held;
    unsigned attempts = 0;
    CaWorkerApi api{
        1, sizeof(CaWorkerApi), [](void*) -> uint32_t { return 2; }, [](void*) { return 0; },
        [](void* scope, CaWorkerRun fn, void* arg) {
            auto& self = *static_cast<Delayed*>(scope);
            if (++self.attempts == 3) return 0;
            self.held.emplace_back(fn, arg);
            return 1;
        }, [](void*) {}
    };
};

static void Backlog(Host& host)
{
    Pool pool(host, 2);
    JobObservation stats;
    Delayed delay;
    EngineJobs jobs(delay.api, &delay, 8);
    jobs.observation = &stats;
    JPH::TempAllocatorMalloc temp;
    World world;
    Populate(world, 12);
    for (int i = 0; i < 256; ++i)
    {
        jobs.BeginStep();
        Update(world, temp, jobs);
        Check(jobs.Outstanding() <= 8, "queue bound");
    }
    Check(delay.attempts == 9 && jobs.Outstanding() == 8 && stats.live == 8, "partial rejection");
    for (auto [fn, arg] : delay.held) Check(host.api.post(pool.scope, fn, arg), "release delayed");
    host.api.close_and_join(pool.scope);
    Check(!jobs.Outstanding() && stats.callbacks == 8 && Report(stats) == 0, "late callback false positive");
}

static std::vector<JPH::Vec3> Benchmark(const char* name, JPH::JobSystem& jobs, EngineJobs* engine)
{
    JPH::TempAllocatorImplWithMallocFallback temp(16 << 20);
    World world;
    Populate(world, 2048);
    std::vector<double> elapsed;
    for (int step = -25; step < 150; ++step)
    {
        auto start = Clock::now();
        if (engine) engine->BeginStep();
        Update(world, temp, jobs);
        if (step >= 0) elapsed.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    }
    std::sort(elapsed.begin(), elapsed.end());
    std::printf("%s concurrency=%d n=150 median=%.4fms p95=%.4fms\n", name, jobs.GetMaxConcurrency(),
                (elapsed[74] + elapsed[75]) / 2, elapsed[142]);
    JPH::BodyIDVector ids;
    world.physics.GetBodies(ids);
    std::vector<JPH::Vec3> result;
    for (auto id : ids) result.push_back(world.physics.GetBodyInterface().GetPosition(id));
    return result;
}

static void Multiple(Host& host)
{
    Pool pool(host, 4);
    Check(Entry<int (*)(void*)>(host.dll, "CheckWorkers")(pool.manager) == 0, "worker contract");
    JobObservation stats;
    EngineJobs jobs(host.api, pool.scope);
    jobs.observation = &stats;
    JPH::TempAllocatorImplWithMallocFallback temp(16 << 20);
    World world;
    Populate(world, 2048);
    auto* other = host.create(pool.manager);
    std::atomic<unsigned> progress{0};
    for (int i = 0; i < 40; ++i)
    {
        Check(host.api.post(other, [](void* p) { ++*static_cast<std::atomic<unsigned>*>(p); }, &progress), "other");
        jobs.BeginStep();
        Update(world, temp, jobs);
    }
    Check(progress > 0, "other scope starved");
    host.destroy(other);
    jobs.Join();
    Check(Report(stats) >= 2 && progress == 40, "parallel work");
}

static void SceneBodiesAndQueries()
{
    World world;
    // Static floor on layer 0
    BodyCreateDesc floorDesc{};
    floorDesc.shapeType = 0; // Box
    floorDesc.motionType = 0; // Static
    floorDesc.objectLayer = 0;
    floorDesc.posY = -0.5f;
    floorDesc.rotW = 1.0f;
    floorDesc.dimX = 20.0f; floorDesc.dimY = 0.5f; floorDesc.dimZ = 20.0f;
    floorDesc.friction = 0.5f; floorDesc.gravityFactor = 1.0f;
    auto floorId = world.CreateBody(floorDesc);
    Check(!floorId.IsInvalid(), "3d11 static box");

    // Zero-height capsule (halfHeight == 0) must safely construct a SphereShape without asserting
    BodyCreateDesc zeroCapDesc{};
    zeroCapDesc.shapeType = 2; // Capsule
    zeroCapDesc.motionType = 2; // Dynamic
    zeroCapDesc.objectLayer = 1;
    zeroCapDesc.posX = 0.0f; zeroCapDesc.posY = 2.0f; zeroCapDesc.posZ = -3.0f;
    zeroCapDesc.rotW = 1.0f;
    zeroCapDesc.dimX = 0.0f; // halfHeight == 0
    zeroCapDesc.dimY = 0.5f; // radius
    zeroCapDesc.mass = 1.0f; zeroCapDesc.friction = 0.5f; zeroCapDesc.gravityFactor = 1.0f;
    auto zeroCapId = world.CreateBody(zeroCapDesc);
    Check(!zeroCapId.IsInvalid(), "3d11 zero-height capsule body");

    world.physics.OptimizeBroadPhase();

    // Raycast layer filtering & ignoreBodyId
    QueryHit hit{};
    Check(world.Raycast(0.0f, 2.0f, 0.0f, 0.0f, 0.0f, -1.0f, 10.0f, 1u << 1, UINT32_MAX, &hit),
        "3d12 raycast layer 1 hit");
    Check(hit.bodyId == zeroCapId.GetIndexAndSequenceNumber() && hit.objectLayer == 1,
        "3d12 raycast hit id/layer");
    Check(!world.Raycast(0.0f, 2.0f, 0.0f, 0.0f, 0.0f, -1.0f, 10.0f, 1u << 0, UINT32_MAX, &hit),
        "3d12 raycast static-only mask miss");

    // Sweep zero-height capsule (SphereShape fallback) downward onto static floor
    JPH::ShapeRefC zeroCapSweep = new JPH::SphereShape(0.35f);
    QueryHit sweepHit{};
    Check(world.SweepShape(zeroCapSweep, 5.0f, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
        0.0f, -5.0f, 0.0f, 1u << 0, UINT32_MAX, &sweepHit), "3d12 sweep zero-height capsule");
    Check(sweepHit.bodyId == floorId.GetIndexAndSequenceNumber() && sweepHit.normalY > 0.99f,
        "3d12 sweep hit floor upward normal");

    // OverlapSphere finds dynamic zero-height capsule on layer 1
    OverlapHit overlaps[4]{};
    uint32_t ovCount = world.OverlapSphere(0.0f, 2.0f, -3.0f, 1.0f, 1u << 1, UINT32_MAX, overlaps, 4);
    Check(ovCount == 1 && overlaps[0].bodyId == zeroCapId.GetIndexAndSequenceNumber(),
        "3d12 overlap sphere");
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Check(argc == 2, "pass WorkerTestHost.dll");
    Host host{LoadLibraryA(argv[1])};
    Registration registration;
    SceneBodiesAndQueries();
    Single(host);
    Backlog(host);
    Multiple(host);
    JPH::JobSystemSingleThreaded single(JPH::cMaxPhysicsJobs);
    auto reference = Benchmark("serial", single, nullptr);
    Pool pool(host, 4);
    EngineJobs jobs(host.api, pool.scope);
    auto shared = Benchmark("shared", jobs, &jobs);
    jobs.Join();
    JPH::JobSystemThreadPool own(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 4);
    auto builtin = Benchmark("builtin", own, nullptr);
    Check(shared.size() == reference.size() && builtin.size() == shared.size(), "body count");
    float maxError = 0;
    for (size_t i = 0; i < reference.size(); ++i)
    {
        maxError = std::max(maxError, (reference[i] - shared[i]).Length());
        maxError = std::max(maxError, (reference[i] - builtin[i]).Length());
    }
    std::printf("max position error %.7f\n", maxError);
    Check(maxError < 0.001f, "position tolerance");
    std::puts("PASS");
}
