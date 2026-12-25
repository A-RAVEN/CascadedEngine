#pragma once

// Private to each instrumented module. One backend instance per test process.
// Graph entry is serialized. Worker events share the execution number, but
// their arrival order is not a GPU ordering relation.
#if defined(CA_SHADER_LIFETIME_PROBES)
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <type_traits>

namespace gs_trace
{
    template<class T> inline unsigned long long id(T v) noexcept
    {
        if constexpr (std::is_pointer_v<T>) return reinterpret_cast<std::uintptr_t>(v);
        else if constexpr (std::is_null_pointer_v<T>) return 0;
        else return static_cast<unsigned long long>(v);
    }

    inline std::atomic<unsigned long long> execution{0}, generation{0};

    // Aggregate only for the isolated persistent workload. Full traces are bounded to 16k events.
    inline std::atomic<unsigned long long> bufferBarriers{0}, queueWaits{0};
    inline bool persistentCounters() noexcept
    {
        static const bool active = std::getenv("CASCADED_PERSISTENT_MODE") != nullptr;
        return active;
    }

    inline bool enabled() noexcept
    {
        static const bool on = [] {
            auto value = std::getenv("CASCADED_GS_TRACE");
            return value && value[0] == '1' && !value[1];
        }();
        return on;
    }

    // Use a single CRT write per line, never install or displace a TLS probe.
    // A partial trace must not be accepted even when the GPU report succeeds.
    struct Output
    {
        FILE* file = std::fopen("sync.trace", "wb");
        std::atomic<unsigned long long> count{0};
        std::atomic<bool> lost{false};
        ~Output()
        {
            if (file)
            {
                std::fprintf(file, "close v=1 count=%llu lost=%d\n", count.load(), int(lost.load()));
                std::fclose(file);
            }
        }
    };

    inline Output& output() noexcept
    {
        static Output out;
        return out;
    }

    template<class... Args> inline void emit(char const* format, Args... args) noexcept
    {
        auto& out = output();
        if (!out.file || out.lost.load()) return;
        auto index = ++out.count;
        char line[1536];
        auto length = std::snprintf(line, sizeof(line), format, args...);
        if (index > 16000 || length < 0 || size_t(length) >= sizeof(line) ||
            std::fprintf(out.file, "%s g=%llu\n", line, execution.load()) < 0)
            out.lost.store(true);
    }
}
#define GS_EVENT(...) do { if (gs_trace::enabled()) gs_trace::emit(__VA_ARGS__); } while(false)
#define GS_BEGIN(...) do { if (gs_trace::enabled()) { ++gs_trace::execution; gs_trace::emit("begin " __VA_ARGS__); } } while(false)
#else
#define GS_EVENT(...) ((void)0)
#define GS_BEGIN(...) ((void)0)
#endif
