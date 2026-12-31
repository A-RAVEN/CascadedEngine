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
static const uint32_t kCAProfilerGpuExtensionVersion = 1u;

typedef enum CAProfilerGpuExecStatus
{
    kCAProfilerGpuStatusOk = 0u,
    kCAProfilerGpuStatusUnavailable = 1u,
    kCAProfilerGpuStatusFailed = 2u,
    kCAProfilerGpuStatusLateAfterSessionStop = 3u,
    kCAProfilerGpuStatusCrossSession = 4u,
    kCAProfilerGpuStatusDuplicateSubmission = 5u,
    kCAProfilerGpuStatusBudgetDropped = 6u
} CAProfilerGpuExecStatus;

typedef struct CAProfilerGpuPassInput
{
    uint32_t passType;          // 0 = Render, 1 = Compute
    uint32_t originalPassIndex; // Original pass index in GPUGraph
    uint32_t queueType;         // 0 = None, 1 = Direct, 2 = Compute, 3 = Transfer
    uint32_t reserved;
    uint64_t gpuBeginNs;
    uint64_t gpuEndNs;
    const char* nameUtf8;
    uint32_t nameLen;
    uint32_t pad;
} CAProfilerGpuPassInput;

typedef struct CAProfilerGpuExecutionInput
{
    uint32_t structSize;
    uint32_t backendGeneration;
    uint64_t sessionId;
    uint64_t correlationId;
    uint64_t backendInstanceId;
    uint64_t submissionId;
    uint64_t cpuRequestNs;
    uint64_t cpuSubmitReturnNs;
    uint64_t cpuWaitBeginNs;
    uint64_t cpuWaitEndNs;
    uint32_t status;
    uint32_t threadOsId;
    const char* backendNameUtf8;
    uint32_t backendNameLen;
    uint32_t passCount;
    const CAProfilerGpuPassInput* passes;
    const char* statusDetailUtf8;
    uint32_t statusDetailLen;
    uint32_t pad;
} CAProfilerGpuExecutionInput;

typedef struct CAProfilerGpuCalibrationInput
{
    uint32_t structSize;
    uint32_t backendGeneration;
    uint64_t sessionId;
    uint64_t backendInstanceId;
    uint32_t queueType;
    uint32_t valid;
    uint64_t cpuTimestampNs;
    uint64_t gpuTimestampNs;
    uint64_t maxDeviationNs;
    uint64_t validRangeBeginCpuNs;
    uint64_t validRangeEndCpuNs;
    const char* backendNameUtf8;
    uint32_t backendNameLen;
    uint32_t unavailableReasonLen;
    const char* unavailableReasonUtf8;
} CAProfilerGpuCalibrationInput;

typedef struct CAProfilerGpuStats
{
    uint32_t structSize;
    uint32_t reserved;
    uint64_t executionCount;
    uint64_t passCount;
    uint64_t calibrationCount;
    uint64_t countOk;
    uint64_t countUnavailable;
    uint64_t countFailed;
    uint64_t countLateAfterSessionStop;
    uint64_t countCrossSession;
    uint64_t countDuplicateSubmission;
    uint64_t countBudgetDropped;
} CAProfilerGpuStats;

typedef struct CAProfilerGpuExtensionV1
{
    uint32_t extVersion;
    uint32_t structSize;
    uint32_t (*RecordExecution)(
        CAProfilerBuiltinSession session,
        const CAProfilerGpuExecutionInput* input);
    uint32_t (*RecordCalibration)(
        CAProfilerBuiltinSession session,
        const CAProfilerGpuCalibrationInput* input);
    int32_t (*GetGpuStats)(
        CAProfilerBuiltinSession session,
        CAProfilerGpuStats* outStats);
    void (*RecordForeignRejection)(
        CAProfilerBuiltinSession session,
        uint32_t status);
} CAProfilerGpuExtensionV1;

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
