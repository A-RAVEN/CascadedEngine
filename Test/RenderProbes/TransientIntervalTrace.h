#pragma once

#include "GpuSyncTrace.h"

// Report the allocator's real actions. A virtual reservation can precede
// allocation of any native memory and can end before a GPU graph is submitted.
#ifdef CA_SHADER_LIFETIME_PROBES
namespace transient_interval_trace
{
    inline bool enabled() noexcept
    {
        static bool const active = [] {
            auto const* value = std::getenv("CASCADED_TRANSIENT_INTERVALS");
            return value && value[0] == '1' && value[1] == '\0';
        }();
        return active && gs_trace::enabled();
    }
}
#define IV_EVENT(...) do { if (transient_interval_trace::enabled()) gs_trace::emit(__VA_ARGS__); } while (false)
#else
#define IV_EVENT(...) ((void)0)
#endif
