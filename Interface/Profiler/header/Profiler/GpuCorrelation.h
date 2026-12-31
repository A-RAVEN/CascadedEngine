#pragma once

#include <Profiler/BuiltinHost.h>
#include <Profiler/Profiler.h>
#include <CRenderBackend.h>
#include <GPUTiming.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace caprof
{
    /// Execution-level correlation handle returned alongside explicit ExecuteGraphTimed (P5 D2).
    /// Keyed by anti-reuse composite identity (sessionId, backendInstanceId, backendGeneration, submissionId);
    /// NEVER relies on GPUGraph pointer address, pass name, tick, or frame context.
    struct GpuCorrelationToken
    {
        uint64_t sessionId = 0;
        uint64_t correlationId = 0;
        uint64_t backendInstanceId = 0;
        uint32_t backendGeneration = 0;
        uint32_t threadOsId = 0;
        uint64_t cpuRequestNs = 0;
        uint64_t cpuSubmitReturnNs = 0;
        std::string backendName;
        bool capabilitiesSupported = true;
    };

    class GpuTimingCorrelator
    {
    public:
        static uint64_t NowQpcNs() noexcept
        {
#if defined(_WIN32)
            LARGE_INTEGER freq{};
            LARGE_INTEGER counter{};
            ::QueryPerformanceFrequency(&freq);
            ::QueryPerformanceCounter(&counter);
            uint64_t const hz = freq.QuadPart > 0 ? static_cast<uint64_t>(freq.QuadPart) : 10000000ull;
            uint64_t const ticks = counter.QuadPart > 0 ? static_cast<uint64_t>(counter.QuadPart) : 0ull;
            uint64_t const sec = ticks / hz;
            uint64_t const rem = ticks % hz;
            return sec * 1000000000ull + (rem * 1000000000ull) / hz;
#else
            return 0ull;
#endif
        }

        static uint64_t NextCorrelationId() noexcept
        {
            static std::atomic<uint64_t> s_nextId{ 1ull };
            return s_nextId.fetch_add(1ull, std::memory_order_relaxed);
        }

        static uint32_t ToWireQueueType(EGPUQueueType q) noexcept
        {
            switch (q)
            {
            case EGPUQueueType::eDirect: return 1u;
            case EGPUQueueType::eCompute: return 2u;
            case EGPUQueueType::eCopy: return 3u;
            default: return 0u;
            }
        }

        /// Samples and records CPU<->GPU clock calibration for Direct & Compute queues into the active session.
        /// Never fabricates calibration if hardware/driver reports unavailable.
        static uint32_t RecordCalibrationSample(
            BuiltinProfilerHost& host,
            uint64_t targetSessionId,
            graphics_backend::GPUBackendIdentity const& identity,
            graphics_backend::GPUClockCalibrationSample const& sample)
        {
            CAProfilerGpuCalibrationInput wire{};
            wire.structSize = sizeof(wire);
            wire.backendGeneration = identity.generation;
            wire.sessionId = targetSessionId;
            wire.backendInstanceId = identity.instanceId;
            wire.queueType = ToWireQueueType(sample.queue);
            wire.valid = sample.valid ? 1u : 0u;
            wire.cpuTimestampNs = sample.cpuTimestampNs;
            wire.gpuTimestampNs = sample.gpuTimestampNs;
            wire.maxDeviationNs = sample.maxDeviationNs;
            wire.validRangeBeginCpuNs = sample.validRangeBeginCpuNs;
            wire.validRangeEndCpuNs = sample.validRangeEndCpuNs;
            wire.backendNameUtf8 = identity.backendName.c_str();
            wire.backendNameLen = static_cast<uint32_t>(identity.backendName.size());
            wire.unavailableReasonUtf8 = sample.unavailableReason.c_str();
            wire.unavailableReasonLen = static_cast<uint32_t>(sample.unavailableReason.size());
            return host.SubmitGpuCalibration(targetSessionId, wire);
        }

        static void SampleBackendCalibrations(
            BuiltinProfilerHost& host,
            graphics_backend::CRenderBackend& backend)
        {
            uint64_t const sid = host.ActiveSessionId();
            if (sid == 0) return;
            auto const identity = backend.GetBackendIdentity();
            for (EGPUQueueType q : {
                     EGPUQueueType::eDirect,
                     EGPUQueueType::eCompute })
            {
                auto const sample = backend.SampleClockCalibration(q);
                RecordCalibrationSample(host, sid, identity, sample);
            }
        }

        /// Executes an explicit timed graph, returning ownership of IGPUGraphTiming to the caller
        /// and filling outToken for subsequent SubmitCompletedTiming() correlation.
        /// If ExecuteGraphTimed fails (returns nullptr), immediately records Unavailable/Failed status.
        static std::unique_ptr<graphics_backend::IGPUGraphTiming> ExecuteGraphTimedCorrelated(
            BuiltinProfilerHost& host,
            graphics_backend::CRenderBackend& backend,
            graphics_backend::TaskScheduler* scheduler,
            castl::shared_ptr<graphics_backend::GPUGraph> const& graph,
            GpuCorrelationToken& outToken)
        {
            outToken = {};
            uint64_t const sid = host.ActiveSessionId();
            auto const identity = backend.GetBackendIdentity();
            outToken.sessionId = sid;
            outToken.correlationId = NextCorrelationId();
            outToken.backendInstanceId = identity.instanceId;
            outToken.backendGeneration = identity.generation;
            outToken.backendName = std::string(identity.backendName.c_str(), identity.backendName.size());
#if defined(_WIN32)
            outToken.threadOsId = static_cast<uint32_t>(::GetCurrentThreadId());
#endif
            bool const directCap = backend.GetTimingCapabilities(EGPUQueueType::eDirect).passTimestamps;
            bool const computeCap = backend.GetTimingCapabilities(EGPUQueueType::eCompute).passTimestamps;
            outToken.capabilitiesSupported = directCap || computeCap;

            outToken.cpuRequestNs = NowQpcNs();
            std::unique_ptr<graphics_backend::IGPUGraphTiming> timing;
            {
                CA_PROFILE_SCOPE("GPU.ExecuteGraphTimed");
                timing = backend.ExecuteGraphTimed(scheduler, graph);
            }
            outToken.cpuSubmitReturnNs = NowQpcNs();

            if (!timing && sid != 0)
            {
                CAProfilerGpuExecutionInput wire{};
                wire.structSize = sizeof(wire);
                wire.backendGeneration = outToken.backendGeneration;
                wire.sessionId = outToken.sessionId;
                wire.correlationId = outToken.correlationId;
                wire.backendInstanceId = outToken.backendInstanceId;
                wire.submissionId = 0ull;
                wire.cpuRequestNs = outToken.cpuRequestNs;
                wire.cpuSubmitReturnNs = outToken.cpuSubmitReturnNs;
                wire.cpuWaitBeginNs = outToken.cpuSubmitReturnNs;
                wire.cpuWaitEndNs = outToken.cpuSubmitReturnNs;
                wire.status = outToken.capabilitiesSupported
                    ? kCAProfilerGpuStatusFailed
                    : kCAProfilerGpuStatusUnavailable;
                wire.threadOsId = outToken.threadOsId;
                wire.backendNameUtf8 = outToken.backendName.c_str();
                wire.backendNameLen = static_cast<uint32_t>(outToken.backendName.size());
                const char* detail = outToken.capabilitiesSupported
                    ? "execute_graph_timed_returned_null"
                    : "timing_capabilities_unavailable";
                wire.statusDetailUtf8 = detail;
                wire.statusDetailLen = static_cast<uint32_t>(std::strlen(detail));
                host.SubmitGpuExecution(outToken.sessionId, wire);
            }
            return timing;
        }

        /// Waits on caller-owned timing object (if needed), deep-copies Passes() into Profiler_Builtin's
        /// bounded buffer via the host gate, and NEVER retains the timing pointer.
        static uint32_t SubmitCompletedTiming(
            BuiltinProfilerHost& host,
            GpuCorrelationToken const& token,
            graphics_backend::IGPUGraphTiming* timing)
        {
            uint64_t const waitBeginNs = NowQpcNs();
            if (timing)
            {
                CA_PROFILE_SCOPE("GPU.WaitTiming");
                timing->Wait();
            }
            uint64_t const waitEndNs = NowQpcNs();

            CAProfilerGpuExecutionInput wire{};
            wire.structSize = sizeof(wire);
            wire.backendGeneration = token.backendGeneration;
            wire.sessionId = token.sessionId;
            wire.correlationId = token.correlationId;
            wire.backendInstanceId = token.backendInstanceId;
            wire.cpuRequestNs = token.cpuRequestNs;
            wire.cpuSubmitReturnNs = token.cpuSubmitReturnNs;
            wire.cpuWaitBeginNs = waitBeginNs;
            wire.cpuWaitEndNs = waitEndNs;
            wire.threadOsId = token.threadOsId;
            wire.backendNameUtf8 = token.backendName.c_str();
            wire.backendNameLen = static_cast<uint32_t>(token.backendName.size());

            if (!timing)
            {
                wire.submissionId = 0ull;
                wire.status = token.capabilitiesSupported
                    ? kCAProfilerGpuStatusFailed
                    : kCAProfilerGpuStatusUnavailable;
                const char* detail = token.capabilitiesSupported
                    ? "null_timing_object"
                    : "timing_capabilities_unavailable";
                wire.statusDetailUtf8 = detail;
                wire.statusDetailLen = static_cast<uint32_t>(std::strlen(detail));
                return host.SubmitGpuExecution(token.sessionId, wire);
            }

            wire.submissionId = timing->SubmissionID();
            auto const passes = timing->Passes();
            if (!timing->IsReady())
            {
                wire.status = kCAProfilerGpuStatusFailed;
                const char* detail = "timing_not_ready_after_wait";
                wire.statusDetailUtf8 = detail;
                wire.statusDetailLen = static_cast<uint32_t>(std::strlen(detail));
                return host.SubmitGpuExecution(token.sessionId, wire);
            }

            std::vector<CAProfilerGpuPassInput> passInputs;
            passInputs.reserve(passes.size());
            for (auto const& p : passes)
            {
                CAProfilerGpuPassInput pi{};
                pi.passType = (p.passType == graphics_backend::EGPUTimedPassType::eCompute) ? 1u : 0u;
                pi.originalPassIndex = p.passIndex;
                pi.queueType = ToWireQueueType(p.queue);
                pi.gpuBeginNs = p.beginNs;
                pi.gpuEndNs = p.endNs;
                pi.nameUtf8 = p.name.c_str();
                pi.nameLen = static_cast<uint32_t>(p.name.size());
                passInputs.push_back(pi);
            }
            wire.status = kCAProfilerGpuStatusOk;
            wire.passCount = static_cast<uint32_t>(passInputs.size());
            wire.passes = passInputs.empty() ? nullptr : passInputs.data();
            return host.SubmitGpuExecution(token.sessionId, wire);
        }
    };
} // namespace caprof
