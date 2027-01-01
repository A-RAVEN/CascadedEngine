# PERF-01 Baseline Evidence (Measure First)

- **Build**: `out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe` (commit `f4a4ffbf`, prior to any PERF-01 engine code changes)
- **Harness**: `Tools/check_editor_frame_pacing.py` (`--background-input`, `CASCADED_EDITOR_SLOW_FRAME_MS=0.001` full-frame capture, `CASCADED_EDITOR_NO_PREFS=1`, zero focus theft verified on every run)
- **Cold-start cutoff**: `bound <= 60` (matching original 2026-12-17 observation window); **Steady-state**: `bound > 60 && modalResize == 0`

## 1. Controlled Matrix Summary (`--matrix --duration-s 12`, 7 scenarios)

| Scenario | Backend | CEF URL | Focus Stolen | Cold Max (ms) | Cold >=100ms | Steady P50 / P95 / P99 / Max (ms) | Steady >16.67 / >50 / >=100 | Steady Stage Max (`script` / `imgui` / `gpu`) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `1a_empty_vulkan` | Vulkan | `assets.html` | `0/150` | `663.06` | `2` | `16.42 / 20.06 / 22.21 / 25.39` | `308 / 0 / 0` | `17.82 / 2.17 / 24.60` |
| `1b_empty_d3d12` | D3D12 | `assets.html` | `0/143` | `607.61` | `2` | `16.33 / 16.67 / 16.78 / 24.87` | `35 / 0 / 0` | `19.39 / 4.20 / 15.67` |
| `1c_sandbox_vulkan` | Vulkan | `assets.html` | `0/152` | `723.58` | `2` | `16.40 / 17.17 / 19.31 / 50.91` | `172 / 1 / 0` | `14.91 / 6.72 / 45.56` |
| `1d_sandbox_d3d12` | D3D12 | `assets.html` | `0/148` | `909.49` | `3` | `16.35 / 16.70 / 17.50 / 40.10` | `~60 / 0 / 0` | `27.59 / 8.16 / 12.88` |
| `2a_sandbox_vulkan_cef_blank` | Vulkan | `about:blank` | `0/154` | `812.13` | `3` | `16.42 / 17.02 / 17.41 / 50.28` | `174 / 1 / 0` | `15.15 / 6.20 / 47.00` |
| `3a_empty_vulkan_hot_reload` | Vulkan | `assets.html` | `0/148` | `622.71` | `2` | `16.43 / 16.95 / 17.13 / 20.28` | `161 / 0 / 0` | `16.43 / 2.46 / 17.26` |
| `3b_empty_vulkan_play_reload` | Vulkan | `assets.html` | `0/151` | `729.83` | `3` | `16.39 / 16.92 / 17.39 / 21.32` | `163 / 0 / 0` | `17.55 / 2.52 / 16.79` |

## 2. Lossless 128 MiB CAPF Attribution (`PhysicsSandbox3D`, Vulkan, 314 frames, 0 drops, `zones=18107`)

- **CAPF First Covered Frame**: `frame=2` (`--exec profiler.start` dispatches at `boundFrames >= 1`).
- **Measured Top Hotspots & Exact Root Causes**:
  1. **`Editor.ServiceEvents` (`max=96.36 ms`, `48.25 ms`, `46.61 ms` on `assets.html` vs `max=0.80 ms` on `about:blank` — 20×–120× gap)**:
     - Root cause: `EditorService.TryCollectShaderSourceFiles()` (`Scripting/Managed/Editor/EditorService.cs:2220-2270`) synchronously reads entire multi-megabyte `.shlib` binaries from disk and parses all shader metadata on the main thread on **every** `list-assets` / `RefreshAssetBrowserIfConnected` call with zero caching.
  2. **`Editor.RenderDocument` (`self=1602.65 ms` across 314 frames ≈ `5.10 ms/f` avg, `p95=11.99 ms`, `max=23.17 ms` on `PhysicsSandbox3D` vs `0.007 ms` on `Empty`)**:
     - Child-zone breakdown of the `23.17 ms` frame proved **`18.87 ms` is pure C# CPU time** before Vulkan `SubmitOutput` (`4.18 ms`) even starts!
     - Root cause in `Samples/PhysicsSandbox3D/CAResources/Game/SandboxRenderer.cs`: every single frame regenerates all procedural capsule/sphere/box meshes (`ProceduralMeshes.Create*`), byte-compares every vertex/index buffer (`SequenceEqual`), calls `FindShaderRootStructData`, allocates & disposes N native `Gfx.ShaderStruct`s, and submits a separate synchronous `GPUGraph` (`ExecuteGraphWithResult(upload)`) whenever camera or gizmo changes.
  3. **`Editor.CefReadings` (`13.77 ms` spike at `t=385ms`)**:
     - Root cause: `CefPanelHost.WriteBlock()` (`Scripting/Managed/Editor/CefPanelHost.cs:955`) runs on every `FrameReadingsDue` tick even when `s_readingsPath` is empty, making ~15 native FFI queries and building a 1600-char string only to discard it inside `Write()`.
  4. **Vulkan `contextWait` (`p95=42.5–43.9 ms`, steady `gpuExecute` spikes `45.56–47.00 ms` vs D3D12 `12.88–15.67 ms`)**:
     - Root cause verified in source: `RenderBackend_Vulkan.h:283` uses `GraphSlotCount = 2` (hard-tested by `Tools/check_gpu_sync.py:147` and `Tools/gpu_sync_sequence.py:42`), whereas D3D12 uses `deferredSlotCount = 4`. Because `check_gpu_sync.py` explicitly verifies `GraphSlotCount == 2` on Vulkan, we MUST NOT alter `GraphSlotCount`; instead, eliminating the redundant synchronous `ExecuteGraphWithResult(upload)` graph in `SandboxRenderer.cs` (merging uploads into `frame.Graph`) reduces per-frame graph pressure on Vulkan's 2 slots directly!
  5. **`Editor.AdvanceScripts` (`p95=0.006–0.018 ms`, `max=4.54 ms`)**:
     - Already non-blocking on idle and hot-reload (`3a` max steady `20.28 ms`, `3b` max steady `21.32 ms`, zero `>=100 ms` stalls).
