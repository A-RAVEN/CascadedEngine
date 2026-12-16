#pragma once
#include <Profiler/Profiler.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <thread>

// Isolated GPUBackendTester oracle. Keep only the named test events and actual nesting.
struct ManagedRecorder final : caprof::IBackend
{
    std::array<caprof::Marker, 8192> descriptors{};
    static inline thread_local caprof::MarkerId stack[256];
    static inline thread_local unsigned depth = 0;
    bool stopInside = std::getenv("CASCADED_MANAGED_PROFILE_STOP") != nullptr;

    std::string_view Name() const noexcept override { return "Record"; }
    uint32_t Capabilities() const noexcept override
    {
        return caprof::Zones | caprof::Counters | caprof::Marks | caprof::Async;
    }
    bool Register(caprof::MarkerId id, const caprof::Marker& m) noexcept override
    {
        descriptors[uint32_t(id) - 1] = m;
        return true;
    }
    void Write(char kind, caprof::MarkerId id, double value = 0) noexcept
    {
        auto& m = descriptors[uint32_t(id) - 1];
        std::string_view name(m.name);
        if (name.starts_with("Managed.") || name == "Native.CreateResource")
            std::fprintf(stderr, "[profile-event] %c %u %u %u %s %.12g %lu\n", kind, depth, uint32_t(id), m.line, m.name, value, GetCurrentThreadId());
    }
    bool Begin(caprof::MarkerId id) noexcept override
    {
        Write('+', id);
        stack[depth++] = id;
        if (stopInside && std::string_view(descriptors[uint32_t(id) - 1].name) == "Managed.Callback")
        {
            // The control thread may stop admission while this callback owns a lease.
            std::thread control([] { caprof::Get()->Stop(); });
            control.join();
        }
        return true;
    }
    void End() noexcept override { --depth; Write('-', stack[depth]); }
    void Mark(caprof::MarkerId id) noexcept override { Write('M', id); }
    void Counter(caprof::MarkerId id, double value) noexcept override { Write('C', id, value); }
    bool BeginAsync(caprof::MarkerId id, caprof::Token) noexcept override { Write('A', id); return true; }
};
