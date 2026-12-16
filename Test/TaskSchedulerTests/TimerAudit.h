#pragma once

#include <CATimer/Timer.h>
#include <atomic>
#include <cstdint>

namespace audit
{
    inline std::atomic<unsigned> destroyed{0};

    struct Snapshot
    {
        int thread = -1;
        unsigned frame = 0;
        size_t live = 0, capacity = 0, submissions = 0, published = 0, history = 0;
    };

    Snapshot local(catimer::TimerSystem* service);
    size_t names(catimer::TimerSystem* service);
    catimer::TimerSystem* editor();
}
