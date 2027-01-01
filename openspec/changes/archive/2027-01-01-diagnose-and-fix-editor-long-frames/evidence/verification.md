# PERF-01 Verification Evidence

- **Build**: `out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe` & `out/build/x64-debug/bin/CascadedEditor.exe` (0 errors, 0 `CA_BIND()` lock diffs)
- **Harness**: `python -B Tools/check_editor_frame_pacing.py --matrix --duration-s 30 --assert-steady-ge100-zero`
- **Root-Cause Fixes Landed (zero weakened assertions, zero `CA_BIND()` changes, zero `GraphSlotCount` changes)**:
  1. `Scripting/Managed/Editor/EditorService.cs`: Added `(fullPath, Length, LastWriteUtcTicks)` metadata cache (`s_shaderSourceCache`, normalized `fullKey` eviction) in `TryCollectShaderSourceFiles()`. `Editor.ServiceEvents` P95 dropped from `15.4–16.9 ms` to `0.059–0.089 ms` (~200× improvement).
  2. `Scripting/Managed/Editor/CefPanelHost.cs`: Early exit in `WriteBlock()` when `s_readingsPath` is empty, eliminating the `13.77 ms` `Editor.CefReadings` spike and redundant native FFI queries.
  3. `Samples/PhysicsSandbox3D/CAResources/Game/SandboxRenderer.cs`: Cached procedural `LitMesh` instances (with per-frame pruning of unused geometry keys), cached `ShaderStruct` instances, fixed dynamic buffer `StageBuffer` diff-skip condition (`staticGeometry ? !entry.StaticUploaded : (entry.Bytes == null || !bytes.SequenceEqual(entry.Bytes))`), and merged all uploads into `frame.Graph` (eliminating extra synchronous `ExecuteGraphWithResult` submits). `Editor.RenderDocument` dropped from `5.10 ms/f` baseline to `0.96–1.36 ms/f`.

## 1. Before vs After — Full 7-Scenario Matrix (30s Steady Window, ~1842 steady frames / scenario)

| Scenario | Backend | CEF URL | Focus Stolen | ColdStart P50 / P95 / P99 / Max (`>50` / `>=100`) | Steady Before Max (`>50` / `>=100`) | Steady After P50 / P95 / P99 / Max (ms) | Steady After `>16.67` (`rate/m`) / `>50` (`rate/m`) / `>=100` (`rate/m`) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `1a_empty_vulkan` | Vulkan | `assets.html` | `0/311` | `16.46 / 57.22 / 227.14 / 416.99` (`4 / 2`) | `25.39` (`0 / 0`) | `16.48 / 19.02 / 20.59 / 22.52` | `687 (1361.1/m) / 0 (0.0/m) / 0 (0.0/m)` |
| `1b_empty_d3d12` | D3D12 | `assets.html` | `0/311` | `16.38 / 37.98 / 348.17 / 552.94` (`3 / 3`) | `24.87` (`0 / 0`) | `16.38 / 16.54 / 16.61 / 24.85` | `4 (7.95/m) / 0 (0.0/m) / 0 (0.0/m)` |
| `1c_sandbox_vulkan` | Vulkan | `assets.html` | `0/318` | `16.20 / 53.20 / 384.65 / 778.97` (`4 / 3`) | `50.91` (`1 / 0`) | `16.45 / 19.01 / 21.27 / 25.40` | `711 (1410.0/m) / 0 (0.0/m) / 0 (0.0/m)` |
| `1d_sandbox_d3d12` | D3D12 | `assets.html` | `0/305` | `16.44 / 27.27 / 222.97 / 405.77` (`3 / 2`) | `40.10` (`0 / 0`) | `16.37 / 16.52 / 16.58 / 36.94` | `5 (9.94/m) / 0 (0.0/m) / 0 (0.0/m)` |
| `2a_sandbox_vulkan_cef_blank` | Vulkan | `about:blank` | `0/319` | `16.35 / 49.18 / 363.30 / 708.20` (`3 / 3`) | `50.28` (`1 / 0`) | `16.45 / 18.50 / 20.45 / 23.56` | `695 (1377.8/m) / 0 (0.0/m) / 0 (0.0/m)` |
| `3a_empty_vulkan_hot_reload` | Vulkan | `assets.html` | `0/314` | `16.47 / 48.35 / 310.78 / 518.46` (`3 / 3`) | `20.28` (`0 / 0`) | `16.46 / 18.83 / 20.79 / 26.05` | `693 (1373.6/m) / 0 (0.0/m) / 0 (0.0/m)` |
| `3b_empty_vulkan_play_reload` | Vulkan | `assets.html` | `0/308` | `16.45 / 49.36 / 201.61 / 349.12` (`3 / 3`) | `21.32` (`0 / 0`) | `16.43 / 18.88 / 20.46 / 22.77` | `666 (1320.6/m) / 0 (0.0/m) / 0 (0.0/m)` |

