# Verification Evidence: `async-d3d12-readback` (B3)

Date: 2026-12-27  
Hardware: NVIDIA GeForce RTX 4070 Laptop GPU (Windows, D3D12 / Vulkan 1.4.357)

## 1. Red Baseline (Before D3D12 Backend Changes)

- Command: `out/build/x64-debug/bin/GPUBackendTester.exe --backend d3d12 --test TestAsyncReadback`
- Result: `exit 1` — `Test TestAsyncReadback threw exception: TestGraphAllocation: Readback blocked synchronously on the gated GPU queue`

## 2. Implementation Summary

- `D3D12RenderBackend/private/ResourceManagment/FrameBoundResourceManager.h/.cpp`: Added `GPUFrameManager::SignalQueue(...)` reusing the monotonic queue timeline fence (`m_FrameCounterFence` / `m_ComputeCounterFence`), emitting `GS_EVENT("signal ...")` and `CA_GRAPH_DEPENDENCY_SIGNAL(...)` when probes are enabled.
- `Test/RenderProbes/GpuSyncTrace.h` & `D3D12RenderBackend/private/Utils/BackendProbes.h`: Added `GS_NON_GRAPH_SCOPE()` so non-graph readback trace events record `g=0` without polluting the preceding graph's execution id.
- `D3D12RenderBackend/private/RenderBackend_D3D12.h/.cpp`:
  - Introduced `D3D12AsyncReadbackState` (shared between `D3D12ReadbackToken` and `m_InFlightReadbacks`), releasing GPU objects strictly in `cmdList → allocator → staging → source → fence → device` order via `ComPtr::Reset()`, with non-blocking `IsReady()`, lock-free wait + defensive `dst.size()` check + immediate staging release in `Wait()`, idempotent `Reset()`, and `DrainInFlightReadbacksLocked()` in `RenderBackend_D3D12::Release()`.
  - Converted `Readback(ImageHandle, dst)` (external texture) and `Readback(BufferHandle, dst)` (DEFAULT heap external buffer) to true async GPU submission using GPU-side `QueueWait` + `SignalQueue` + `GPUResourceAccess::Publish(...)` (conflict=true for image layout transitions; conflict=false for read-only buffer copy). Preserved `UPLOAD`/`READBACK` fast path and backbuffer pre-present readback.
  - Preserved `readback-signal` quarantine in `Readback()` and moved `readback-wait` quarantine to `D3D12AsyncReadbackState::Wait()` via `QuarantineReadbackWaitFailure()`.
- `Test/GPUBackendTester/AsyncReadbackTest.inc` + `Main.cpp` + `TestSuites.inc`: Added `TestAsyncReadback` (5 subcases including `CASCADED_ASYNC_READBACK_SHUTDOWN=1`).
- `Test/GPUBackendTester/PooledBuffersTest.inc`: Updated `RunReadbackFailure` for `readback-wait` async wait quarantine semantics.

## 3. Verification Results

### Ordinary Builds (`CA_SHADER_LIFETIME_PROBES=OFF`)
- Debug build (`python build.py --config Debug --no-configure --offline-fetch --with-tracy`): `BUILD SUCCESSFUL`
  - `GPUBackendTester.exe --backend d3d12 --test TestAsyncReadback`: `exit 0` (`gated_nonblocking`, `overwrite_and_ephemeral`, `reset_and_dtor_without_wait`, `cross_queue_compute` all `PASS`; 0 D3D12 Debug Layer errors/warnings)
  - `CASCADED_ASYNC_READBACK_SHUTDOWN=1` `TestAsyncReadback`: `exit 0` (`backend_release_with_inflight_tokens=PASS`)
  - `TestReadback`, `TestBackbufferReadback`: `exit 0`
  - `CoreTests.exe`: `exit 0`
  - `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug`: `PASS: 0 interface encapsulation violations`
- RelWithDebInfo build (`.\build.bat --offline-fetch --with-tracy --render-fixtures`): `BUILD SUCCESSFUL`
  - `TestAsyncReadback` (normal + shutdown): `exit 0`
  - `python -B Tools/check_backbuffer_readback.py tmp/b3-bb`: `exit 0` (all D3D12 & Vulkan modes + mismatch controls verified)
  - `python Tools/run_gpu_regression.py`: `exit 0` (`quiet/vulkan: pass (16 tests)`, `quiet/d3d12: pass (16 tests)`)
  - `CoreTests.exe`: `exit 0`
  - `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: `PASS: 0 interface encapsulation violations`

### Probe Build (`python build.py --with-probes --offline-fetch --with-tracy`)
- `TestAsyncReadback` (normal + shutdown): `exit 0` (all 5 subcases including `gated_nonblocking=PASS`)
- `python -B -O Tools/check_d3d12_buffer_pool.py --results tmp/b3-pool3`: `exit 0` (`pooled`, `exclusive`, `growth`, `signal`, `readback-signal`, `readback-wait`, `rebuild`, `mixed`, `split` all passed with negative controls)
- `python -B -O Tools/check_gpu_sync.py --results tmp/b3-sync3`: `exit 0` (both D3D12 & Vulkan passed)
- Restored ordinary RelWithDebInfo (`CA_SHADER_LIFETIME_PROBES=OFF`) via `.\build.bat --offline-fetch --with-tracy --render-fixtures` and re-verified `check_interface_encapsulation.py` (`PASS`).
