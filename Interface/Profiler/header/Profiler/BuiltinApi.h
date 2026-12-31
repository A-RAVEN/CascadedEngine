#pragma once

#include <stdint.h>

#ifdef __cplusplus
namespace caprof
{
    struct IBackend;
}
extern "C" {
#endif

#if defined(_WIN32)
#if defined(CA_PROFILER_BUILTIN_EXPORTS)
#define CA_PROFILER_BUILTIN_API __declspec(dllexport)
#else
#define CA_PROFILER_BUILTIN_API __declspec(dllimport)
#endif
#else
#define CA_PROFILER_BUILTIN_API
#endif

static const uint32_t kCAProfilerBuiltinAbiVersion = 1u;

typedef struct CAProfilerBuiltinSessionOpaque* CAProfilerBuiltinSession;

typedef struct CAProfilerBuiltinBudget
{
    uint32_t structSize;
    uint32_t maxThreads;
    uint64_t maxBytes;
    uint32_t maxStackDepth;
    uint32_t maxMarkers;
    uint32_t maxAsyncActivities;
} CAProfilerBuiltinBudget;

typedef struct CAProfilerBuiltinStats
{
    uint32_t structSize;
    uint32_t drainedCleanly;
    uint32_t outstandingAtStop;
    uint32_t activeThreads;
    uint64_t sessionId;
    uint64_t clockOriginNs;
    uint64_t clockFreqHz;
    uint64_t usedBytes;
    uint64_t maxBytes;
    uint64_t zoneCount;
    uint64_t markCount;
    uint64_t counterCount;
    uint64_t asyncCount;
    uint64_t markerCount;
    uint64_t dropThreadBudget;
    uint64_t dropBufferFull;
    uint64_t dropStackOverflow;
    uint64_t dropMarkerBudget;
    uint64_t dropAsyncBudget;
    uint64_t dropIncompleteParent;
} CAProfilerBuiltinStats;

// Forward-compatible extension hook for P5 (GPU graph timing correlation).
typedef struct CAProfilerGpuExtensionV1 CAProfilerGpuExtensionV1;

typedef struct CAProfilerBuiltinApi
{
    uint32_t abiVersion;
    uint32_t structSize;
    CAProfilerBuiltinSession (*CreateSession)(const CAProfilerBuiltinBudget* budget);
    void (*DestroySession)(CAProfilerBuiltinSession session);
    void* (*GetBackend)(CAProfilerBuiltinSession session); // caprof::IBackend*
    int32_t (*SealAndWriteFile)(
        CAProfilerBuiltinSession session,
        const char* utf8Path,
        uint32_t drainedCleanly,
        uint32_t outstandingAtStop,
        CAProfilerBuiltinStats* outStats,
        char* errBuf,
        uint32_t errCap);
    int32_t (*GetStatus)(CAProfilerBuiltinSession session, CAProfilerBuiltinStats* outStats);
    const CAProfilerGpuExtensionV1* (*GetGpuExtension)(uint32_t extVersion);
} CAProfilerBuiltinApi;

typedef uint32_t (*PFN_CAProfilerBuiltin_GetApi)(uint32_t abiVersion, CAProfilerBuiltinApi* outApi);

CA_PROFILER_BUILTIN_API uint32_t CAProfilerBuiltin_GetApi(
    uint32_t abiVersion,
    CAProfilerBuiltinApi* outApi);

#ifdef __cplusplus
} // extern "C"
#endif