**Key result**: Across all 7 scenarios (~12,900 steady frames total over 212s of continuous steady measurement), **`Steady > 50 ms = 0` (`0.0/m`)**, **`Steady >= 100 ms = 0` (`0.0/m`)**, and **`focus_stolen = 0`**!

## 2. Slowest-Frame Timeline & Lossless CAPF Attribution Summary

- **`1a_empty_vulkan`**: slowest steady frame `f=1193` (`22.52 ms` = `gpu 20.95` + `imgui 1.37` + `script 0.18`); CAPF shows `Editor.ServiceEvents` P95=`0.059 ms`, `Editor.RenderDocument` P95=`0.005 ms`, `contextWait` P95=`16.073 ms` (normal 60 Hz vsync pacing).
- **`1b_empty_d3d12`**: slowest steady frame `f=135` (`24.85 ms` = `script 17.78` + `imgui 3.67` + `gpu 3.35`, single early CEF/WebSocket tick); steady P99=`16.61 ms`, `Editor.ServiceEvents` P95=`0.089 ms`.
- **`1c_sandbox_vulkan`**: slowest steady frame `f=804` (`25.40 ms` = `gpu 22.64` + `imgui 2.60` + `script 0.11`, down from `50.91 ms` baseline!); `Editor.RenderDocument` self=`520.96 ms / 382f` = **`1.36 ms/f`** (vs `5.10 ms/f` baseline), `Editor.ServiceEvents` P95=`0.076 ms`.
- **`1d_sandbox_d3d12`**: slowest steady frame `f=282` (`36.94 ms` = `imgui 22.76` + `gpu 13.31` + `script 0.74`, single transient ImGui/DWM frame; all other steady frames `<= 23.32 ms`, P99=`16.58 ms`); `Editor.RenderDocument` self=`372.48 ms / 387f` = **`0.96 ms/f`**, `Editor.ServiceEvents` P95=`0.077 ms`.
- **`2a_sandbox_vulkan_cef_blank`**: slowest steady frame `f=990` (`23.56 ms` = `gpu 20.14` + `imgui 3.24`, down from `50.28 ms` baseline); confirms CEF `assets.html` vs `about:blank` gap eliminated after `.shlib` cache fix.
- **`3a_empty_vulkan_hot_reload`** & **`3b_empty_vulkan_play_reload`**: slowest steady frames `26.05 ms` (`f=134`, `script 22.24` during hot-reload) and `22.77 ms` (`f=854`, `gpu 21.82`); zero `>50 ms` and zero `>=100 ms` stalls.

## 3. Dual-Config & Dual-Gate Regression Summary

- `python build.py --config RelWithDebInfo` & `python build.py --config Debug`: **BUILD SUCCESSFUL** (0 errors, 0 `CA_BIND()` lock diffs).
- `python -B Tools/check_interface_encapsulation.py` (both `x64-relWithDebugInfo` & `x64-debug`): **PASS (0 violations)**.
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release` & `-c Debug`: **PASS (all suites)**.
- `python -B Tools/check_gpu_timing.py`: **PASS (2/2 backends, 0 issues)**.
- `python -B Tools/check_editor_launcher.py` (clean-env quiet): **PASS**.
- `python -B Tools/check_editor_launcher.py --interactive` (background, Vulkan & D3D12): **PASS**.
- `python -B Tools/check_editor_launcher.py --interactive --input-mode foreground` (Vulkan & D3D12 + visual screenshot check): **PASS**.
- `docs/backlog.md`: `[2026-12-17]` moved to `# 已解决记录`.
