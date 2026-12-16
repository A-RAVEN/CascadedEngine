#pragma once
#include <cstdint>
#include <atomic>
#include <span>
#include <string_view>

namespace caprof
{
    using MarkerId = uint64_t;
    using Token = uint64_t;
    struct Marker
    {
        const char* name;
        const char* category = "";
        const char* function = "";
        const char* file = "";
        uint32_t line = 0;
    };
    enum Capability : uint32_t { Zones = 1, Marks = 2, Counters = 4, Threads = 8, Frames = 16, Async = 32 };
    struct IBackend
    {
        virtual ~IBackend() = default;
        virtual std::string_view Name() const noexcept = 0;
        virtual uint32_t Capabilities() const noexcept = 0;
        // Text is owned by the runtime until the next successful Start.
        virtual bool Register(MarkerId id, const Marker& marker) noexcept = 0;
        virtual bool Begin(MarkerId id) noexcept = 0;
        virtual void End() noexcept = 0;
        virtual void Mark(MarkerId id) noexcept {}
        virtual void Counter(MarkerId id, double value) noexcept {}
        virtual void ThreadName(const char* name) noexcept {}
        virtual void FrameMark(MarkerId id) noexcept {}
        virtual bool BeginAsync(MarkerId id, Token activity) noexcept { return false; }
        virtual void EndAsync(Token activity) noexcept {}
    };

    using StateCallback = void(*)(void* context, uint32_t generation, uint32_t capabilities);
    struct IRuntime
    {
        // The admission word belongs to the host. Disabled sites only need an atomic load.
        const std::atomic<uint64_t>& admission;
        explicit IRuntime(const std::atomic<uint64_t>& state) noexcept : admission(state) {}
        virtual ~IRuntime() = default;
        // Host control calls are serialized. Empty name selects no backend.
        virtual bool Start(std::string_view name, std::span<IBackend* const> choices) = 0;
        virtual void Stop() = 0;
        virtual uint32_t Drain(uint32_t timeoutMs) = 0; // remaining active operations
        virtual bool Observe(StateCallback callback, void* context) = 0; // nullptr unregisters
        uint32_t Generation() const noexcept { return uint32_t(admission.load(std::memory_order_acquire) >> 32); }
        virtual uint32_t Capabilities() const noexcept = 0;
        virtual MarkerId RegisterMarker(const Marker& marker) = 0;
        virtual Token BeginScope(MarkerId id) = 0;
        virtual bool EndScope(Token token) = 0;
        virtual void Mark(MarkerId id) = 0;
        virtual void Counter(MarkerId id, double value) = 0;
        virtual void ThreadName(const char* name) = 0;
        virtual void FrameMark(MarkerId id) = 0;
        virtual Token BeginAsync(MarkerId id) = 0;
        virtual bool EndAsync(Token token) = 0;
    };
}
