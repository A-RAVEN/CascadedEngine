# Verification Evidence: `add-editor-debug-draw-and-pbr-3d-template` (`ED-12`)

Date: 2027-01-02

## 1. Summary of Implemented Scope
- `Scripting/Managed/DebugDraw3D.cs` & `Scripting/Managed/ProjectRendering.cs`:
  - Pure-data `DebugLineVertex` (28 B), bounded dual-channel `DebugDraw3D` (`MaxVerticesPerChannel = 65536`, 9 primitives: `DrawLine`, `DrawRay`, `DrawCross`, `DrawBox`, `DrawWireSphere`, `DrawCapsule`, `DrawCone`, `DrawFrustum`, `DrawGrid`, 0 B steady-state GC allocation on `Clear()`), and `DebugDrawOptions` (`PreviewDefault` on Preview; always `Disabled` on Game/Play).
  - Wired reusable per-viewport `DebugDraw3D`, `DebugDrawOptions`, and `LastDebugDrawVertexCount` into `RenderViewport` and `ViewportFrame`.
- `Packages/Rendering/`:
  - Added `Resources/Shaders/DebugLines.slang` and `DebugLineRenderer.cs` (`ETopology.eLineList`, cached depth-tested `ECompareOp.eLEqual`/`depthWriteEnable=false` + overlay pipelines with standard alpha blend, 2× growing vertex buffer with 4-frame deferred retire, single-graph `ScheduleData` upload, 0-pass/0-upload when empty).
  - Integrated Pass 5 into `ForwardPbrRenderer.cs` (after Pass 4 ToneMap, preserving debug rendering even on empty scenes) and automatic scene visualizations (`ShowGrid`, `ShowLights` via solved world matrices, `ShowCameras` via `entity.Camera` frustum).
- `Scripting/Managed/Editor/`:
  - `EditorPreferences.cs`: persisted all 6 `DebugDraw*` flags with backward-compatible defaults for legacy prefs files.
  - `ImGuiEditorShell.cs`: added top toolbar `[线框:开/关]` button (verified visually on both Vulkan & D3D12 screenshots), `视图` menu category toggles, and CommandBus `editor.debug_draw` RPC (zero static reference to `Cascaded.Rendering`).
  - `ProjectManagerShell.cs`: added `Rendering` (mandatory for `3d` template alongside `Math3D`) and `Animation` optional package checkboxes; `2d`/`empty` keep 0 optional packages by default.
- `Samples/ActionVerticalSlice3D/`:
  - Synced `DebugLines.slang`; published real slope IK targets & valid flag + bone world matrices + hero Jolt capsule through `ActionSliceGameState` (`ActionPlayerController.cs` → `ActionSliceRenderer.cs`) controlled by `ShowSkeletons`/`ShowColliders`.
- `Templates/3D/` & SDK tooling:
  - Upgraded `Templates/3D/` to out-of-the-box `Math3D;Rendering` `ForwardPbrRenderer` with deterministic `CAMH` v2 `CAAssets/Meshes/UnitCube.mesh` (tracked via `!CAAssets/Meshes/UnitCube.mesh`), `CAAssets/Materials/{Ground,Hero,Accent}.mat`, `Main.scene` (`DirectionalLight`, `EnvironmentLighting`, `MainCamera`, `MeshRenderer` + `PbrMaterialBinding`), and removed `BasicLit.slang`.
  - Updated `Tools/cascaded_project.py` (`TEMPLATE_DEFAULT_PACKAGES["3d"] = ["Math3D", "Rendering"]` + non-overwriting `stage_missing_package_resources` in both `new` and `build`) and `Tools/stage_engine_sdk.py` (`DebugLines.slang` audit).

## 2. Executed Commands & Results

| Check | Config / Backend | Result | Key Metrics |
| --- | --- | --- | --- |
| `python -B build.py --config RelWithDebInfo` & `--config Debug` | Dual | PASS | 0 warnings / 0 errors on managed + native |
| `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` & `x64-debug` | Dual | PASS | 0 violations |
| `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release` & `-c Debug` | Dual | PASS | Includes `ED-12 DebugDrawAndTemplateTests` (28B vertex, 9 primitives, 65536 cap, 0B steady-state GC, `EditorPreferences` round-trip, `PKG-03` isolation, `Templates/3D` `UnitCube.mesh` + `.mat`) |
| `python -B Tools/check_action_vertical_slice.py --config RelWithDebInfo` (Vulkan editor) & `--config Debug --editor-backend d3d12` (D3D12 editor + Debug Layer) | Vulkan & D3D12 | PASS (All 4 stages) | `editor.debug_draw SceneView PASS`: Vulkan `defaultVerts=330 allVerts=504 offDiff=1.34 allDiff=1.53`; D3D12 Debug `defaultVerts=330 allVerts=504 offDiff=1.23 allDiff=1.42`, 0 Validation Errors; screenshots visually inspected |
| `python -B Tools/check_external_project.py` | RelWithDebInfo (Vulkan & D3D12) | PASS (10/10) | SDK staged (781 entries incl. `DebugLines.slang`), `TwoDApp` 0-pkg purity, `ThreeDApp` (`Math3D;Rendering`), `ThreeDJoltApp`, `ThreeDAudioApp`, live `.cs + ForwardPbr.slang` hot reload, standalone export & dual-backend player render |
| `python -B Tools/check_forward_pbr.py --config RelWithDebInfo` | Vulkan & D3D12 | PASS (12/12) | Zero regression, Vulkan/D3D12 MAD `0.00` |
| `python -B Tools/check_editor_launcher.py` (quiet gate) | Vulkan & D3D12 | PASS | Clean-env quiet gate, 0 lingering processes, 0 temp leaks |
| `python -B Tools/check_editor_launcher.py --interactive --input-mode foreground` | Vulkan & D3D12 | PASS | Full foreground `SendInput` + GPU readback loop incl. `editor.debug_draw` RPC round-trip & invalid-arg rejection; Vulkan & D3D12 screenshots visually verified (`[线框:开]` toolbar visible) |
| `git diff Tools/CodeGen/interface-ids.lock Tools/CodeGen/binding-methods.lock Samples/PhysicsSandbox3D` | — | PASS | Empty diff |
