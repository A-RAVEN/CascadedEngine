#include <Profiler/Backend.h>
#include <Profiler/BuiltinApi.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace
{
    constexpr uint16_t kCapfMajor = 1u;
    constexpr uint16_t kCapfMinor = 1u;

    enum CapfSectionType : uint32_t
    {
        kSecThreads = 1u,
        kSecMarkers = 2u,
        kSecZones = 3u,
        kSecMarks = 4u,
        kSecCounters = 5u,
        kSecAsync = 6u,
        kSecLossAndMeta = 7u,
        kSecGpuExecutions = 8u,
        kSecGpuPasses = 9u,
        kSecGpuCalibrations = 10u,
        kSecGpuStats = 11u,
    };

    constexpr uint32_t kZoneFlagIncompleteParent = 1u << 0;
    constexpr uint32_t kAsyncFlagCompleted = 1u << 0;

    std::atomic<uint64_t> g_nextSessionId{1ull};

    // Strictly POD thread-local binding (ZERO C++ destructor!) so FreeLibrary(Profiler_Builtin.dll)
    // is 100% safe even if worker threads exit later after the DLL has been unloaded.
    thread_local uint64_t t_boundSessionId = 0ull;
    thread_local uint32_t t_boundThreadSlot = UINT32_MAX;

    uint64_t QueryQpcFreq() noexcept
    {
        LARGE_INTEGER freq{};
        ::QueryPerformanceFrequency(&freq);
        return freq.QuadPart > 0 ? static_cast<uint64_t>(freq.QuadPart) : 10000000ull;
    }

    uint64_t QueryQpcNowNs(uint64_t freq) noexcept
    {
        LARGE_INTEGER counter{};
        ::QueryPerformanceCounter(&counter);
        uint64_t const ticks = counter.QuadPart > 0 ? static_cast<uint64_t>(counter.QuadPart) : 0ull;
        uint64_t const sec = ticks / freq;
        uint64_t const rem = ticks % freq;
        return sec * 1000000000ull + (rem * 1000000000ull) / freq;
    }

    std::wstring Utf8ToWide(const char* text)
    {
        if (!text || !*text) return {};
        int const len = ::MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
        if (len <= 1) return {};
        std::wstring out(static_cast<size_t>(len - 1), L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), len);
        return out;
    }

    void CopyError(char* dst, uint32_t cap, const std::string& msg) noexcept
    {
        if (!dst || cap == 0) return;
        size_t const n = std::min<size_t>(msg.size(), cap - 1);
        if (n > 0) std::memcpy(dst, msg.data(), n);
        dst[n] = '\0';
    }

    struct ActiveFrame
    {
        uint64_t eventId;
        uint64_t parentEventId;
        uint64_t markerId;
        uint64_t beginNs;
        uint64_t seq;
        uint32_t flags;
        uint32_t reserved;
    };

    struct ZoneRecord
    {
        uint64_t eventId;
        uint64_t parentEventId;
        uint64_t markerId;
        uint64_t beginNs;
        uint64_t endNs;
        uint64_t seq;
        uint32_t threadIndex;
        uint32_t flags;
    };
    static_assert(sizeof(ZoneRecord) == 56);

    struct MarkRecord
    {
        uint64_t markerId;
        uint64_t timestampNs;
        uint32_t threadIndex;
        uint32_t flags;
    };
    static_assert(sizeof(MarkRecord) == 24);

    struct CounterRecord
    {
        uint64_t markerId;
        uint64_t timestampNs;
        double value;
        uint32_t threadIndex;
        uint32_t flags;
    };
    static_assert(sizeof(CounterRecord) == 32);

    struct AsyncEntry
    {
        std::atomic<uint8_t> state{0}; // 0=unused, 1=open, 2=closed
        uint32_t beginThread = UINT32_MAX;
        uint32_t endThread = UINT32_MAX;
        uint32_t flags = 0;
        uint64_t activityId = 0;
        uint64_t markerId = 0;
        uint64_t beginNs = 0;
        uint64_t endNs = 0;
    };

    struct AsyncLookupSlot
    {
        std::atomic<uint64_t> token{0};
        uint32_t entryIndex = 0;
    };

    struct MarkerEntry
    {
        uint64_t markerId = 0;
        uint32_t line = 0;
        uint32_t nameOff = 0;
        uint16_t nameLen = 0;
        uint32_t catOff = 0;
        uint16_t catLen = 0;
        uint32_t funcOff = 0;
        uint16_t funcLen = 0;
        uint32_t fileOff = 0;
        uint16_t fileLen = 0;
    };

    struct GpuExecutionEntry
    {
        uint64_t sessionId = 0;
        uint64_t correlationId = 0;
        uint64_t backendInstanceId = 0;
        uint64_t submissionId = 0;
        uint64_t cpuRequestNs = 0;
        uint64_t cpuSubmitReturnNs = 0;
        uint64_t cpuWaitBeginNs = 0;
        uint64_t cpuWaitEndNs = 0;
        uint32_t backendGeneration = 0;
        uint32_t status = 0;
        uint32_t threadOsId = 0;
        uint32_t firstPassIndex = 0;
        uint32_t passCount = 0;
        uint32_t backendNameOff = 0;
        uint32_t backendNameLen = 0;
        uint32_t statusDetailOff = 0;
        uint32_t statusDetailLen = 0;
    };

    struct GpuPassEntry
    {
        uint32_t executionIndex = 0;
        uint32_t passType = 0;
        uint32_t originalPassIndex = 0;
        uint32_t queueType = 0;
        uint64_t gpuBeginNs = 0;
        uint64_t gpuEndNs = 0;
        uint32_t nameOff = 0;
        uint32_t nameLen = 0;
    };

    struct GpuCalibrationEntry
    {
        uint64_t sessionId = 0;
        uint64_t backendInstanceId = 0;
        uint64_t cpuTimestampNs = 0;
        uint64_t gpuTimestampNs = 0;
        uint64_t maxDeviationNs = 0;
        uint64_t validRangeBeginCpuNs = 0;
        uint64_t validRangeEndCpuNs = 0;
        uint32_t backendGeneration = 0;
        uint32_t queueType = 0;
        uint32_t valid = 0;
        uint32_t backendNameOff = 0;
        uint32_t backendNameLen = 0;
        uint32_t reasonOff = 0;
        uint32_t reasonLen = 0;
    };

    struct ThreadSlot
    {
        uint64_t osThreadId = 0;
        uint32_t threadIndex = 0;
        char name[64]{};

        // Preallocated slices owned by the session arena (single-writer per active thread).
        ActiveFrame* stack = nullptr;
        uint32_t stackCap = 0;
        std::atomic<uint32_t> stackDepth{0};

        ZoneRecord* zones = nullptr;
        uint32_t zoneCap = 0;
        uint32_t zoneReserved = 0;
        std::atomic<uint32_t> zoneCommitted{0};

        MarkRecord* marks = nullptr;
        uint32_t markCap = 0;
        std::atomic<uint32_t> markCommitted{0};

        CounterRecord* counters = nullptr;
        uint32_t counterCap = 0;
        std::atomic<uint32_t> counterCommitted{0};

        uint64_t localEventSeq = 0;
        uint64_t localZoneSeq = 0;
    };

    uint32_t NextPow2(uint32_t v) noexcept
    {
        if (v <= 1u) return 1u;
        --v;
        v |= v >> 1;
        v |= v >> 2;
        v |= v >> 4;
        v |= v >> 8;
        v |= v >> 16;
        return v + 1u;
    }

    uint64_t HashToken(uint64_t x) noexcept
    {
        x ^= x >> 30;
        x *= 0xbf58476d1ce4e5b9ull;
        x ^= x >> 27;
        x *= 0x94d049bb133111ebull;
        x ^= x >> 31;
        return x;
    }

    uint64_t GenerateUniqueSessionId(uint64_t originNs) noexcept
    {
        uint64_t x = originNs ^
                     (static_cast<uint64_t>(::GetCurrentProcessId()) << 32) ^
                     (g_nextSessionId.fetch_add(1ull, std::memory_order_relaxed) * 0x9e3779b97f4a7c15ull);
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        x = x ^ (x >> 31);
        return x ? x : 1ull;
    }

    class BuiltinSession final : public caprof::IBackend
    {
    public:
        explicit BuiltinSession(const CAProfilerBuiltinBudget& rawBudget)
            : m_clockFreqHz(QueryQpcFreq()),
              m_clockOriginNs(QueryQpcNowNs(m_clockFreqHz)),
              m_captureStartNs(m_clockOriginNs)
        {
            LARGE_INTEGER rawQpc{};
            ::QueryPerformanceCounter(&rawQpc);
            m_sessionId = GenerateUniqueSessionId(m_clockOriginNs ^ static_cast<uint64_t>(rawQpc.QuadPart));
            m_budgetMaxBytes = std::max<uint64_t>(
                rawBudget.maxBytes ? rawBudget.maxBytes : (16ull * 1024ull * 1024ull),
                64ull * 1024ull);
            m_budgetMaxThreads = std::clamp<uint32_t>(
                rawBudget.maxThreads ? rawBudget.maxThreads : 64u, 1u, 512u);
            m_budgetMaxStackDepth = std::clamp<uint32_t>(
                rawBudget.maxStackDepth ? rawBudget.maxStackDepth : 128u, 4u, 256u);
            m_budgetMaxMarkers = std::clamp<uint32_t>(
                rawBudget.maxMarkers ? rawBudget.maxMarkers : 8192u, 16u, 65536u);
            m_budgetMaxAsync = std::clamp<uint32_t>(
                rawBudget.maxAsyncActivities ? rawBudget.maxAsyncActivities : 4096u, 16u, 65536u);

            AllocateBoundedStorage();
        }

        uint64_t SessionId() const noexcept { return m_sessionId; }

        std::string_view Name() const noexcept override { return "builtin"; }

        uint32_t Capabilities() const noexcept override
        {
            return caprof::Zones | caprof::Marks | caprof::Counters |
                   caprof::Threads | caprof::Frames | caprof::Async;
        }

        bool Register(caprof::MarkerId id, const caprof::Marker& marker) noexcept override
        {
            std::lock_guard<std::mutex> lock(m_markerMutex);
            if (m_markerCount >= m_markerCap)
            {
                m_dropMarkerBudget.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            auto appendStr = [&](const char* s, uint32_t& outOff, uint16_t& outLen) -> bool {
                size_t const len = s ? std::min<size_t>(std::strlen(s), 1024u) : 0u;
                if (m_markerStringUsed + len > m_markerStrings.size()) return false;
                outOff = static_cast<uint32_t>(m_markerStringUsed);
                outLen = static_cast<uint16_t>(len);
                if (len > 0)
                {
                    std::memcpy(m_markerStrings.data() + m_markerStringUsed, s, len);
                    m_markerStringUsed += len;
                }
                return true;
            };
            size_t const savedStrUsed = m_markerStringUsed;
            MarkerEntry entry{};
            entry.markerId = id;
            entry.line = marker.line;
            if (!appendStr(marker.name, entry.nameOff, entry.nameLen) ||
                !appendStr(marker.category, entry.catOff, entry.catLen) ||
                !appendStr(marker.function, entry.funcOff, entry.funcLen) ||
                !appendStr(marker.file, entry.fileOff, entry.fileLen))
            {
                m_markerStringUsed = savedStrUsed;
                m_dropMarkerBudget.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            m_markers[m_markerCount++] = entry;
            return true;
        }

        bool Begin(caprof::MarkerId id) noexcept override
        {
            ThreadSlot* slot = AcquireThreadSlot();
            if (!slot) return false;
            uint32_t const depth = slot->stackDepth.load(std::memory_order_relaxed);
            if (depth >= slot->stackCap)
            {
                m_dropStackOverflow.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            if (slot->zoneReserved >= slot->zoneCap)
            {
                m_dropBufferFull.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            uint64_t const nowNs = QueryQpcNowNs(m_clockFreqHz);
            uint64_t const eventId = (uint64_t(slot->threadIndex + 1u) << 40) | (++slot->localEventSeq);
            uint64_t const parentId = depth > 0
                ? slot->stack[depth - 1u].eventId
                : 0ull;
            ++slot->zoneReserved;
            slot->stack[depth] = ActiveFrame{
                eventId,
                parentId,
                id,
                nowNs,
                ++slot->localZoneSeq,
                0u,
                0u,
            };
            slot->stackDepth.store(depth + 1u, std::memory_order_release);
            return true;
        }

        void End() noexcept override
        {
            ThreadSlot* slot = FastThreadSlot();
            if (!slot) return;
            uint32_t const depth = slot->stackDepth.load(std::memory_order_relaxed);
            if (depth == 0) return;
            ActiveFrame const frame = slot->stack[depth - 1u];
            slot->stackDepth.store(depth - 1u, std::memory_order_release);
            uint64_t const endNs = QueryQpcNowNs(m_clockFreqHz);
            uint32_t const idx = slot->zoneCommitted.load(std::memory_order_relaxed);
            if (idx < slot->zoneCap)
            {
                slot->zones[idx] = ZoneRecord{
                    frame.eventId,
                    frame.parentEventId,
                    frame.markerId,
                    frame.beginNs,
                    endNs >= frame.beginNs ? endNs : frame.beginNs,
                    frame.seq,
                    slot->threadIndex,
                    frame.flags,
                };
                slot->zoneCommitted.store(idx + 1u, std::memory_order_release);
            }
        }

        void Mark(caprof::MarkerId id) noexcept override
        {
            ThreadSlot* slot = AcquireThreadSlot();
            if (!slot) return;
            uint32_t const idx = slot->markCommitted.load(std::memory_order_relaxed);
            if (idx >= slot->markCap)
            {
                m_dropBufferFull.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            slot->marks[idx] = MarkRecord{
                id,
                QueryQpcNowNs(m_clockFreqHz),
                slot->threadIndex,
                0u,
            };
            slot->markCommitted.store(idx + 1u, std::memory_order_release);
        }

        void FrameMark(caprof::MarkerId id) noexcept override
        {
            Mark(id);
        }

        void Counter(caprof::MarkerId id, double value) noexcept override
        {
            ThreadSlot* slot = AcquireThreadSlot();
            if (!slot) return;
            uint32_t const idx = slot->counterCommitted.load(std::memory_order_relaxed);
            if (idx >= slot->counterCap)
            {
                m_dropBufferFull.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            slot->counters[idx] = CounterRecord{
                id,
                QueryQpcNowNs(m_clockFreqHz),
                value,
                slot->threadIndex,
                0u,
            };
            slot->counterCommitted.store(idx + 1u, std::memory_order_release);
        }

        void ThreadName(const char* name) noexcept override
        {
            if (!name || !*name) return;
            ThreadSlot* slot = AcquireThreadSlot();
            if (!slot) return;
            size_t const len = std::min<size_t>(std::strlen(name), sizeof(slot->name) - 1u);
            std::memcpy(slot->name, name, len);
            slot->name[len] = '\0';
        }

        bool BeginAsync(caprof::MarkerId id, caprof::Token activity) noexcept override
        {
            if (m_asyncCap == 0 || m_asyncLookupMask == 0 || activity == 0)
            {
                m_dropAsyncBudget.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            uint32_t const entryIdx = m_asyncCount.fetch_add(1u, std::memory_order_acq_rel);
            if (entryIdx >= m_asyncCap)
            {
                m_dropAsyncBudget.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            ThreadSlot* slot = AcquireThreadSlot();
            uint32_t const threadIdx = slot ? slot->threadIndex : UINT32_MAX;
            AsyncEntry& entry = m_asyncEntries[entryIdx];
            entry.activityId = activity;
            entry.markerId = id;
            entry.beginNs = QueryQpcNowNs(m_clockFreqHz);
            entry.endNs = 0;
            entry.beginThread = threadIdx;
            entry.endThread = UINT32_MAX;
            entry.flags = 0u;
            entry.state.store(1u, std::memory_order_release);

            // Insert into preallocated lock-free lookup table for O(1) EndAsync.
            uint32_t pos = static_cast<uint32_t>(HashToken(activity)) & m_asyncLookupMask;
            for (uint32_t probe = 0; probe <= m_asyncLookupMask; ++probe)
            {
                uint32_t const s = (pos + probe) & m_asyncLookupMask;
                uint64_t expected = 0ull;
                if (m_asyncLookup[s].token.compare_exchange_strong(
                        expected, activity, std::memory_order_acq_rel, std::memory_order_relaxed))
                {
                    m_asyncLookup[s].entryIndex = entryIdx;
                    return true;
                }
            }
            m_dropAsyncBudget.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        void EndAsync(caprof::Token activity) noexcept override
        {
            if (m_asyncCap == 0 || m_asyncLookupMask == 0 || activity == 0) return;
            uint32_t pos = static_cast<uint32_t>(HashToken(activity)) & m_asyncLookupMask;
            for (uint32_t probe = 0; probe <= m_asyncLookupMask; ++probe)
            {
                uint32_t const s = (pos + probe) & m_asyncLookupMask;
                uint64_t const key = m_asyncLookup[s].token.load(std::memory_order_acquire);
                if (key == 0ull) return;
                if (key == activity)
                {
                    uint32_t const entryIdx = m_asyncLookup[s].entryIndex;
                    if (entryIdx < m_asyncCap)
                    {
                        ThreadSlot* slot = AcquireThreadSlot();
                        AsyncEntry& entry = m_asyncEntries[entryIdx];
                        uint64_t const endNs = QueryQpcNowNs(m_clockFreqHz);
                        entry.endNs = endNs >= entry.beginNs ? endNs : entry.beginNs;
                        entry.endThread = slot ? slot->threadIndex : UINT32_MAX;
                        entry.flags |= kAsyncFlagCompleted;
                        entry.state.store(2u, std::memory_order_release);
                    }
                    return;
                }
            }
        }

        void FillStats(CAProfilerBuiltinStats& out, uint32_t drainedCleanly, uint32_t outstandingAtStop) const noexcept
        {
            out = {};
            out.structSize = sizeof(out);
            out.drainedCleanly = drainedCleanly;
            out.outstandingAtStop = outstandingAtStop;
            out.sessionId = m_sessionId;
            out.clockOriginNs = m_clockOriginNs;
            out.clockFreqHz = m_clockFreqHz;
            out.maxBytes = m_budgetMaxBytes;
            out.usedBytes = m_allocatedBytes;

            uint32_t const threadsUsed = std::min<uint32_t>(
                m_nextThreadSlot.load(std::memory_order_acquire), m_threadCap);
            out.activeThreads = threadsUsed;
            for (uint32_t i = 0; i < threadsUsed; ++i)
            {
                out.zoneCount += m_threads[i].zoneCommitted.load(std::memory_order_acquire);
                out.markCount += m_threads[i].markCommitted.load(std::memory_order_acquire);
                out.counterCount += m_threads[i].counterCommitted.load(std::memory_order_acquire);
            }
            out.asyncCount = std::min<uint32_t>(m_asyncCount.load(std::memory_order_acquire), m_asyncCap);
            {
                std::lock_guard<std::mutex> lock(m_markerMutex);
                out.markerCount = m_markerCount;
            }
            out.dropThreadBudget = m_dropThreadBudget.load(std::memory_order_relaxed);
            out.dropBufferFull = m_dropBufferFull.load(std::memory_order_relaxed);
            out.dropStackOverflow = m_dropStackOverflow.load(std::memory_order_relaxed);
            out.dropMarkerBudget = m_dropMarkerBudget.load(std::memory_order_relaxed);
            out.dropAsyncBudget = m_dropAsyncBudget.load(std::memory_order_relaxed);
            out.dropIncompleteParent = m_dropIncompleteParent.load(std::memory_order_relaxed);
        }

        bool SealAndWriteFile(
            const char* utf8Path,
            uint32_t drainedCleanly,
            uint32_t outstandingAtStop,
            CAProfilerBuiltinStats* outStats,
            char* errBuf,
            uint32_t errCap)
        {
            if (!utf8Path || !*utf8Path)
            {
                CopyError(errBuf, errCap, "Output path is empty");
                return false;
            }
            uint64_t const captureEndNs = QueryQpcNowNs(m_clockFreqHz);

            uint32_t const threadsUsed = std::min<uint32_t>(
                m_nextThreadSlot.load(std::memory_order_acquire), m_threadCap);

            // Detect any unfinished active frames when Drain timed out (never forge endNs).
            uint64_t unfinishedFrames = 0;
            if (!drainedCleanly)
            {
                for (uint32_t i = 0; i < threadsUsed; ++i)
                {
                    unfinishedFrames += m_threads[i].stackDepth.load(std::memory_order_acquire);
                }
                if (unfinishedFrames > 0)
                {
                    m_dropIncompleteParent.fetch_add(unfinishedFrames, std::memory_order_relaxed);
                }
            }

            CAProfilerBuiltinStats stats{};
            FillStats(stats, drainedCleanly, outstandingAtStop);
            if (outStats) *outStats = stats;

            // Build deterministic sections in memory on the writer/control thread (never on hot worker threads).
            std::vector<uint8_t> secThreads;
            for (uint32_t i = 0; i < threadsUsed; ++i)
            {
                ThreadSlot const& ts = m_threads[i];
                uint32_t const nameLen = static_cast<uint32_t>(std::strlen(ts.name));
                AppendPod(secThreads, ts.osThreadId);
                AppendPod(secThreads, ts.threadIndex);
                AppendPod(secThreads, nameLen);
                AppendBytes(secThreads, ts.name, nameLen);
            }

            std::vector<MarkerEntry> markersCopy;
            std::vector<char> stringsCopy;
            {
                std::lock_guard<std::mutex> lock(m_markerMutex);
                markersCopy.assign(m_markers.begin(), m_markers.begin() + m_markerCount);
                stringsCopy.assign(m_markerStrings.begin(), m_markerStrings.begin() + m_markerStringUsed);
            }
            std::sort(markersCopy.begin(), markersCopy.end(), [](const MarkerEntry& a, const MarkerEntry& b) {
                return a.markerId < b.markerId;
            });

            std::vector<uint8_t> secMarkers;
            for (const auto& m : markersCopy)
            {
                AppendPod(secMarkers, m.markerId);
                AppendPod(secMarkers, m.line);
                AppendPod(secMarkers, m.nameLen);
                AppendPod(secMarkers, m.catLen);
                AppendPod(secMarkers, m.funcLen);
                AppendPod(secMarkers, m.fileLen);
                AppendBytes(secMarkers, stringsCopy.data() + m.nameOff, m.nameLen);
                AppendBytes(secMarkers, stringsCopy.data() + m.catOff, m.catLen);
                AppendBytes(secMarkers, stringsCopy.data() + m.funcOff, m.funcLen);
                AppendBytes(secMarkers, stringsCopy.data() + m.fileOff, m.fileLen);
            }

            std::vector<ZoneRecord> allZones;
            allZones.reserve(static_cast<size_t>(stats.zoneCount));
            for (uint32_t i = 0; i < threadsUsed; ++i)
            {
                uint32_t const n = m_threads[i].zoneCommitted.load(std::memory_order_acquire);
                allZones.insert(allZones.end(), m_threads[i].zones, m_threads[i].zones + n);
            }
            std::sort(allZones.begin(), allZones.end(), [](const ZoneRecord& a, const ZoneRecord& b) {
                if (a.threadIndex != b.threadIndex) return a.threadIndex < b.threadIndex;
                return a.seq < b.seq;
            });
            // Mark completed children whose parent was dropped or unfinished on Drain timeout
            // so sealed CAPF files remain structurally valid (lossy, never E_CAPF_DANGLING_REF).
            if (!allZones.empty())
            {
                std::unordered_set<uint64_t> presentEventIds;
                presentEventIds.reserve(allZones.size() * 2u);
                for (const auto& z : allZones)
                {
                    presentEventIds.insert(z.eventId);
                }
                for (auto& z : allZones)
                {
                    if (z.parentEventId != 0 && presentEventIds.find(z.parentEventId) == presentEventIds.end())
                    {
                        z.flags |= kZoneFlagIncompleteParent;
                    }
                }
            }
            std::vector<uint8_t> secZones;
            if (!allZones.empty())
            {
                AppendBytes(secZones, allZones.data(), allZones.size() * sizeof(ZoneRecord));
            }

            std::vector<MarkRecord> allMarks;
            allMarks.reserve(static_cast<size_t>(stats.markCount));
            for (uint32_t i = 0; i < threadsUsed; ++i)
            {
                uint32_t const n = m_threads[i].markCommitted.load(std::memory_order_acquire);
                allMarks.insert(allMarks.end(), m_threads[i].marks, m_threads[i].marks + n);
            }
            std::sort(allMarks.begin(), allMarks.end(), [](const MarkRecord& a, const MarkRecord& b) {
                if (a.threadIndex != b.threadIndex) return a.threadIndex < b.threadIndex;
                return a.timestampNs < b.timestampNs;
            });
            std::vector<uint8_t> secMarks;
            if (!allMarks.empty())
            {
                AppendBytes(secMarks, allMarks.data(), allMarks.size() * sizeof(MarkRecord));
            }

            std::vector<CounterRecord> allCounters;
            allCounters.reserve(static_cast<size_t>(stats.counterCount));
            for (uint32_t i = 0; i < threadsUsed; ++i)
            {
                uint32_t const n = m_threads[i].counterCommitted.load(std::memory_order_acquire);
                allCounters.insert(allCounters.end(), m_threads[i].counters, m_threads[i].counters + n);
            }
            std::sort(allCounters.begin(), allCounters.end(), [](const CounterRecord& a, const CounterRecord& b) {
                if (a.threadIndex != b.threadIndex) return a.threadIndex < b.threadIndex;
                return a.timestampNs < b.timestampNs;
            });
            std::vector<uint8_t> secCounters;
            if (!allCounters.empty())
            {
                AppendBytes(secCounters, allCounters.data(), allCounters.size() * sizeof(CounterRecord));
            }

            struct AsyncWire
            {
                uint64_t activityId;
                uint64_t markerId;
                uint64_t beginNs;
                uint64_t endNs;
                uint32_t beginThread;
                uint32_t endThread;
                uint32_t flags;
                uint32_t reserved;
            };
            static_assert(sizeof(AsyncWire) == 48);

            uint32_t const asyncUsed = std::min<uint32_t>(m_asyncCount.load(std::memory_order_acquire), m_asyncCap);
            std::vector<AsyncWire> allAsync;
            allAsync.reserve(asyncUsed);
            for (uint32_t i = 0; i < asyncUsed; ++i)
            {
                uint8_t const st = m_asyncEntries[i].state.load(std::memory_order_acquire);
                if (st == 0u) continue;
                allAsync.push_back(AsyncWire{
                    m_asyncEntries[i].activityId,
                    m_asyncEntries[i].markerId,
                    m_asyncEntries[i].beginNs,
                    st == 2u ? m_asyncEntries[i].endNs : 0ull,
                    m_asyncEntries[i].beginThread,
                    st == 2u ? m_asyncEntries[i].endThread : UINT32_MAX,
                    m_asyncEntries[i].flags,
                    0u,
                });
            }
            std::sort(allAsync.begin(), allAsync.end(), [](const AsyncWire& a, const AsyncWire& b) {
                if (a.beginNs != b.beginNs) return a.beginNs < b.beginNs;
                return a.activityId < b.activityId;
            });
            std::vector<uint8_t> secAsync;
            if (!allAsync.empty())
            {
                AppendBytes(secAsync, allAsync.data(), allAsync.size() * sizeof(AsyncWire));
            }

            struct LossAndMetaWire
            {
                uint64_t captureStartNs;
                uint64_t captureEndNs;
                uint64_t budgetMaxBytes;
                uint32_t budgetMaxThreads;
                uint32_t budgetMaxStackDepth;
                uint32_t budgetMaxMarkers;
                uint32_t budgetMaxAsync;
                uint64_t usedBytes;
                uint64_t dropThreadBudget;
                uint64_t dropBufferFull;
                uint64_t dropStackOverflow;
                uint64_t dropMarkerBudget;
                uint64_t dropAsyncBudget;
                uint64_t dropIncompleteParent;
                uint32_t drainedCleanly;
                uint32_t outstandingAtStop;
            };
            static_assert(sizeof(LossAndMetaWire) == 104);

            LossAndMetaWire metaWire{
                m_captureStartNs,
                captureEndNs >= m_captureStartNs ? captureEndNs : m_captureStartNs,
                m_budgetMaxBytes,
                m_budgetMaxThreads,
                m_budgetMaxStackDepth,
                m_budgetMaxMarkers,
                m_budgetMaxAsync,
                m_allocatedBytes,
                stats.dropThreadBudget,
                stats.dropBufferFull,
                stats.dropStackOverflow,
                stats.dropMarkerBudget,
                stats.dropAsyncBudget,
                stats.dropIncompleteParent,
                drainedCleanly ? 1u : 0u,
                outstandingAtStop,
            };
            std::vector<uint8_t> secMeta;
            AppendPod(secMeta, metaWire);

            struct SectionInput
            {
                uint32_t type;
                uint64_t count;
                const std::vector<uint8_t>* bytes;
            };

            // P5 optional GPU correlation sections (CAPF v1.1 backward-compatible with v1.0).
            std::vector<uint8_t> secGpuExecs;
            std::vector<uint8_t> secGpuPasses;
            std::vector<uint8_t> secGpuCalibs;
            std::vector<uint8_t> secGpuStats;
            uint64_t gpuExecCountOut = 0;
            uint64_t gpuPassCountOut = 0;
            uint64_t gpuCalibCountOut = 0;
            bool emitGpuSections = false;
            uint64_t gpuBudgetDropped = 0;
            {
                std::lock_guard<std::mutex> gLock(m_gpuMutex);
                gpuBudgetDropped = m_gpuCountBudgetDropped;
                uint64_t const anyGpuActivity =
                    m_gpuExecCount + m_gpuPassCount + m_gpuCalibCount +
                    m_gpuCountOk + m_gpuCountUnavailable + m_gpuCountFailed +
                    m_gpuCountLateAfterSessionStop + m_gpuCountCrossSession +
                    m_gpuCountDuplicateSubmission + m_gpuCountBudgetDropped;
                if (anyGpuActivity > 0)
                {
                    emitGpuSections = true;
                    gpuExecCountOut = m_gpuExecCount;
                    gpuPassCountOut = m_gpuPassCount;
                    gpuCalibCountOut = m_gpuCalibCount;

                    struct GpuExecWire
                    {
                        uint64_t sessionId;
                        uint64_t correlationId;
                        uint64_t backendInstanceId;
                        uint64_t submissionId;
                        uint64_t cpuRequestNs;
                        uint64_t cpuSubmitReturnNs;
                        uint64_t cpuWaitBeginNs;
                        uint64_t cpuWaitEndNs;
                        uint32_t backendGeneration;
                        uint32_t status;
                        uint32_t threadOsId;
                        uint32_t firstPassIndex;
                        uint32_t passCount;
                        uint32_t backendNameLen;
                        uint32_t statusDetailLen;
                    };
                    static_assert(sizeof(GpuExecWire) == 96 || sizeof(GpuExecWire) == 92);
                    for (uint32_t i = 0; i < m_gpuExecCount; ++i)
                    {
                        auto const& e = m_gpuExecutions[i];
                        AppendPod(secGpuExecs, e.sessionId);
                        AppendPod(secGpuExecs, e.correlationId);
                        AppendPod(secGpuExecs, e.backendInstanceId);
                        AppendPod(secGpuExecs, e.submissionId);
                        AppendPod(secGpuExecs, e.cpuRequestNs);
                        AppendPod(secGpuExecs, e.cpuSubmitReturnNs);
                        AppendPod(secGpuExecs, e.cpuWaitBeginNs);
                        AppendPod(secGpuExecs, e.cpuWaitEndNs);
                        AppendPod(secGpuExecs, e.backendGeneration);
                        AppendPod(secGpuExecs, e.status);
                        AppendPod(secGpuExecs, e.threadOsId);
                        AppendPod(secGpuExecs, e.firstPassIndex);
                        AppendPod(secGpuExecs, e.passCount);
                        AppendPod(secGpuExecs, e.backendNameLen);
                        AppendPod(secGpuExecs, e.statusDetailLen);
                        AppendBytes(secGpuExecs, m_gpuStrings.data() + e.backendNameOff, e.backendNameLen);
                        AppendBytes(secGpuExecs, m_gpuStrings.data() + e.statusDetailOff, e.statusDetailLen);
                    }
                    for (uint32_t i = 0; i < m_gpuPassCount; ++i)
                    {
                        auto const& p = m_gpuPasses[i];
                        AppendPod(secGpuPasses, p.executionIndex);
                        AppendPod(secGpuPasses, p.passType);
                        AppendPod(secGpuPasses, p.originalPassIndex);
                        AppendPod(secGpuPasses, p.queueType);
                        AppendPod(secGpuPasses, p.gpuBeginNs);
                        AppendPod(secGpuPasses, p.gpuEndNs);
                        AppendPod(secGpuPasses, p.nameLen);
                        uint32_t const reservedZero = 0u;
                        AppendPod(secGpuPasses, reservedZero);
                        AppendBytes(secGpuPasses, m_gpuStrings.data() + p.nameOff, p.nameLen);
                    }
                    for (uint32_t i = 0; i < m_gpuCalibCount; ++i)
                    {
                        auto const& c = m_gpuCalibrations[i];
                        AppendPod(secGpuCalibs, c.sessionId);
                        AppendPod(secGpuCalibs, c.backendInstanceId);
                        AppendPod(secGpuCalibs, c.cpuTimestampNs);
                        AppendPod(secGpuCalibs, c.gpuTimestampNs);
                        AppendPod(secGpuCalibs, c.maxDeviationNs);
                        AppendPod(secGpuCalibs, c.validRangeBeginCpuNs);
                        AppendPod(secGpuCalibs, c.validRangeEndCpuNs);
                        AppendPod(secGpuCalibs, c.backendGeneration);
                        AppendPod(secGpuCalibs, c.queueType);
                        AppendPod(secGpuCalibs, c.valid);
                        AppendPod(secGpuCalibs, c.backendNameLen);
                        AppendPod(secGpuCalibs, c.reasonLen);
                        AppendBytes(secGpuCalibs, m_gpuStrings.data() + c.backendNameOff, c.backendNameLen);
                        AppendBytes(secGpuCalibs, m_gpuStrings.data() + c.reasonOff, c.reasonLen);
                    }
                    uint64_t const gpuStatsWire[10] = {
                        m_gpuExecCount,
                        m_gpuPassCount,
                        m_gpuCalibCount,
                        m_gpuCountOk,
                        m_gpuCountUnavailable,
                        m_gpuCountFailed,
                        m_gpuCountLateAfterSessionStop,
                        m_gpuCountCrossSession,
                        m_gpuCountDuplicateSubmission,
                        m_gpuCountBudgetDropped,
                    };
                    AppendBytes(secGpuStats, gpuStatsWire, sizeof(gpuStatsWire));
                }
            }

            std::vector<SectionInput> sections = {
                { kSecThreads, threadsUsed, &secThreads },
                { kSecMarkers, markersCopy.size(), &secMarkers },
                { kSecZones, allZones.size(), &secZones },
                { kSecMarks, allMarks.size(), &secMarks },
                { kSecCounters, allCounters.size(), &secCounters },
                { kSecAsync, allAsync.size(), &secAsync },
                { kSecLossAndMeta, 1ull, &secMeta },
            };
            if (emitGpuSections)
            {
                sections.push_back({ kSecGpuExecutions, gpuExecCountOut, &secGpuExecs });
                sections.push_back({ kSecGpuPasses, gpuPassCountOut, &secGpuPasses });
                sections.push_back({ kSecGpuCalibrations, gpuCalibCountOut, &secGpuCalibs });
                sections.push_back({ kSecGpuStats, 1ull, &secGpuStats });
            }

            struct FileHeaderWire
            {
                char magic[4];
                uint16_t major;
                uint16_t minor;
                uint32_t flags;
                uint32_t sectionCount;
                uint64_t sessionId;
                uint64_t clockOriginNs;
                uint64_t clockFreqHz;
            };
            static_assert(sizeof(FileHeaderWire) == 40);

            struct SectionDirWire
            {
                uint32_t sectionType;
                uint32_t flags;
                uint64_t offset;
                uint64_t byteLength;
                uint64_t recordCount;
            };
            static_assert(sizeof(SectionDirWire) == 32);

            uint64_t const totalDrops =
                stats.dropThreadBudget + stats.dropBufferFull + stats.dropStackOverflow +
                stats.dropMarkerBudget + stats.dropAsyncBudget + stats.dropIncompleteParent +
                gpuBudgetDropped;
            uint32_t headerFlags = 0u;
            if (drainedCleanly) headerFlags |= 1u << 0;
            if (totalDrops > 0) headerFlags |= 1u << 1;

            uint32_t const secCount = static_cast<uint32_t>(sections.size());
            FileHeaderWire hdr{};
            std::memcpy(hdr.magic, "CAPF", 4);
            hdr.major = kCapfMajor;
            hdr.minor = emitGpuSections ? kCapfMinor : 0u;
            hdr.flags = headerFlags;
            hdr.sectionCount = secCount;
            hdr.sessionId = m_sessionId;
            hdr.clockOriginNs = m_clockOriginNs;
            hdr.clockFreqHz = m_clockFreqHz;

            uint64_t cursor = sizeof(FileHeaderWire) + static_cast<uint64_t>(secCount) * sizeof(SectionDirWire);
            std::vector<SectionDirWire> dir(secCount);
            for (uint32_t i = 0; i < secCount; ++i)
            {
                dir[i].sectionType = sections[i].type;
                dir[i].flags = 0u;
                dir[i].offset = cursor;
                dir[i].byteLength = sections[i].bytes->size();
                dir[i].recordCount = sections[i].count;
                cursor += dir[i].byteLength;
            }

            std::filesystem::path targetPath(Utf8ToWide(utf8Path));
            if (targetPath.empty())
            {
                CopyError(errBuf, errCap, "Invalid UTF-8 output path");
                return false;
            }
            std::error_code ec;
            if (targetPath.has_parent_path())
            {
                std::filesystem::create_directories(targetPath.parent_path(), ec);
                if (ec)
                {
                    CopyError(errBuf, errCap, "Failed to create output directory: " + ec.message());
                    return false;
                }
            }
            std::filesystem::path tmpPath = targetPath;
            tmpPath += L".tmp";

            {
                std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
                if (!out.is_open())
                {
                    CopyError(errBuf, errCap, "Failed to open temporary CAPF output file");
                    return false;
                }
                out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
                out.write(reinterpret_cast<const char*>(dir.data()), static_cast<std::streamsize>(dir.size() * sizeof(SectionDirWire)));
                for (uint32_t i = 0; i < secCount; ++i)
                {
                    if (!sections[i].bytes->empty())
                    {
                        out.write(reinterpret_cast<const char*>(sections[i].bytes->data()),
                                  static_cast<std::streamsize>(sections[i].bytes->size()));
                    }
                }
                out.flush();
                if (!out.good())
                {
                    CopyError(errBuf, errCap, "Failed writing CAPF payload");
                    out.close();
                    std::filesystem::remove(tmpPath, ec);
                    return false;
                }
            }

            if (!::MoveFileExW(tmpPath.c_str(), targetPath.c_str(),
                               MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                DWORD const err = ::GetLastError();
                std::filesystem::remove(tmpPath, ec);
                CopyError(errBuf, errCap, "Failed atomic rename of CAPF file (Win32 error " + std::to_string(err) + ")");
                return false;
            }
            return true;
        }

        // ---- P5 GPU Correlation bounded storage API ----
        uint32_t RecordGpuExecution(const CAProfilerGpuExecutionInput& input)
        {
            std::lock_guard<std::mutex> lock(m_gpuMutex);
            if (input.sessionId != m_sessionId)
            {
                ++m_gpuCountCrossSession;
                return kCAProfilerGpuStatusCrossSession;
            }
            // Reject duplicate (sessionId, backendInstanceId, backendGeneration, submissionId) when submissionId != 0.
            if (input.submissionId != 0ull)
            {
                for (uint32_t i = 0; i < m_gpuExecCount; ++i)
                {
                    auto const& existing = m_gpuExecutions[i];
                    if (existing.sessionId == input.sessionId &&
                        existing.backendInstanceId == input.backendInstanceId &&
                        existing.backendGeneration == input.backendGeneration &&
                        existing.submissionId == input.submissionId)
                    {
                        ++m_gpuCountDuplicateSubmission;
                        return kCAProfilerGpuStatusDuplicateSubmission;
                    }
                }
            }
            uint32_t const passCount = (input.status == kCAProfilerGpuStatusOk && input.passes) ? input.passCount : 0u;
            size_t neededStr = static_cast<size_t>(input.backendNameLen) + static_cast<size_t>(input.statusDetailLen);
            for (uint32_t i = 0; i < passCount; ++i)
            {
                neededStr += static_cast<size_t>(input.passes[i].nameLen);
            }
            if (m_gpuExecCount >= m_gpuExecCap ||
                (m_gpuPassCount + passCount) > m_gpuPassCap ||
                (m_gpuStringUsed + neededStr) > m_gpuStrings.size())
            {
                ++m_gpuCountBudgetDropped;
                return kCAProfilerGpuStatusBudgetDropped;
            }

            uint32_t const execIdx = m_gpuExecCount;
            uint32_t const firstPass = m_gpuPassCount;
            GpuExecutionEntry& e = m_gpuExecutions[execIdx];
            e = {};
            e.sessionId = input.sessionId;
            e.correlationId = input.correlationId;
            e.backendInstanceId = input.backendInstanceId;
            e.submissionId = input.submissionId;
            e.cpuRequestNs = input.cpuRequestNs;
            e.cpuSubmitReturnNs = input.cpuSubmitReturnNs;
            e.cpuWaitBeginNs = input.cpuWaitBeginNs;
            e.cpuWaitEndNs = input.cpuWaitEndNs;
            e.backendGeneration = input.backendGeneration;
            e.status = input.status;
            e.threadOsId = input.threadOsId;
            e.firstPassIndex = firstPass;
            e.passCount = passCount;
            e.backendNameOff = AppendGpuStringLocked(input.backendNameUtf8, input.backendNameLen);
            e.backendNameLen = input.backendNameLen;
            e.statusDetailOff = AppendGpuStringLocked(input.statusDetailUtf8, input.statusDetailLen);
            e.statusDetailLen = input.statusDetailLen;

            for (uint32_t i = 0; i < passCount; ++i)
            {
                auto const& src = input.passes[i];
                GpuPassEntry& dst = m_gpuPasses[firstPass + i];
                dst.executionIndex = execIdx;
                dst.passType = src.passType;
                dst.originalPassIndex = src.originalPassIndex;
                dst.queueType = src.queueType;
                dst.gpuBeginNs = src.gpuBeginNs;
                dst.gpuEndNs = src.gpuEndNs;
                dst.nameOff = AppendGpuStringLocked(src.nameUtf8, src.nameLen);
                dst.nameLen = src.nameLen;
            }
            m_gpuExecCount = execIdx + 1u;
            m_gpuPassCount = firstPass + passCount;

            switch (input.status)
            {
            case kCAProfilerGpuStatusOk: ++m_gpuCountOk; break;
            case kCAProfilerGpuStatusUnavailable: ++m_gpuCountUnavailable; break;
            case kCAProfilerGpuStatusFailed: ++m_gpuCountFailed; break;
            case kCAProfilerGpuStatusLateAfterSessionStop: ++m_gpuCountLateAfterSessionStop; break;
            case kCAProfilerGpuStatusCrossSession: ++m_gpuCountCrossSession; break;
            case kCAProfilerGpuStatusDuplicateSubmission: ++m_gpuCountDuplicateSubmission; break;
            case kCAProfilerGpuStatusBudgetDropped: ++m_gpuCountBudgetDropped; break;
            default: ++m_gpuCountFailed; break;
            }
            return input.status;
        }

        uint32_t RecordGpuCalibration(const CAProfilerGpuCalibrationInput& input)
        {
            std::lock_guard<std::mutex> lock(m_gpuMutex);
            if (input.sessionId != m_sessionId)
            {
                ++m_gpuCountCrossSession;
                return kCAProfilerGpuStatusCrossSession;
            }
            size_t const neededStr = static_cast<size_t>(input.backendNameLen) + static_cast<size_t>(input.unavailableReasonLen);
            if (m_gpuCalibCount >= m_gpuCalibCap || (m_gpuStringUsed + neededStr) > m_gpuStrings.size())
            {
                ++m_gpuCountBudgetDropped;
                return kCAProfilerGpuStatusBudgetDropped;
            }
            GpuCalibrationEntry& c = m_gpuCalibrations[m_gpuCalibCount++];
            c = {};
            c.sessionId = input.sessionId;
            c.backendInstanceId = input.backendInstanceId;
            c.cpuTimestampNs = input.cpuTimestampNs;
            c.gpuTimestampNs = input.gpuTimestampNs;
            c.maxDeviationNs = input.maxDeviationNs;
            c.validRangeBeginCpuNs = input.validRangeBeginCpuNs;
            c.validRangeEndCpuNs = input.validRangeEndCpuNs;
            c.backendGeneration = input.backendGeneration;
            c.queueType = input.queueType;
            c.valid = input.valid ? 1u : 0u;
            c.backendNameOff = AppendGpuStringLocked(input.backendNameUtf8, input.backendNameLen);
            c.backendNameLen = input.backendNameLen;
            c.reasonOff = AppendGpuStringLocked(input.unavailableReasonUtf8, input.unavailableReasonLen);
            c.reasonLen = input.unavailableReasonLen;
            return kCAProfilerGpuStatusOk;
        }

        void RecordForeignGpuRejection(uint32_t status)
        {
            std::lock_guard<std::mutex> lock(m_gpuMutex);
            if (status == kCAProfilerGpuStatusCrossSession) ++m_gpuCountCrossSession;
            else if (status == kCAProfilerGpuStatusLateAfterSessionStop) ++m_gpuCountLateAfterSessionStop;
        }

        void FillGpuStats(CAProfilerGpuStats& out) const
        {
            std::lock_guard<std::mutex> lock(m_gpuMutex);
            out = {};
            out.structSize = sizeof(out);
            out.executionCount = m_gpuExecCount;
            out.passCount = m_gpuPassCount;
            out.calibrationCount = m_gpuCalibCount;
            out.countOk = m_gpuCountOk;
            out.countUnavailable = m_gpuCountUnavailable;
            out.countFailed = m_gpuCountFailed;
            out.countLateAfterSessionStop = m_gpuCountLateAfterSessionStop;
            out.countCrossSession = m_gpuCountCrossSession;
            out.countDuplicateSubmission = m_gpuCountDuplicateSubmission;
            out.countBudgetDropped = m_gpuCountBudgetDropped;
        }

    private:
        uint32_t AppendGpuStringLocked(const char* src, uint32_t len) noexcept
        {
            uint32_t const off = static_cast<uint32_t>(m_gpuStringUsed);
            if (src && len > 0 && (m_gpuStringUsed + len) <= m_gpuStrings.size())
            {
                std::memcpy(m_gpuStrings.data() + m_gpuStringUsed, src, len);
                m_gpuStringUsed += len;
            }
            return off;
        }
        template<class T>
        static void AppendPod(std::vector<uint8_t>& dst, const T& val)
        {
            const auto* p = reinterpret_cast<const uint8_t*>(&val);
            dst.insert(dst.end(), p, p + sizeof(T));
        }

        static void AppendBytes(std::vector<uint8_t>& dst, const void* ptr, size_t len)
        {
            if (len == 0) return;
            const auto* p = reinterpret_cast<const uint8_t*>(ptr);
            dst.insert(dst.end(), p, p + len);
        }

        void AllocateBoundedStorage()
        {
            // Partition m_budgetMaxBytes strictly so total allocated bytes <= m_budgetMaxBytes.
            uint64_t remaining = m_budgetMaxBytes;

            // 1. Marker table + fixed marker string pool (up to 15% of budget).
            uint64_t const markerBudget = std::max<uint64_t>(8192ull, remaining * 15ull / 100ull);
            uint64_t const perMarkerAvg = sizeof(MarkerEntry) + 128ull;
            m_markerCap = static_cast<uint32_t>(std::min<uint64_t>(m_budgetMaxMarkers, std::max<uint64_t>(16ull, markerBudget / perMarkerAvg)));
            uint64_t const markerMetaBytes = uint64_t(m_markerCap) * sizeof(MarkerEntry);
            uint64_t const markerStrBytes = markerBudget > markerMetaBytes ? (markerBudget - markerMetaBytes) : 4096ull;
            m_markers.resize(m_markerCap);
            m_markerStrings.resize(static_cast<size_t>(markerStrBytes));
            uint64_t used = markerMetaBytes + markerStrBytes;

            // 2. Async table + lock-free lookup table (up to 10% of budget).
            uint64_t const asyncBudget = (m_budgetMaxBytes > used) ? ((m_budgetMaxBytes - used) * 12ull / 100ull) : 0ull;
            uint32_t maxAsyncByMem = static_cast<uint32_t>(asyncBudget / (sizeof(AsyncEntry) + 2u * sizeof(AsyncLookupSlot)));
            m_asyncCap = std::min<uint32_t>(m_budgetMaxAsync, maxAsyncByMem);
            if (m_asyncCap > 0)
            {
                uint32_t const lookupCap = NextPow2(std::max<uint32_t>(4u, m_asyncCap * 2u));
                uint64_t const asyncBytes = uint64_t(m_asyncCap) * sizeof(AsyncEntry) + uint64_t(lookupCap) * sizeof(AsyncLookupSlot);
                if (used + asyncBytes <= m_budgetMaxBytes)
                {
                    m_asyncEntries = std::make_unique<AsyncEntry[]>(m_asyncCap);
                    m_asyncLookup = std::make_unique<AsyncLookupSlot[]>(lookupCap);
                    m_asyncLookupMask = lookupCap - 1u;
                    used += asyncBytes;
                }
                else
                {
                    m_asyncCap = 0;
                    m_asyncLookupMask = 0;
                }
            }

            // 2b. Bounded GPU correlation storage (up to 6% of total budget, strictly within m_budgetMaxBytes).
            {
                uint64_t const gpuBudget = (m_budgetMaxBytes > used) ? ((m_budgetMaxBytes - used) * 6ull / 100ull) : 0ull;
                uint64_t const execBudget = gpuBudget * 25ull / 100ull;
                uint64_t const passBudget = gpuBudget * 40ull / 100ull;
                uint64_t const calibBudget = gpuBudget * 10ull / 100ull;
                uint64_t const strBudget = gpuBudget > (execBudget + passBudget + calibBudget)
                    ? (gpuBudget - execBudget - passBudget - calibBudget) : 0ull;
                m_gpuExecCap = static_cast<uint32_t>(execBudget / sizeof(GpuExecutionEntry));
                m_gpuPassCap = static_cast<uint32_t>(passBudget / sizeof(GpuPassEntry));
                m_gpuCalibCap = static_cast<uint32_t>(calibBudget / sizeof(GpuCalibrationEntry));
                if (m_gpuExecCap > 0) m_gpuExecutions.resize(m_gpuExecCap);
                if (m_gpuPassCap > 0) m_gpuPasses.resize(m_gpuPassCap);
                if (m_gpuCalibCap > 0) m_gpuCalibrations.resize(m_gpuCalibCap);
                if (strBudget > 0) m_gpuStrings.resize(static_cast<size_t>(strBudget));
                used += uint64_t(m_gpuExecCap) * sizeof(GpuExecutionEntry) +
                        uint64_t(m_gpuPassCap) * sizeof(GpuPassEntry) +
                        uint64_t(m_gpuCalibCap) * sizeof(GpuCalibrationEntry) +
                        m_gpuStrings.size();
            }

            // 3. Per-thread bounded record buffers from remaining bytes.
            uint64_t const threadBudgetTotal = m_budgetMaxBytes > used ? (m_budgetMaxBytes - used) : 0ull;
            uint64_t const minPerThread = sizeof(ThreadSlot) + uint64_t(m_budgetMaxStackDepth) * sizeof(ActiveFrame) +
                                          sizeof(ZoneRecord) * 4ull + sizeof(MarkRecord) * 2ull + sizeof(CounterRecord) * 2ull;
            uint32_t const maxThreadsByMem = minPerThread > 0
                ? static_cast<uint32_t>(std::max<uint64_t>(1ull, threadBudgetTotal / minPerThread))
                : 1u;
            m_threadCap = std::min<uint32_t>(m_budgetMaxThreads, maxThreadsByMem);
            m_threads = std::make_unique<ThreadSlot[]>(m_threadCap);
            used += uint64_t(m_threadCap) * sizeof(ThreadSlot);

            uint64_t const arenaBytes = m_budgetMaxBytes > used ? (m_budgetMaxBytes - used) : 0ull;
            uint64_t const perThreadArena = m_threadCap > 0 ? (arenaBytes / m_threadCap) : 0ull;

            uint64_t const stackBytesPerThread = uint64_t(m_budgetMaxStackDepth) * sizeof(ActiveFrame);
            uint64_t const dataBytesPerThread = perThreadArena > stackBytesPerThread ? (perThreadArena - stackBytesPerThread) : 0ull;
            uint32_t const zoneCap = static_cast<uint32_t>((dataBytesPerThread * 75ull / 100ull) / sizeof(ZoneRecord));
            uint32_t const markCap = static_cast<uint32_t>((dataBytesPerThread * 10ull / 100ull) / sizeof(MarkRecord));
            uint32_t const counterCap = static_cast<uint32_t>((dataBytesPerThread * 15ull / 100ull) / sizeof(CounterRecord));

            uint64_t const exactPerThread =
                stackBytesPerThread +
                uint64_t(zoneCap) * sizeof(ZoneRecord) +
                uint64_t(markCap) * sizeof(MarkRecord) +
                uint64_t(counterCap) * sizeof(CounterRecord);
            uint64_t const totalArena = exactPerThread * uint64_t(m_threadCap);
            m_arena.resize(static_cast<size_t>(totalArena));
            used += totalArena;
            m_allocatedBytes = used;

            uint8_t* ptr = m_arena.data();
            for (uint32_t i = 0; i < m_threadCap; ++i)
            {
                ThreadSlot& ts = m_threads[i];
                ts.threadIndex = i;
                ts.stackCap = m_budgetMaxStackDepth;
                ts.stack = reinterpret_cast<ActiveFrame*>(ptr);
                ptr += stackBytesPerThread;
                ts.zoneCap = zoneCap;
                ts.zones = zoneCap > 0 ? reinterpret_cast<ZoneRecord*>(ptr) : nullptr;
                ptr += uint64_t(zoneCap) * sizeof(ZoneRecord);
                ts.markCap = markCap;
                ts.marks = markCap > 0 ? reinterpret_cast<MarkRecord*>(ptr) : nullptr;
                ptr += uint64_t(markCap) * sizeof(MarkRecord);
                ts.counterCap = counterCap;
                ts.counters = counterCap > 0 ? reinterpret_cast<CounterRecord*>(ptr) : nullptr;
                ptr += uint64_t(counterCap) * sizeof(CounterRecord);
            }
        }

        ThreadSlot* FastThreadSlot() noexcept
        {
            if (t_boundSessionId == m_sessionId && t_boundThreadSlot < m_threadCap)
            {
                return &m_threads[t_boundThreadSlot];
            }
            return nullptr;
        }

        ThreadSlot* AcquireThreadSlot() noexcept
        {
            if (t_boundSessionId == m_sessionId)
            {
                if (t_boundThreadSlot < m_threadCap) return &m_threads[t_boundThreadSlot];
                m_dropThreadBudget.fetch_add(1, std::memory_order_relaxed);
                return nullptr;
            }
            uint32_t const idx = m_nextThreadSlot.fetch_add(1u, std::memory_order_acq_rel);
            t_boundSessionId = m_sessionId;
            if (idx >= m_threadCap)
            {
                t_boundThreadSlot = UINT32_MAX;
                m_dropThreadBudget.fetch_add(1, std::memory_order_relaxed);
                return nullptr;
            }
            t_boundThreadSlot = idx;
            ThreadSlot& slot = m_threads[idx];
            slot.osThreadId = static_cast<uint64_t>(::GetCurrentThreadId());
            if (slot.name[0] == '\0')
            {
                std::snprintf(slot.name, sizeof(slot.name), "Thread-%llu",
                              static_cast<unsigned long long>(slot.osThreadId));
            }
            return &slot;
        }

        uint64_t m_clockFreqHz = 0;
        uint64_t m_clockOriginNs = 0;
        uint64_t m_captureStartNs = 0;
        uint64_t m_sessionId = 0;

        uint64_t m_budgetMaxBytes = 0;
        uint32_t m_budgetMaxThreads = 0;
        uint32_t m_budgetMaxStackDepth = 0;
        uint32_t m_budgetMaxMarkers = 0;
        uint32_t m_budgetMaxAsync = 0;
        uint64_t m_allocatedBytes = 0;

        mutable std::mutex m_markerMutex;
        std::vector<MarkerEntry> m_markers;
        std::vector<char> m_markerStrings;
        uint32_t m_markerCap = 0;
        uint32_t m_markerCount = 0;
        size_t m_markerStringUsed = 0;

        std::unique_ptr<AsyncEntry[]> m_asyncEntries;
        std::unique_ptr<AsyncLookupSlot[]> m_asyncLookup;
        uint32_t m_asyncCap = 0;
        uint32_t m_asyncLookupMask = 0;
        std::atomic<uint32_t> m_asyncCount{0};

        std::unique_ptr<ThreadSlot[]> m_threads;
        std::vector<uint8_t> m_arena;
        uint32_t m_threadCap = 0;
        std::atomic<uint32_t> m_nextThreadSlot{0};

        std::atomic<uint64_t> m_dropThreadBudget{0};
        std::atomic<uint64_t> m_dropBufferFull{0};
        std::atomic<uint64_t> m_dropStackOverflow{0};
        std::atomic<uint64_t> m_dropMarkerBudget{0};
        std::atomic<uint64_t> m_dropAsyncBudget{0};
        std::atomic<uint64_t> m_dropIncompleteParent{0};

        mutable std::mutex m_gpuMutex;
        std::vector<GpuExecutionEntry> m_gpuExecutions;
        std::vector<GpuPassEntry> m_gpuPasses;
        std::vector<GpuCalibrationEntry> m_gpuCalibrations;
        std::vector<char> m_gpuStrings;
        uint32_t m_gpuExecCap = 0;
        uint32_t m_gpuPassCap = 0;
        uint32_t m_gpuCalibCap = 0;
        uint32_t m_gpuExecCount = 0;
        uint32_t m_gpuPassCount = 0;
        uint32_t m_gpuCalibCount = 0;
        size_t m_gpuStringUsed = 0;
        uint64_t m_gpuCountOk = 0;
        uint64_t m_gpuCountUnavailable = 0;
        uint64_t m_gpuCountFailed = 0;
        uint64_t m_gpuCountLateAfterSessionStop = 0;
        uint64_t m_gpuCountCrossSession = 0;
        uint64_t m_gpuCountDuplicateSubmission = 0;
        uint64_t m_gpuCountBudgetDropped = 0;
    };

    CAProfilerBuiltinSession ApiCreateSession(const CAProfilerBuiltinBudget* budget)
    {
        CAProfilerBuiltinBudget b{};
        if (budget && budget->structSize >= sizeof(uint32_t) * 2u)
        {
            std::memcpy(&b, budget, std::min<size_t>(sizeof(b), budget->structSize));
        }
        try
        {
            auto* s = new BuiltinSession(b);
            return reinterpret_cast<CAProfilerBuiltinSession>(s);
        }
        catch (...)
        {
            return nullptr;
        }
    }

    void ApiDestroySession(CAProfilerBuiltinSession handle)
    {
        delete reinterpret_cast<BuiltinSession*>(handle);
    }

    void* ApiGetBackend(CAProfilerBuiltinSession handle)
    {
        auto* s = reinterpret_cast<BuiltinSession*>(handle);
        return s ? static_cast<caprof::IBackend*>(s) : nullptr;
    }

    int32_t ApiSealAndWriteFile(
        CAProfilerBuiltinSession handle,
        const char* utf8Path,
        uint32_t drainedCleanly,
        uint32_t outstandingAtStop,
        CAProfilerBuiltinStats* outStats,
        char* errBuf,
        uint32_t errCap)
    {
        auto* s = reinterpret_cast<BuiltinSession*>(handle);
        if (!s)
        {
            CopyError(errBuf, errCap, "Session handle is null");
            return 0;
        }
        try
        {
            return s->SealAndWriteFile(utf8Path, drainedCleanly, outstandingAtStop, outStats, errBuf, errCap) ? 1 : 0;
        }
        catch (const std::exception& ex)
        {
            CopyError(errBuf, errCap, ex.what());
            return 0;
        }
        catch (...)
        {
            CopyError(errBuf, errCap, "Unknown exception while writing CAPF file");
            return 0;
        }
    }

    int32_t ApiGetStatus(CAProfilerBuiltinSession handle, CAProfilerBuiltinStats* outStats)
    {
        auto* s = reinterpret_cast<BuiltinSession*>(handle);
        if (!s || !outStats) return 0;
        s->FillStats(*outStats, 0u, 0u);
        return 1;
    }

    uint32_t ApiGpuRecordExecution(
        CAProfilerBuiltinSession handle,
        const CAProfilerGpuExecutionInput* input)
    {
        auto* s = reinterpret_cast<BuiltinSession*>(handle);
        if (!s || !input || input->structSize < sizeof(CAProfilerGpuExecutionInput))
        {
            return kCAProfilerGpuStatusFailed;
        }
        return s->RecordGpuExecution(*input);
    }

    uint32_t ApiGpuRecordCalibration(
        CAProfilerBuiltinSession handle,
        const CAProfilerGpuCalibrationInput* input)
    {
        auto* s = reinterpret_cast<BuiltinSession*>(handle);
        if (!s || !input || input->structSize < sizeof(CAProfilerGpuCalibrationInput))
        {
            return kCAProfilerGpuStatusFailed;
        }
        return s->RecordGpuCalibration(*input);
    }

    int32_t ApiGpuGetStats(CAProfilerBuiltinSession handle, CAProfilerGpuStats* outStats)
    {
        auto* s = reinterpret_cast<BuiltinSession*>(handle);
        if (!s || !outStats) return 0;
        s->FillGpuStats(*outStats);
        return 1;
    }

    void ApiGpuRecordForeignRejection(CAProfilerBuiltinSession handle, uint32_t status)
    {
        auto* s = reinterpret_cast<BuiltinSession*>(handle);
        if (s) s->RecordForeignGpuRejection(status);
    }

    const CAProfilerGpuExtensionV1 g_gpuExtV1 = {
        kCAProfilerGpuExtensionVersion,
        static_cast<uint32_t>(sizeof(CAProfilerGpuExtensionV1)),
        &ApiGpuRecordExecution,
        &ApiGpuRecordCalibration,
        &ApiGpuGetStats,
        &ApiGpuRecordForeignRejection,
    };

    const CAProfilerGpuExtensionV1* ApiGetGpuExtension(uint32_t extVersion)
    {
        if (extVersion == kCAProfilerGpuExtensionVersion)
        {
            return &g_gpuExtV1;
        }
        return nullptr;
    }
} // namespace

extern "C" CA_PROFILER_BUILTIN_API uint32_t CAProfilerBuiltin_GetApi(
    uint32_t abiVersion,
    CAProfilerBuiltinApi* outApi)
{
    if (abiVersion != kCAProfilerBuiltinAbiVersion || !outApi)
    {
        return 0u;
    }
    if (outApi->structSize != 0 && outApi->structSize < sizeof(CAProfilerBuiltinApi))
    {
        return 0u;
    }
    outApi->abiVersion = kCAProfilerBuiltinAbiVersion;
    outApi->structSize = sizeof(CAProfilerBuiltinApi);
    outApi->CreateSession = &ApiCreateSession;
    outApi->DestroySession = &ApiDestroySession;
    outApi->GetBackend = &ApiGetBackend;
    outApi->SealAndWriteFile = &ApiSealAndWriteFile;
    outApi->GetStatus = &ApiGetStatus;
    outApi->GetGpuExtension = &ApiGetGpuExtension;
    return 1u;
}
