#pragma once

#include <Profiler/Backend.h>
#include <Profiler/BuiltinApi.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace caprof
{
    /// Host-side RAII loader/unloader for the independent Profiler_Builtin.dll module (P4 D1).
    /// Enforces strict stop -> Drain(timeoutMs) -> seal/write -> DestroySession -> FreeLibrary ordering.
    /// If Drain returns > 0 (timed out), ownership is retained safely (never frees the DLL while workers may reference it).
    class BuiltinProfilerHost
    {
    public:
        BuiltinProfilerHost() = default;
        ~BuiltinProfilerHost()
        {
            // Never unload if a prior drain timed out; otherwise attempt clean stop/unload.
            if (m_active && m_runtime)
            {
                std::string ignoredErr;
                CAProfilerBuiltinStats ignoredStats{};
                StopAndUnload("", 2000u, &ignoredStats, ignoredErr);
            }
        }

        BuiltinProfilerHost(const BuiltinProfilerHost&) = delete;
        BuiltinProfilerHost& operator=(const BuiltinProfilerHost&) = delete;

        static std::filesystem::path DefaultDllPath(const std::filesystem::path& exeDir)
        {
            return exeDir / L"Profiler_Builtin.dll";
        }

        static bool IsDllAvailable(const std::filesystem::path& dllPath)
        {
            std::error_code ec;
            return std::filesystem::is_regular_file(dllPath, ec);
        }

        bool IsActive() const noexcept
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_active;
        }

        bool HasRetainedTimeoutSession() const noexcept
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_retainedTimedOut;
        }

        uint64_t ActiveSessionId() const noexcept
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_active ? m_sessionId : 0ull;
        }

        bool Start(
            IRuntime* runtime,
            const std::filesystem::path& dllPath,
            const CAProfilerBuiltinBudget* budget,
            std::string& outError)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            outError.clear();
            if (!runtime)
            {
                outError = "ProfilerRuntime is null";
                return false;
            }
            if (m_active)
            {
                outError = "Built-in profiler session is already active";
                return false;
            }
            if (m_retainedTimedOut)
            {
                outError = "Previous profiler session timed out during Drain; module ownership retained until process exit";
                return false;
            }
#if defined(_WIN32)
            std::error_code ec;
            if (!std::filesystem::is_regular_file(dllPath, ec))
            {
                auto u8 = dllPath.u8string();
                outError = "Profiler_Builtin.dll not found: " + std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
                return false;
            }
            HMODULE mod = ::LoadLibraryW(dllPath.c_str());
            if (!mod)
            {
                outError = "LoadLibraryW failed for Profiler_Builtin.dll (Win32 error " +
                           std::to_string(::GetLastError()) + ")";
                return false;
            }
            auto getApi = reinterpret_cast<PFN_CAProfilerBuiltin_GetApi>(
                ::GetProcAddress(mod, "CAProfilerBuiltin_GetApi"));
            if (!getApi)
            {
                ::FreeLibrary(mod);
                outError = "Profiler_Builtin.dll missing export CAProfilerBuiltin_GetApi";
                return false;
            }
            CAProfilerBuiltinApi api{};
            api.structSize = sizeof(api);
            if (getApi(kCAProfilerBuiltinAbiVersion, &api) == 0 ||
                api.abiVersion != kCAProfilerBuiltinAbiVersion ||
                !api.CreateSession || !api.DestroySession || !api.GetBackend ||
                !api.SealAndWriteFile || !api.GetStatus)
            {
                ::FreeLibrary(mod);
                outError = "Profiler_Builtin.dll ABI version mismatch or incomplete API table";
                return false;
            }

            CAProfilerBuiltinBudget effectiveBudget{};
            if (budget)
            {
                effectiveBudget = *budget;
            }
            effectiveBudget.structSize = sizeof(effectiveBudget);
            if (effectiveBudget.maxBytes == 0) effectiveBudget.maxBytes = 16ull * 1024ull * 1024ull;
            if (effectiveBudget.maxThreads == 0) effectiveBudget.maxThreads = 64u;
            if (effectiveBudget.maxStackDepth == 0) effectiveBudget.maxStackDepth = 128u;
            if (effectiveBudget.maxMarkers == 0) effectiveBudget.maxMarkers = 8192u;
            if (effectiveBudget.maxAsyncActivities == 0) effectiveBudget.maxAsyncActivities = 4096u;

            CAProfilerBuiltinSession session = api.CreateSession(&effectiveBudget);
            if (!session)
            {
                ::FreeLibrary(mod);
                outError = "Profiler_Builtin CreateSession failed";
                return false;
            }
            auto* backend = static_cast<IBackend*>(api.GetBackend(session));
            if (!backend)
            {
                api.DestroySession(session);
                ::FreeLibrary(mod);
                outError = "Profiler_Builtin GetBackend returned null";
                return false;
            }
            IBackend* choices[] = { backend };
            if (!runtime->Start("builtin", std::span<IBackend* const>(choices, 1)))
            {
                api.DestroySession(session);
                ::FreeLibrary(mod);
                outError = "ProfilerRuntime::Start(\"builtin\") rejected (another backend active?)";
                return false;
            }

            CAProfilerBuiltinStats initStats{};
            initStats.structSize = sizeof(initStats);
            api.GetStatus(session, &initStats);

            m_module = mod;
            m_api = api;
            m_session = session;
            m_runtime = runtime;
            m_sessionId = initStats.sessionId;
            m_active = true;
            return true;
