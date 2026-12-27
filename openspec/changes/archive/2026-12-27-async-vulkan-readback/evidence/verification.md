# Verification Evidence: `async-vulkan-readback` (B3b)

Date: 2026-12-27  
Hardware: NVIDIA GeForce RTX 4070 Laptop GPU (Windows, Vulkan 1.4.357 / D3D12)

## 1. Red Baseline (Before Vulkan Backend Changes, on commit `ef12e8f3`)

- Command: `out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --test TestAsyncReadback`
- Result: `exit 1` — `Test TestAsyncReadback threw exception: TestGraphAllocation: Readback blocked synchronously on the gated GPU queue`

## 2. Implementation Summary

- `VulkanRenderBackendNew/private/RenderBackend_Vulkan.h/.cpp` & `VulkanRenderBackendNew/private/Utils/BackendProbes.h`:
  - Added `VulkanAsyncReadbackState` shared between `VulkanReadbackToken` and `m_InFlightReadbacks` under strict lock ordering (`m_GraphExecutionMutex → m_GraphDeviceLifetime → state.mutex`), releasing command buffer (`FreeCommandBuffer`), VMA staging (`FreeBuffer`), optional fence, and source strong refs inside `CompleteAsyncReadback` / `DrainInFlightReadbacksLocked`, with `vmaInvalidateAllocation` + defensive `dst.size()` check before `memcpy`.
  - Converted `Readback(ImageHandle, dst)` (external texture) and `Readback(BufferHandle, dst)` (device-local external buffer) to true async submission via `SubmitGraphBatch(..., /*recordList=*/false)` (under `GS_NON_GRAPH_SCOPE()`), removing entry `PrepareImmediateAccess` and trailing `token->Wait()`, publishing `GraphAccess().Publish(true/false, completionPoints)` and adding `TRANSFER_WRITE → HOST_READ` barrier for buffer readback.
  - Preserved `!HasGraphTimeline()` `vk::Fence` async fallback, host-visible direct-map fast path (waiting on pending GPU writers if any), graphics queue ownership validation, and backbuffer pre-present readback.
- `Test/GPUBackendTester/AsyncReadbackTest.inc`: Allowed skipping only the timeline-based queue gate when `CASCADED_TEST_DISABLE_TIMELINE=1` so the Vulkan `vk::Fence` fallback path is directly exercised.

## 3. Verification Results

### Ordinary Builds (`CA_SHADER_LIFETIME_PROBES=OFF`)
- Debug build (`python build.py --config Debug --no-configure --offline-fetch --with-tracy`): `BUILD SUCCESSFUL`
  - `GPUBackendTester.exe --backend vulkan --test TestAsyncReadback`: `exit 0` (`gated_nonblocking`, `overwrite_and_ephemeral`, `reset_and_dtor_without_wait`, `cross_queue_compute` all `PASS`; 0 Vulkan validation errors, 0 VMA leaks)
  - `CASCADED_ASYNC_READBACK_SHUTDOWN=1` `TestAsyncReadback`: `exit 0` (`backend_release_with_inflight_tokens=PASS`)
  - `CASCADED_TEST_DISABLE_TIMELINE=1` `TestAsyncReadback` (normal + shutdown): `exit 0` (fence fallback verified)
  - `TestReadback`, `TestBackbufferReadback`: `exit 0`
  - `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug`: `PASS: 0 interface encapsulation violations`
- RelWithDebInfo build (`.\build.bat --offline-fetch --with-tracy --render-fixtures`): `BUILD SUCCESSFUL`
  - `TestAsyncReadback` (Vulkan normal + shutdown, D3D12 normal): `exit 0`
  - `python -B Tools/check_backbuffer_readback.py tmp/b3b-bb`: `exit 0`
  - `python Tools/run_gpu_regression.py`: `exit 0` (`quiet/vulkan: pass (16 tests)`, `quiet/d3d12: pass (16 tests)`)
  - `CoreTests.exe`: `exit 0`
  - `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: `PASS: 0 interface encapsulation violations`

### Probe Build (`python build.py --with-probes --offline-fetch --with-tracy`)
- `TestAsyncReadback` (Vulkan normal + shutdown): `exit 0` (all 5 subcases including `gated_nonblocking=PASS`)
- `python -B -O Tools/check_gpu_sync.py --results tmp/b3b-sync`: `exit 0` (D3D12 & Vulkan passed)
- `python -B -O Tools/check_gpu_queue_dependencies.py --results tmp/b3b-qdep`: `exit 0` (`36 cases verified`)
- Restored ordinary RelWithDebInfo (`CA_SHADER_LIFETIME_PROBES=OFF`) via `.\build.bat --offline-fetch --with-tracy --render-fixtures`.
