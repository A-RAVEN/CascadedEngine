#pragma once

#ifdef CA_SHADER_LIFETIME_PROBES
#include "GpuSyncTrace.h"
#include <array>
#include <stdexcept>
#include <string_view>

// Relative offsets only. The owning allocator supplies the real requirements,
// reserves the arena and makes the native bindings. No synchronization inputs.
namespace gs_layout
{
    inline std::string_view option(char const* key)
    {
        auto const* text = std::getenv(key);
        return text ? text : "";
    }

    inline bool enabled()
    {
        auto const mode = option("CASCADED_GS_LAYOUT");
        return gs_trace::enabled() && (mode == "directed" || mode == "independent");
    }

    struct Plan
    {
        uint64_t place(uint64_t bytes, uint64_t alignment, unsigned first, unsigned last)
        {
            auto const shape = option("CASCADED_GS_SHAPE");
            static constexpr Span join[] = {{0,2,0}, {2,2,0}, {1,2,2}};
            static constexpr Span split[] = {{0,4,0}, {0,2,2}, {2,2,2}, {1,2,4}, {0,4,6}};
            static constexpr Span chain[] = {{0,2,0}, {0,2,2}, {0,2,4}, {0,2,6}, {0,2,8}};
            auto const* layout = (shape == "join" || shape == "mirror") ? join :
                                 shape == "split" ? split : shape == "chain" ? chain : nullptr;
            if (!layout || count >= (layout == join ? 3u : 5u))
                throw std::runtime_error("Unexpected alias placement");
            auto span = layout[count];
            if (option("CASCADED_GS_LAYOUT") == "independent") span.offset = high;
            if (!alignment || unit % alignment || bytes != unit * span.length ||
                first != span.start || last != first + 1)
                throw std::runtime_error("Unsafe alias requirement or lifetime");
            auto end = span.offset + span.length;
            for (unsigned i = 0; i < count; ++i)
            {
                auto const& prior = placed[i];
                if (prior.start + 1 >= first && prior.offset < end && span.offset < prior.offset + prior.length)
                    throw std::runtime_error("Simultaneous alias users");
            }
            placed[count++] = span;
            if (end > high) high = end;
            return unit * span.offset;
        }

        uint64_t finish() const
        {
            auto const shape = option("CASCADED_GS_SHAPE");
            if (count != (shape == "join" || shape == "mirror" ? 3u : 5u))
                throw std::runtime_error("Incomplete alias layout");
            return unit * high;
        }

    private:
        struct Span { unsigned offset, length, start; };
        static constexpr uint64_t unit = 65536;
        std::array<Span, 5> placed{};
        unsigned count = 0, high = 0;
    };
}
#endif
