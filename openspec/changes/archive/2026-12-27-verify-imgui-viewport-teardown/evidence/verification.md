# Verification Evidence: `verify-imgui-viewport-teardown` (B5)

Date: 2026-12-27  
Hardware: NVIDIA GeForce RTX 4070 Laptop GPU (Windows, Vulkan 1.4.357 / D3D12)

## 1. Red Baselines

1. Before hardening `IMGUIContext.cpp`:
   - `out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --headless 1 --test TestImGuiTeardown` crashed with `ACCESS_VIOLATION (0xC0000005)` (`exit 1`) on unguarded `ReleaseViewportContext(nullptr)` / uninitialized `p_WindowSystem` / null `mainWindowHandle`.
2. After hardening `IMGUIContext.cpp` (before D3D12 `WaitIdle` closed-window sweep):
   - `TestImGuiTeardown` passed on Vulkan (`vkTear=0`) and failed on D3D12 (`dxTear=1`): `TestImGuiTeardown: OS window count did not return to baseline after main-window Release()`, exposing that `RenderBackend_D3D12::m_WindowContexts` retained strong `shared_ptr<IWindow>` references to closed windows until the next unrelated `ExecuteGraph` or backend `Release()`.

## 2. Implementation Summary

- `IMGUIContext/header/IMGUIContext/IMGUIContext.h`:
  - Default-initialized `p_WindowSystem = nullptr` and `p_RenderBackend = nullptr`.
  - Added read-only `bool IsViewportPoolEmpty() const` (with `mutable m_ViewportContextPool`).
- `IMGUIContext/IMGUIContext.cpp`:
  - `Initialize(...)`: Added precondition checks (`p_RenderBackend`, `p_WindowSystem`, `mainWindowHandle`, `initializeGraph`) and `try/catch` rollback calling `Release()`.
  - `Release()`: Guarded `p_WindowSystem` callbacks and `viewport` / `pWindowHandle` pointers, cleared `m_AgentCaptureTexture`, and invoked `p_RenderBackend->WaitIdle()` after `ImGui::DestroyContext` so closed swapchain windows release immediately on both backends.
  - `ImGui_Impl_DestroyWindow` & `ReleaseViewportContext`: Guarded null `viewport`, `viewportContext`, `pContext`, and `pWindowHandle`.
- `D3D12RenderBackend/private/RenderBackend_D3D12.cpp`:
  - Swept closed (`WindowShouldClose()`) entries from `m_WindowContexts` inside `WaitIdle()` after GPU drain completes.
- `Test/GPUBackendTester/ImGuiTeardownTest.inc` + `Main.cpp` + `TestSuites.inc`:
  - Added `TestImGuiTeardown` covering all 4 teardown paths (uninitialized/unlinked & double `Release`, partial init failures with null window/graph, normal main window double `Release`, and multi-viewport secondary OS window direct `Release`).

## 3. Verification Results

- Debug build (`python build.py --config Debug --no-configure --offline-fetch --with-tracy`): `BUILD SUCCESSFUL`
  - `TestImGuiTeardown` (Vulkan & D3D12): `exit 0` (all 4 subcases `PASS`; 0 Vulkan VUID errors, 0 D3D12 Debug Layer errors)
  - `TestImGuiBinding --headless 10` (Vulkan & D3D12): `exit 0`
  - `TestImGuiDockingSceneView --headless 1` (Vulkan & D3D12): `exit 0`
  - `TestImGuiMultiViewport --headless 1` (Vulkan & D3D12): `exit 0`
  - `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug`: `PASS`
- RelWithDebInfo build (`.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`): `BUILD SUCCESSFUL`
  - `TestImGuiTeardown`, `TestImGuiBinding --headless 10`, `TestImGuiDockingSceneView --headless 10`, `TestImGuiMultiViewport --headless 10` (both Vulkan & D3D12): all `exit 0`
  - `python Tools/run_gpu_regression.py`: `exit 0` (`quiet/vulkan: pass (16 tests)`, `quiet/d3d12: pass (16 tests)`)
  - `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: `PASS`