#else
            (void)dllPath;
            (void)budget;
            outError = "Dynamic BuiltinProfilerHost is only supported on Win32";
            return false;
#endif
        }

        /// Immediately closes profiler admission without waiting for Drain (safe inside frame callbacks).
        void RequestStopAdmissionOnly()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_active && m_runtime)
            {
                m_runtime->Stop();
            }
        }

        bool QueryLiveStats(CAProfilerBuiltinStats& outStats) const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            outStats = {};
            outStats.structSize = sizeof(outStats);
            if (!m_session || !m_api.GetStatus) return false;
            return m_api.GetStatus(m_session, &outStats) != 0;
        }

        /// Executes strict Stop -> Drain(timeoutMs) -> optional SealAndWriteFile -> Destroy -> FreeLibrary.
        /// Returns true if drained cleanly (and unloaded) and write (if outputPath non-empty) succeeded.
        /// If Drain times out (remaining > 0), retains session & DLL ownership safely and returns false.
        bool StopAndUnload(
            const std::string& utf8OutputPath,
            uint32_t drainTimeoutMs,
            CAProfilerBuiltinStats* outStats,
            std::string& outError)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            outError.clear();
            if (!m_active || !m_runtime || !m_session)
            {
                outError = "No active built-in profiler session";
                return false;
            }

            m_runtime->Stop();
            uint32_t const remaining = m_runtime->Drain(drainTimeoutMs);
            bool const drainedCleanly = (remaining == 0u);

            CAProfilerBuiltinStats stats{};
            stats.structSize = sizeof(stats);
            bool writeOk = true;
            if (!utf8OutputPath.empty())
            {
                char errBuf[512]{};
                int32_t const rc = m_api.SealAndWriteFile(
                    m_session,
                    utf8OutputPath.c_str(),
                    drainedCleanly ? 1u : 0u,
                    remaining,
                    &stats,
                    errBuf,
                    static_cast<uint32_t>(sizeof(errBuf)));
                if (rc == 0)
                {
                    writeOk = false;
                    outError = errBuf[0] ? std::string(errBuf) : "SealAndWriteFile failed";
                }
            }
            else
            {
                m_api.GetStatus(m_session, &stats);
                stats.drainedCleanly = drainedCleanly ? 1u : 0u;
                stats.outstandingAtStop = remaining;
            }

            if (outStats) *outStats = stats;

            if (!drainedCleanly)
            {
                // Safety rule (P4 D1): NEVER destroy session or FreeLibrary while workers still hold leases!
                RecordStoppedSessionLocked(m_sessionId);
                m_active = false;
                m_retainedTimedOut = true;
                if (outError.empty())
                {
                    outError = "Profiler drain timed out with " + std::to_string(remaining) +
                               " outstanding operation(s); retaining module ownership safely";
                }
                return false;
            }

            RecordStoppedSessionLocked(m_sessionId);
            m_api.DestroySession(m_session);
            m_session = nullptr;
            m_sessionId = 0;
            m_runtime = nullptr;
            m_active = false;
            m_api = {};
#if defined(_WIN32)
            if (m_module)
            {
                ::FreeLibrary(m_module);
                m_module = nullptr;
            }
