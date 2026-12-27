#pragma once

#ifdef CA_SHADER_LIFETIME_PROBES
#include <GpuSyncTrace.h>
#include <TransientIntervalTrace.h>
#include <GraphDependencyProbe.h>
#include <GraphCacheBudget.h>

namespace graphics_backend::cache_budget
{
	Reading Observe(unsigned domain, Reading native) noexcept;
}

#define CA_GRAPH_DEPENDENCY_SIGNAL(queue, value) graph_dependency::Signal((queue), (value))
#define CA_GRAPH_DEPENDENCY_WAIT(queue, producer, value) graph_dependency::Wait((queue), (producer), (value))
#define CA_GRAPH_DEPENDENCY_PUBLISH(resource, points) graph_dependency::Publish((resource), (points))
#define CA_CACHE_BUDGET_OBSERVE(domain, native) graphics_backend::cache_budget::Observe((domain), (native))
#else
#define GS_EVENT(...) ((void)0)
#define GS_BEGIN(...) ((void)0)
#define GS_NON_GRAPH_SCOPE() ((void)0)
#define IV_EVENT(...) ((void)0)
#define GRAPH_DEPENDENCY_PROBE_EXPORT()
#define CA_GRAPH_DEPENDENCY_SIGNAL(queue, value) ((void)0)
#define CA_GRAPH_DEPENDENCY_WAIT(queue, producer, value) ((void)0)
#define CA_GRAPH_DEPENDENCY_PUBLISH(resource, points) ((void)0)
#define CA_CACHE_BUDGET_OBSERVE(domain, native) ((void)(domain), (native))
#endif
