# ED-01 Verification Evidence (`harden-editor-responsiveness-and-acceptance`)

## 1. Red Baseline (Unmodified `04250e58`, Clean Env Stripped of `CASCADED_*`)

Measured on `out/build/x64-debug/bin/CascadedEditor.exe --project Samples/PhysicsSandbox3D --backend vulkan`:

| Run | Exit | Wall Time | Output Bytes | Diagnosis |
| --- | --- | --- | --- | --- |
| `--headless 5` | 0 | `4.39 s` | `42,568 B` | Before tick-6 CDP connect attempt |
| `--headless 15` | 0 | `21.70 s` | `88,425 B` | `+17.31 s` stall for 10 frames (15s CDP timeout in `CefPanelHost.EnsureCdp`), `+4,585.7 B/frame` Vulkan/host log flood |

Static defects verified on `04250e58`:
- `D3D12RenderBackend/private/RenderBackend_D3D12.cpp:720`: `CleanupWindowHandles()` invoked `itr->second->Release()` on `m_Semaphore(1)` (never acquired -> C++20 `binary_semaphore` overflow UB / Debug abort on closing Play/secondary windows).
- `IMGUIContext/IMGUIContext.cpp:2108, 1496, 1798`: `viewport->PlatformHandle = viewportContext` broke `FindViewportByPlatformHandle(window)`; `IgnoreWindowSizeEventFrame` updated in `GetWindowSize` instead of `SetWindowSize`; `2.0f / viewPort->Size` computed before `IsMinimized`/`<=0` guard.
- `WindowSystem/private/Window_Impl.cpp:192`: `WindowImpl::GetDpiScale()` returned literal `0.0f`.
- `Scripting/Managed/Editor/GameScriptCompiler.cs:32`: `nextScan = 0` triggered unsolicited background `build_project_shaders.py` + `dotnet build` on every startup.

## 2. Green Verification (Clean Env Stripped of `CASCADED_*`, `--headless 15` vs `--headless 35`)

| Config | Backend | 15f Time (Bytes) | 35f Time (Bytes) | Per-Frame Log Delta | `steadyP95FrameMs` | `steadyMaxFrameMs` | `.cascaded` Unchanged |
| --- | --- | --- | --- | --- | --- | --- | --- |
| RelWithDebInfo | vulkan | `2.39 s` (`20,836 B`) | `2.32 s` (`21,955 B`) | `56.0 B/f` (`< 256`) | `25.00 ms` | `194.80 ms`* | `True` (0 rebuilds) |
| RelWithDebInfo | d3d12 | `2.44 s` (`17,004 B`) | `3.30 s` (`18,074 B`) | `53.5 B/f` (`< 256`) | `40.17 ms` | `61.84 ms` | `True` (0 rebuilds) |
| Debug | vulkan | `4.34 s` (`23,825 B`) | `4.18 s` (`23,837 B`) | `0.6 B/f` (`< 256`) | `26.70 ms` | `27.33 ms` | `True` (0 rebuilds) |
| Debug | d3d12 | `4.13 s` (`18,625 B`) | `4.62 s` (`19,142 B`) | `25.9 B/f` (`< 256`) | `48.52 ms` | `49.93 ms` | `True` (0 rebuilds) |

*\*Note: Slow-frame watchdog confirmed the single RelWithDebInfo Vulkan outlier (`frame=23`, `cef=296.37ms`, `imgui=3.82ms`, `gpuExecute=0.97ms`) is the one-time asynchronous CEF renderer cold boot/first-paint arrival during uncapped headless execution.*

### Slow-Frame Watchdog Self-Test (`CASCADED_EDITOR_SLOW_FRAME_MS=1`)
- Exit code `0`
- C++ 5-stage diagnostic present on stderr: `[CascadedEditor][SlowFrame] ... windowPump=... mainPump=... scriptTick=... imgui=... gpuExecute=... modalResize=0` (`True`)
- C# 4-stage diagnostic present on stderr: `[CascadedHost][SlowTick] ... editorService=... cef=... scene=... game=...` (`True`)

## 3. Full Regression Matrix

- **Builds**: `python build.py --config RelWithDebInfo --render-fixtures` (PASS), `python build.py --config Debug --render-fixtures` (PASS), `python Samples/PhysicsSandbox3D/build.py` (PASS).
- **Interface Encapsulation**: `check_interface_encapsulation.py` on both `out/build/x64-relWithDebugInfo` and `out/build/x64-debug` -> **0 violations**.
- **CoreTests**: `RelWithDebInfo` PASS, `Debug` PASS.
- **GPU Quiet Regression**: `python -B Tools/run_gpu_regression.py --exe out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe` -> `quiet/vulkan: pass (16 tests)`, `quiet/d3d12: pass (16 tests)`, 0 visible windows / 0 foreground activations.
- **Standalone Editor Launcher**: `python -O Tools/check_editor_launcher.py` on both `RelWithDebInfo` and `Debug` -> PASS (2D + 3D + 4 negatives + zero lingering processes + zero temp leaks).
- **Editor / Multi-Viewport / CEF / Sandbox Suites**:
  - RelWithDebInfo Vulkan & D3D12: `TestImGuiMultiViewport`, `TestCefWebPanel`, `TestEditorImGuiShell`, `TestEditorAgentControl`, `TestPhysicsSandbox3D` -> **10/10 PASS**.
  - Debug D3D12 (Play window close `CleanupWindowHandles` UB regression): `TestEditorAgentControl`, `TestPhysicsSandbox3D` -> **2/2 PASS** (zero UB/abort).
- **C# Unit Suites**:
  - `Math3DTests` + `Math3DTests --negative` -> PASS
  - `GameInputTests` + `GameInputTests --script-compiler` (including `ProjectCompilerTests`) -> PASS
  - `PhysicsSandboxTests` -> PASS
