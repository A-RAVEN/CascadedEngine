# Verification Evidence: `correlate-gpu-graph-timings` (`P5` / `PROF-01b`)

- **Gate Status**: `PENDING_INTERACTIVE_DESKTOP_VERIFY`
  - Unattended Quiet Gate: **PASS** (dual-config builds, zero-overhead ordinary `ExecuteGraph` static & pixel/query checks, bindable audit, dual-config encapsulation, dual-config `ProfilerTests`, CLI/HTML unit + E2E incl. real Vulkan & D3D12 `TestGpuProfilerCorrelation`, `TestGPUTiming`, standalone player, and dual-config editor launcher all passed).
  - Real Desktop Interactive Gate: **PENDING** (deferred until Batch E interactive verification before archival).

## Build & Contract Verification (Dual-Config)
- `python build.py --config RelWithDebInfo` & `python build.py --config Debug`: **BUILD SUCCESSFUL**
  - `check_bindings.py`: 54 interfaces / 7 reverse / 615 physical slots / 0 issues (`binding-methods.lock` and `interface-ids.lock` zero diff).
  - `Tools/CodeGen/check_bindable_audit.py`: 19 interfaces / 220 methods / 0 issues (`CRenderBackend::GetBackendIdentity` and `CRenderBackend::SampleClockCalibration` audited as `CA_BIND_SKIP`).
  - `Tools/check_gpu_timing.py`: **2/2 backends clean, 0 issues** (ordinary `ExecuteGraph` untouched).
  - `Tools/check_interface_encapsulation.py` (RelWithDebInfo & Debug): **0 violations** (zero new PE exports on `VulkanRenderBackend.dll` / `D3D12RenderBackend.dll`).

## Quiet Gate & Real Hardware Calibration Results
1. **`ProfilerTests.exe` (RelWithDebInfo & Debug)**: **PASS**
   - `GpuCorrelationHostGatingAndBoundedStorage`: verified composite key `(sessionId, backendInstanceId, backendGeneration, submissionId)`, reverse-order consumption, deep-copy independence (destroying source strings/objects before seal), duplicate submission rejection, cross-session rejection, tight-budget `BudgetDropped` within `maxBytes`, and **post-`FreeLibrary` host-gated `LateAfterSessionStop` rejection without dereferencing unloaded DLL pointers**.
2. **`python -O -B Tools/test_profiler_cli.py --e2e-build-dir out/build/x64-relWithDebugInfo`**: **PASS**
   - Unit 1–3: `CAPF` v1.0 pure-CPU backward compatibility verified 100%.
   - Unit 4: `CAPF` v1.1 GPU correlation verified exact reproducible calibrated projection, overlapping Direct+Compute queue union (`5000ns`) != parallel work sum (`7000ns`), expired/out-of-range calibration rejection (`calibration_out_of_range`), explicit uncalibrated reason preservation (`vk_calibrated_timestamps_extension_absent`), failed execution never zero-filled, `--strict` rejection (`rc=3`) on GPU budget drops, corrupt duplicate submission rejection (`rc=4`), and zero-CDN XSS-safe offline HTML GPU card.
   - E2E 5/5 (Real Vulkan): `CAPF v1.1 execs=2, passes=4, calibs=[('Direct', True, ''), ('Compute', True, '')]` (local Vulkan GPU/driver supports `VK_KHR_calibrated_timestamps` with `DEVICE` + `QUERY_PERFORMANCE_COUNTER` domains on both queues).
   - E2E 5/5 (Real D3D12): `CAPF v1.1 execs=2, passes=4, calibs=[('Direct', True, ''), ('Compute', True, '')]` (`ID3D12CommandQueue::GetClockCalibration` calibrated on both Direct and Compute queues).
3. **`GPUBackendTester.exe` Dual-Backend & Dual-Config**: **PASS**
   - `TestGpuProfilerCorrelation` (Vulkan & D3D12, RelWithDebInfo & Debug): verified 3-way control (OFF vs CPU-only byte-identical pixel readback + 0 GPU timing records on ordinary `ExecuteGraph`; explicit `ExecuteGraphTimedCorrelated` with reusable graph, reverse-order consumption, destroy-before-seal, duplicate rejection, post-`FreeLibrary` late rejection, and cross-session rejection).
   - `TestGPUTiming` (Vulkan & D3D12, RelWithDebInfo): **PASS**.
4. **`Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo`**: **PASS**
5. **`Tools/check_editor_launcher.py --exe ...` (RelWithDebInfo & Debug)**: **PASS**

## Pending Interactive Desktop Gate
Run in an unlocked interactive Windows desktop session before archival:
```powershell
python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive
```
