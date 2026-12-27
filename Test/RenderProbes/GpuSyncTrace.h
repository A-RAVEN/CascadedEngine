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
#include <mutex>
#include <chrono>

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

    inline unsigned long long instance = 0, poolGeneration = 0;
    inline unsigned long long series() noexcept
    {
        static auto const key = std::getenv("CASCADED_GS_SEGMENTS");
        static auto const run = key ? std::strtoull(key, nullptr, 10) : 0;
        return run;
    }

    inline bool enabled() noexcept
    {
        static const bool on = [] {
            auto value = std::getenv("CASCADED_GS_TRACE");
            return series() || (value && value[0] == '1' && !value[1]);
        }();
        return on;
    }

    // Use a single CRT write per line, never install or displace a TLS probe.
    // A partial trace must not be accepted even when the GPU report succeeds.
    struct Output
    {
        FILE* file = series() ? nullptr : std::fopen("sync.trace", "wb");
        std::mutex mutex;
        unsigned part = 0;
        static constexpr unsigned limit = 4096;

        void finish() noexcept
        {
            if (!file) return;
            if (std::fprintf(file, "seal last=%llu count=%llu\n", count.load(),
                    count.load() - (part-1)*limit) < 0) lost = true;
            if (std::fclose(file)) lost = true;
            file = nullptr;
        }

        void append(char const* line) noexcept
        {
            std::lock_guard lock(mutex);
            if (lost || count >= 128 * limit) { lost = true; return; }
            if (count % limit == 0)
            {
                finish();
                char path[48];
                std::snprintf(path, sizeof(path), "sync.%04u.trace", ++part);
                file = std::fopen(path, "wb");
                if (!file || std::fprintf(file, "segment v=2 run=%llu pool=%llu gen=%llu part=%u first=%llu\n",
                        series(), instance, poolGeneration, part, count.load()+1) < 0)
                { lost = true; return; }
            }
            if (std::fprintf(file, "%s g=%llu serial=%llu\n", line, execution.load(), ++count) < 0) lost = true;
        }
        std::atomic<unsigned long long> count{0};
        std::atomic<bool> lost{false};
        ~Output()
        {
            if (series())
            {
                finish();
                if (auto end = std::fopen("sync.end", "wb"))
                {
                    std::fprintf(end, "end run=%llu parts=%u count=%llu lost=%d\n", series(), part, count.load(), int(lost.load()));
                    std::fclose(end);
                }
            }
            else if (file)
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
        if ((!series() && !out.file) || out.lost.load()) return;
        char line[1536];
        auto length = std::snprintf(line, sizeof(line), format, args...);
        if (series())
        {
            if (length < 0 || size_t(length) >= sizeof(line)) out.lost = true;
            else out.append(line);
            return;
        }
        auto index = ++out.count;
        if (index > 16000 || length < 0 || size_t(length) >= sizeof(line) ||
            std::fprintf(out.file, "%s g=%llu\n", line, execution.load()) < 0)
            out.lost.store(true);
    }

    struct ScopedNonGraph
    {
        unsigned long long saved;
        ScopedNonGraph() noexcept : saved(execution.exchange(0)) {}
        ~ScopedNonGraph() noexcept { execution.store(saved); }
    };
}
#define GS_EVENT(...) do { if (gs_trace::enabled()) gs_trace::emit(__VA_ARGS__); } while(false)
#define GS_BEGIN(...) do { if (gs_trace::enabled()) { ++gs_trace::execution; gs_trace::emit("begin " __VA_ARGS__); } } while(false)
#define GS_NON_GRAPH_SCOPE() gs_trace::ScopedNonGraph _gs_non_graph_scope
#else
#define GS_EVENT(...) ((void)0)
#define GS_BEGIN(...) ((void)0)
#define GS_NON_GRAPH_SCOPE() ((void)0)
#endif
