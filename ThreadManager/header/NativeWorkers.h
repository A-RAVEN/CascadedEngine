#pragma once
#include <stdint.h>

// Platform C calling convention. The host owns the table and scope.
// Keep the scope alive until all producers stop and close_and_join returns.
typedef void (*CaWorkerRun)(void* payload);
typedef struct CaWorkerApi {
    uint32_t version;
    uint32_t size;
    uint32_t (*capacity)(void* scope);
    int32_t (*is_current_worker)(void* scope);
    // 1 transfers payload to run, which may have already returned. On 0 the
    // caller can immediately reclaim payload. No exceptions across the ABI.
    int32_t (*post)(void* scope, CaWorkerRun run, void* payload);
    // Stop admission and join accepted work from outside the scope's callbacks.
    void (*close_and_join)(void* scope);
} CaWorkerApi;
