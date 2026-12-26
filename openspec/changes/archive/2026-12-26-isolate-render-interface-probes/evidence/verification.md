# Verification Evidence: `isolate-render-interface-probes` (B2)

- **Date**: 2026-12-26
- **GPU**: NVIDIA GeForce RTX 4070 Laptop GPU (Vulkan 1.4.357 / D3D12)
- **Branch**: `002-vulkan-backend-renderinterface` (base commit `298446f6`)

## 1. Red Baseline (Before Implementation)

Command:
```powershell
python -B -O Tools/check_interface_encapsulation.py --self-test
python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo
```

Observed results:
- `--self-test`: `SELF-TEST PASS: clean + 4 negative mutations verified` (`exit=0`)
- Unpatched repository check: `FAIL: 42 interface encapsulation violation(s)` (`exit=1`):
  - 4 public-header violations (`Interface/RenderInterface/header/GraphCacheBudget.h:29` `CA_SHADER_LIFETIME_PROBES`; `Interface/RenderInterface/header/GraphDependencyProbe.h` forbidden file + `GRAPH_DEPENDENCY_PROBE_EXPORT` + `InstallGraphDependencyProbe`)
  - 36 `[tools-include]` violations across `D3D12RenderBackend` (16, including 2 line-1 UTF-8 BOM files) and `VulkanRenderBackendNew` (20)
  - 2 ordinary DLL export violations: `D3D12RenderBackend.dll` and `VulkanRenderBackend.dll` both exported `InstallGraphDependencyProbe` under `CA_SHADER_LIFETIME_PROBES:BOOL=OFF`.

## 2. Implementation Summary

- Moved all 5 test probe files to `Test/RenderProbes/` (`GraphDependencyProbe.h`, `GpuSyncTrace.h`, `TransientIntervalTrace.h`, `GpuSyncPlacement.h`, `GraphCacheBudgetProbe.inl`) and wired `Test/RenderProbes` as a PRIVATE include dir in root `CMakeLists.txt` strictly inside `if(CA_SHADER_LIFETIME_PROBES)`.
- Cleaned `Interface/RenderInterface/header/GraphCacheBudget.h` to retain only `Reading` and `Pressure` (zero probe macros or test hooks).
- Added backend-private bridges (`D3D12RenderBackend/private/Utils/BackendProbes.h`, `VulkanRenderBackendNew/private/Utils/BackendProbes.h`) with zero-include no-op stubs when `CA_SHADER_LIFETIME_PROBES` is OFF, and replaced all 36 `Tools/` relative includes and 6 `graph_dependency::` call sites + 2 `cache_budget::Observe` call sites across 22 backend files.
- Updated `Test/GPUBackendTester/Main.cpp`, `DeferredGraphsTest.inc`, and `ShaderImageDependencyTest.inc` so ordinary builds explicitly assert `GetProcAddress(..., "InstallGraphDependencyProbe") == nullptr` while still running all functional GPU workloads and pixel readback assertions, and probe builds retain 100% of dependency trace assertions.
- Added `--with-probes` to `build.py` (defaulting `CA_SHADER_LIFETIME_PROBES:BOOL=OFF` for ordinary `build.bat` / `build.py` runs) and updated `Tools/audit_d3d12_buffer_pool.py` and `Tools/transient_intervals.py` probe source hash paths.

## 3. Ordinary Build Verification (`CA_SHADER_LIFETIME_PROBES=OFF`)

### Build & Bindings
- `.\build.bat --offline-fetch --with-tracy --render-fixtures`: `BUILD SUCCESSFUL` (53 interfaces, 0 stub/coverage/surface/ABI issues).
- `python build.py --config Debug --offline-fetch --with-tracy`: `BUILD SUCCESSFUL` (53 interfaces, 0 issues).

### DLL Exports (RelWithDebInfo Ordinary Build)
- `D3D12RenderBackend.dll`: `['CompileShaderLibrary', 'GetShaderLibraryAssembler', 'InstallGraphAnnotations', 'InstallGraphSubmissionProbe', 'TryInit']`
- `VulkanRenderBackend.dll`: `['CompileShaderLibrary', 'GetShaderLibraryAssembler', 'InstallGraphAnnotations', 'InstallGraphSubmissionProbe', 'SetBatchSubmissionControl', 'SetValidationLogFile', 'TryInit']`
- `InstallGraphDependencyProbe` and all other test-only probe symbols are absent from both DLLs.

### Guard & Functional Tests
- `python -B -O Tools/check_interface_encapsulation.py --self-test`: `PASS` (`exit=0`, clean + 4 negative mutations including UTF-8 BOM)
- `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: `PASS: 0 interface encapsulation violations` (`exit=0`)
- `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug`: `PASS: 0 interface encapsulation violations` (`exit=0`)
- `python -B -O Tools/check_gpu_sync.py --results tmp/b2-normal-sync-... --normal`: `PASS` (`exit=0`, both `d3d12` and `vulkan`)
- `GPUBackendTester.exe --backend d3d12|vulkan --test TestShaderImageDependency --headless 1`: `PASS` (`exit=0`, both backends)
- `python Tools/run_gpu_regression.py` (Debug with validation layers): `quiet/vulkan: pass (16 tests)`, `quiet/d3d12: pass (16 tests)`, `0 visible windows / 0 foreground activations` (`exit=0`)
- `CoreTests.exe` (both RelWithDebInfo and Debug): `PASS` (`exit=0`)

## 4. Probe Build Verification (`CA_SHADER_LIFETIME_PROBES=ON`)

- Build: `python build.py --with-probes --offline-fetch --with-tracy` → `BUILD SUCCESSFUL`.
- `python -B -O Tools/check_interface_encapsulation.py --probe-build-dir out/build/x64-relWithDebugInfo`: `PASS: 0 interface encapsulation violations` (`exit=0`; confirms `InstallGraphDependencyProbe` and `TestGraphCacheBudget` are exported on both DLLs).
- `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` (negative check on probe build): `FAIL: 1` (`exit=1`, rejects `CA_SHADER_LIFETIME_PROBES:BOOL=ON`).
- `GPUBackendTester.exe --backend d3d12|vulkan --test TestShaderImageDependency --headless 1`: `PASS` (`exit=0`, both backends, full queue event trace verified).
- `python -B -O Tools/check_gpu_sync.py --results tmp/b2-probe-sync-...`: `PASS` (`exit=0`, cross-queue coverage + controls on D3D12 & Vulkan + D3D12 split & alias).
- `python -B -O Tools/check_gpu_queue_dependencies.py --results tmp/b2-probe-qdeps-...`: `PASS` (`exit=0`, `36 cases verified`).
- `python -B -O Tools/check_graph_cache_retirement.py --results tmp/b2-probe-cache-... --probes`: `PASS` (`exit=0`, `verified 24 isolated processes`).
- Restored ordinary configuration via `.\build.bat --offline-fetch --with-tracy --render-fixtures` → `BUILD SUCCESSFUL`, then re-verified ordinary guard (`exit=0`), `run_gpu_regression.py` (`exit=0`), and `CoreTests.exe` (`exit=0`).
