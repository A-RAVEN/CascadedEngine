#pragma once
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

struct JobObservation
{
    enum Origin { Queue, Inline, Barrier };
    inline static thread_local Origin current = Barrier;
    struct Source
    {
        Origin previous = current;
        explicit Source(Origin source) { current = source; }
        ~Source() { current = previous; }
    };
    using Clock = std::chrono::steady_clock;
    struct Interval
    {
        Clock::time_point start, end;
        std::thread::id thread;
        Origin source;
        bool worker;
    };
    std::vector<Interval> samples;
    std::mutex gate;
    std::atomic<unsigned> callbacks{0}, created{0}, live{0}, peak{0};

    void Created()
    {
        ++created;
        unsigned count = ++live;
        unsigned high = peak.load();
        while (high < count && !peak.compare_exchange_weak(high, count)) {}
    }

    void Measure(const JPH::JobSystem::JobFunction& work, bool worker)
    {
        auto start = Clock::now();
        work();
        auto end = Clock::now();
        std::lock_guard lock(gate);
        samples.push_back({start, end, std::this_thread::get_id(), current, worker});
    }
};
