#pragma once
#include "GraphSubmission.h"

// Optional backend-local trace for dependency tests. Identities are borrowed
// for correlation only. The collector must never dereference them or reenter.
namespace graph_dependency
{
    using graphics_backend::GPUCompletionSet;
    using graphics_backend::GPUResourceAccess;
    enum class Kind { Signal, Wait, Publish };
    struct Event
    {
        Kind kind;
        GPUResourceAccess const* resource;
        EGPUQueueType queue;
        EGPUQueueType producer;
        uint64_t value;
    };
    using Sink = void (*)(Event const&) noexcept;
    using Install = void (*)(Sink);
    inline thread_local Sink sink = nullptr;

    inline void Signal(EGPUQueueType queue, uint64_t value) noexcept
    {
        if (sink) sink({Kind::Signal, nullptr, queue, queue, value});
    }

    inline void Wait(EGPUQueueType queue, EGPUQueueType producer, uint64_t value) noexcept
    {
        if (sink) sink({Kind::Wait, nullptr, queue, producer, value});
    }

    inline void Publish(GPUResourceAccess const* resource, GPUCompletionSet const& points) noexcept
    {
        if (!sink) return;
        for (auto queue : {EGPUQueueType::eDirect, EGPUQueueType::eCompute, EGPUQueueType::eCopy})
            if (auto value = points.Value(queue))
                sink({Kind::Publish, resource, queue, queue, value});
    }
}

#define GRAPH_DEPENDENCY_PROBE_EXPORT() \
    extern "C" __declspec(dllexport) void InstallGraphDependencyProbe(graph_dependency::Sink callback) \
    { graph_dependency::sink = callback; }
