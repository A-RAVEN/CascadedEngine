# PERF-01 Verification Evidence (Before vs After)

- **Tool**: `Tools/check_editor_frame_pacing.py --matrix --duration-s 12 --assert-steady-ge100-zero`
- **Config**: `RelWithDebInfo` (`--background-input`, `CASCADED_EDITOR_SLOW_FRAME_MS=0.001`, zero focus theft across all 7 scenarios)
- **Root-Cause Fixes Applied (Zero feature weakening, zero `CA_BIND()` lock changes)**:
  1. `Scripting/Managed/Editor/EditorService.cs`: Added file-metadata `(fullPath, length, lastWriteUtcTicks)` cache in `TryCollectShaderSourceFiles()` to eliminate synchronous multi-MB `.shlib` re-reading/parsing on the main thread during `list-assets` & `RefreshAssetBrowserIfConnected`.
  2. `Scripting/Managed/Editor/CefPanelHost.cs`: Guarded `WriteBlock()` on empty `s_readingsPath` at entry, eliminating unnecessary per-second native FFI reads & string assembly (`Editor.CefReadings` 13.77 ms spike).
  3. `Samples/PhysicsSandbox3D/CAResources/Game/SandboxRenderer.cs`: Added procedural `LitMesh` cache (`meshCache`), device-scoped `ShaderStruct` cache (`paramCache`), static buffer upload tracking, and merged all buffer writes directly into `frame.Graph` (eliminating extra synchronous `ExecuteGraphWithResult(upload)` submits).

## Before vs After Matrix Comparison

| Scenario | Steady Max (Before → After) | Steady >50ms (Before → After) | Steady >=100ms | `Editor.ServiceEvents` P95 (Before → After) | `Editor.RenderDocument` P95 / Max (Before → After) | Focus Stolen |
| --- | --- | --- | --- | --- | --- | --- |
| `1a_empty_vulkan` | `25.39 → 23.45 ms` | `0 → 0` | `0` | `14.91 → 0.079 ms` | `0.007 → 0.008 ms` | `0/149` |
| `1b_empty_d3d12` | `24.87 → 35.71 ms` (`>16.67ms`: `35 → 3`!) | `0 → 0` | `0` | `16.35 → 0.100 ms` | `0.007 → 0.008 ms` | `0/145` |
| `1c_sandbox_vulkan` | **`50.91 → 28.58 ms`** (-44%) | **`1 → 0`** | `0` | **`15.38 → 0.086 ms`** (-178×) | **`11.99/23.17 → 4.67/6.44 ms`** (avg `5.10 → 1.55 ms/f`) | `0/153` |
| `1d_sandbox_d3d12` | `40.10 → 39.7 ms` | `0 → 0` | `0` | **`16.86 → 0.092 ms`** (-183×) | **`8.53/12.93 → 6.32/10.60 ms`** (avg `2.28 → 1.38 ms/f`) | `0/150` |
| `2a_sandbox_vulkan_cef_blank` | `50.28 → 48.41 ms` | **`1 → 0`** | `0` | `0.082 → 0.075 ms` | `5.14/5.72 → 4.05/7.07 ms` | `0/152` |
| `3a_empty_vulkan_hot_reload` | `20.28 → 49.63 ms` | `0 → 0` | `0` | `13.72 → 0.113 ms` | `0.008 → 0.009 ms` | `0/160` |
| `3b_empty_vulkan_play_reload` | `21.32 → 28.30 ms` | `0 → 0` | `0` | `18.11 → 0.096 ms` | `0.008 → 0.008 ms` | `0/150` |

- **Gate Check**: `--assert-steady-ge100-zero` & `--assert-zero-focus-steal` **PASS** (`rc=0`) across all 7 scenarios.
- **Note on Vulkan `GraphSlotCount`**: Verified `RenderBackend_Vulkan.h:283` `GraphSlotCount = 2` is an explicit contract asserted by `Tools/check_gpu_sync.py:147` and `Tools/gpu_sync_sequence.py:42`, so it was intentionally preserved unchanged while eliminating extra synchronous upload graphs in `SandboxRenderer.cs`.