#endif
            return writeOk;
        }

        struct HostGpuRejectionCounts
        {
            uint64_t lateAfterSessionStop = 0;
            uint64_t crossSession = 0;
        };

        HostGpuRejectionCounts HostGpuRejections() const noexcept
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return HostGpuRejectionCounts{ m_hostLateAfterSessionStop, m_hostCrossSession };
        }

        /// Host-gated GPU execution submission (P5 D2):
        /// Verifies targetSessionId == activeSessionId && dllLoaded BEFORE touching any DLL pointer.
        /// Submissions arriving after stop/unload or from another session are rejected and accounted
        /// safely on the host side without ever invoking an unloaded DLL function pointer.
        uint32_t SubmitGpuExecution(uint64_t targetSessionId, const CAProfilerGpuExecutionInput& input)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_active || !m_session || !m_api.GetGpuExtension)
            {
                if (targetSessionId == 0)
                {
                    return kCAProfilerGpuStatusUnavailable;
                }
                if (input.sessionId != targetSessionId)
                {
                    ++m_hostCrossSession;
                    return kCAProfilerGpuStatusCrossSession;
                }
                if (WasSessionStoppedByThisHostLocked(targetSessionId))
                {
                    ++m_hostLateAfterSessionStop;
                    return kCAProfilerGpuStatusLateAfterSessionStop;
                }
                ++m_hostCrossSession;
                return kCAProfilerGpuStatusCrossSession;
            }
            const CAProfilerGpuExtensionV1* ext = m_api.GetGpuExtension(kCAProfilerGpuExtensionVersion);
            if (!ext || !ext->RecordExecution)
            {
                return kCAProfilerGpuStatusUnavailable;
            }
            if (targetSessionId == 0 || targetSessionId != m_sessionId || input.sessionId != m_sessionId)
            {
                ++m_hostCrossSession;
                if (ext->RecordForeignRejection)
                {
                    ext->RecordForeignRejection(m_session, kCAProfilerGpuStatusCrossSession);
                }
                return kCAProfilerGpuStatusCrossSession;
            }
            return ext->RecordExecution(m_session, &input);
        }

        /// Host-gated GPU clock calibration submission (P5 D2).
        uint32_t SubmitGpuCalibration(uint64_t targetSessionId, const CAProfilerGpuCalibrationInput& input)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_active || !m_session || !m_api.GetGpuExtension)
            {
                if (targetSessionId == 0)
                {
                    return kCAProfilerGpuStatusUnavailable;
                }
                if (input.sessionId != targetSessionId)
                {
                    ++m_hostCrossSession;
                    return kCAProfilerGpuStatusCrossSession;
                }
                if (WasSessionStoppedByThisHostLocked(targetSessionId))
                {
                    ++m_hostLateAfterSessionStop;
                    return kCAProfilerGpuStatusLateAfterSessionStop;
                }
                ++m_hostCrossSession;
                return kCAProfilerGpuStatusCrossSession;
            }
            const CAProfilerGpuExtensionV1* ext = m_api.GetGpuExtension(kCAProfilerGpuExtensionVersion);
            if (!ext || !ext->RecordCalibration)
            {
                return kCAProfilerGpuStatusUnavailable;
            }
            if (targetSessionId == 0 || targetSessionId != m_sessionId || input.sessionId != m_sessionId)
            {
                ++m_hostCrossSession;
                if (ext->RecordForeignRejection)
                {
                    ext->RecordForeignRejection(m_session, kCAProfilerGpuStatusCrossSession);
                }
                return kCAProfilerGpuStatusCrossSession;
            }
            return ext->RecordCalibration(m_session, &input);
        }

        bool QueryLiveGpuStats(CAProfilerGpuStats& outStats) const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            outStats = {};
            outStats.structSize = sizeof(outStats);
            if (!m_active || !m_session || !m_api.GetGpuExtension) return false;
            const CAProfilerGpuExtensionV1* ext = m_api.GetGpuExtension(kCAProfilerGpuExtensionVersion);
            if (!ext || !ext->GetGpuStats) return false;
            return ext->GetGpuStats(m_session, &outStats) != 0;
        }

        // Exposed for P5 host-gated GPU extension access while session is loaded & active.
        const CAProfilerGpuExtensionV1* QueryGpuExtensionLocked(uint32_t extVersion, CAProfilerBuiltinSession& outSession) const
        {
            if (!m_active || !m_session || !m_api.GetGpuExtension) return nullptr;
            outSession = m_session;
            return m_api.GetGpuExtension(extVersion);
        }

        std::mutex& Mutex() const noexcept { return m_mutex; }

    private:
        void RecordStoppedSessionLocked(uint64_t sid)
        {
            if (sid == 0) return;
            if (m_stoppedSessionIds.size() >= 64u)
            {
                m_stoppedSessionIds.erase(m_stoppedSessionIds.begin());
            }
            m_stoppedSessionIds.push_back(sid);
        }

        bool WasSessionStoppedByThisHostLocked(uint64_t sid) const noexcept
        {
            for (uint64_t s : m_stoppedSessionIds)
            {
                if (s == sid) return true;
            }
            return false;
        }

        mutable std::mutex m_mutex;
#if defined(_WIN32)
        HMODULE m_module = nullptr;
#endif
        CAProfilerBuiltinApi m_api{};
        CAProfilerBuiltinSession m_session = nullptr;
        IRuntime* m_runtime = nullptr;
        uint64_t m_sessionId = 0;
        std::vector<uint64_t> m_stoppedSessionIds;
        uint64_t m_hostLateAfterSessionStop = 0;
        uint64_t m_hostCrossSession = 0;
        bool m_active = false;
        bool m_retainedTimedOut = false;
    };
} // namespace caprof
