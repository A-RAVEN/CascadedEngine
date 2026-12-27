# Verification: Dimension-Agnostic Standalone Editor Launcher (`3D-15`)

Date: 2026-12-27

## Summary of Implementation

- Added standalone, project-agnostic, dimension-agnostic executable target `CascadedEditor` (`Editor/CMakeLists.txt`, `Editor/Main.cpp`, `Editor/GpuExports.cpp`, `Editor/gpu_exports.def`) wired into top-level `CMakeLists.txt`.
- `Editor/Main.cpp`:
  - Dispatches CEF helper subprocesses (`--type=...` via `CefWebViewDispatchSubprocess`) as the very first step in `main()` before CLI parsing or engine init.
  - Requires explicit `--project <dir>` (never hardcodes `Samples/PhysicsSandbox3D` or any 3D/physics package); supports `--scene`, `--assembly`, `--backend` (`vulkan` | `d3d12`), `--width`, `--height`, `--headless <frames>`, and `--help`.
  - Reads optional project-local `<project>/EditorProject.json` (`defaultScene`, `gameAssembly`) and respects existing `.cascaded/shader-reload/<backend>/current` releases when present.
  - Boots engine modules via `cacore::IModuleManager*` public contracts only (`ThreadManager`, selected render backend, `ShaderCompilerSlang`, `WindowSystem`, `IOManager_FS`, `CAGeneralReourceSystem`, `IMGUIContext`, `CSharpHost`, `CefWebView`), creates a hidden/unfocused window when `--headless <N>` is set, binds `IImGuiUI` via `IScriptHost::ResolveReverseInterface`, runs the full ImGui + SceneView + CEF loop, and performs clean ordered teardown (`CASCADED_EDITOR_STOP=1` -> drain ticks -> `SetFrameCallback(nullptr)` -> `WaitIdle()` -> `Shutdown()` -> `Release()`).
- `Scripting/Managed/Editor/ImGuiEditorShell.cs`:
  - Publishes `CASCADED_EDITOR_UI_HANDLE` during `Start()` and clears it on `Shutdown()`.
  - Adds one-shot `TryOpenInitialScene()` driven by `CASCADED_EDITOR_INITIAL_SCENE`; degrades safely with a readable diagnostic if the requested scene does not exist.
- `Tools/check_editor_launcher.py`:
  - Verifies `--help`, missing `--project`, nonexistent `--project`, invalid `--backend`, missing `--scene Missing.scene` safe degradation, pure 2D `Samples/TwoPass2D` (Vulkan & D3D12), 3D `Samples/PhysicsSandbox3D` auto-opening `Scenes/Sandbox.scene` (Vulkan & D3D12), zero visible windows during all headless runs, and zero lingering `CascadedEditor.exe` processes after exit.

## Red Baseline & Diagnostics Observed Before Fixes

1. Initial `Editor/Main.cpp` build caught `CAModuleManager::GetInstance<T>()` name hiding (fixed by routing through `cacore::IModuleManager*`).
2. Initial `Tools/check_editor_launcher.py` run hit `rc=2147483651` (`0x80000003`) because CEF helper subprocesses invoked `CascadedEditor.exe --type=...` and hit CLI argument parsing (fixed by dispatching `CefWebViewDispatchSubprocess` at the start of `main()`).

## Verification Commands & Results

1. **RelWithDebInfo Build (`CascadedEditor.exe` + `--render-fixtures`)**:
   - `.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures` -> `BUILD SUCCESSFUL` (52.9s).
2. **Debug Build (`CascadedEditor.exe` + `--render-fixtures`)**:
   - `python build.py --config Debug --offline-fetch --with-tracy` + `python build.py --config Debug --no-configure --offline-fetch --with-tracy --render-fixtures` -> `BUILD SUCCESSFUL` (63.2s).
3. **Standalone Editor Launcher Acceptance (RelWithDebInfo & Debug, Vulkan & D3D12, 2D & 3D)**:
   - `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe` -> `PASS`
   - `python Tools/check_editor_launcher.py --exe out/build/x64-debug/bin/CascadedEditor.exe` -> `PASS`:
     - `--help=PASS`
     - `negative_missing_project=PASS`
     - `negative_bad_project=PASS`
     - `negative_bad_backend=PASS`
     - `missing_initial_scene_safe=PASS`
     - `TwoPass2D (vulkan)=PASS (0 visible windows)`
     - `TwoPass2D (d3d12)=PASS (0 visible windows)`
     - `PhysicsSandbox3D (vulkan)=PASS (auto-opened Scenes/Sandbox.scene, 0 visible windows)`
     - `PhysicsSandbox3D (d3d12)=PASS (auto-opened Scenes/Sandbox.scene, 0 visible windows)`
     - `zero_lingering_processes=PASS (CascadedEditor.exe)`
4. **CoreTests (RelWithDebInfo & Debug)**:
   - `.\out\build\x64-relWithDebugInfo\bin\CoreTests.exe` -> exit `0`
   - `.\out\build\x64-debug\bin\CoreTests.exe` -> exit `0`
5. **Interface Encapsulation (RelWithDebInfo & Debug, incl. `CascadedEditor.exe`)**:
   - `python Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` -> `PASS: 0 interface encapsulation violations`
   - `python Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug` -> `PASS: 0 interface encapsulation violations`
6. **GPU Quiet Regression (Vulkan & D3D12)**:
   - `python Tools/run_gpu_regression.py` -> `quiet/vulkan: pass (16 tests), 0 visible windows / 0 foreground activations`, `quiet/d3d12: pass (16 tests), 0 visible windows / 0 foreground activations`.
7. **2D/3D Neutrality Check (`Editor/`)**:
   - Zero hits for `PhysicsSandbox3D|Math3D|Jolt|ThirdPerson|TransformGizmo` in `Editor/Main.cpp` and `Editor/CMakeLists.txt` -> `EDITOR_DIMENSION_AGNOSTIC=PASS`.
