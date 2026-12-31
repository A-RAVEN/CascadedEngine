# ED-10 (`add-editor-multi-select-asset-drop-and-prefs`) Verification Evidence

- **Date**: 2026-12-31
- **Status**: `PASS` (All automated builds, binding lock checks, frontend build, unit tests, GPU headless regressions incl. dual-backend `TestImGuiBinding`, static/CJK/encapsulation checks, external-project SDK E2E, dual-config quiet gates, dual-backend real-desktop `--interactive` gates with visual screenshot inspection, and dual independent final reviews **PASS**).

## 1. Dual-Config Build, Frontend Build & Binding Lock Verification
- `EditorWeb`: `npm run build` (`tsc --noEmit && vite build`): **PASS** (147ms).
- `python build.py --config RelWithDebInfo`: **PASS** (`BUILD SUCCESSFUL`, `check_bindings.py`: 53 interfaces, 7 reverse, 604 physical slots, 0 issues).
- `python build.py --config Debug`: **PASS** (`BUILD SUCCESSFUL`, `check_bindings.py`: 53 interfaces, 7 reverse, 604 physical slots, 0 issues).
- `Tools/CodeGen/binding-methods.lock`: exactly +1 physical slot (`imgui_display::IImGui::KeyModifiers`, 603 -> 604); `Tools/CodeGen/interface-ids.lock`: 0 changes; `openspec/changes/archive/2026-10-18-csharp-bindable-surface/evidence/bindable-audit.md` updated (44 `IImGui` methods / 214 total).

## 2. Unit Tests, GPU Headless & Encapsulation Gates
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release`: **PASS** (`EXIT=0`, incl. `EditorMultiSelectDropPrefsTests` covering unchanged `SceneInstance` preservation in mixed batch reparent, `ApplyBatchPositionOffset` float-overflow atomic rejection, ancestor junction refusal in `EditorPreferencesStore`, plus `EditorPublishSettingsTests`, `ReferenceTests`, `SceneUndoRedoTests`, `EditorLevelAuthoringTests`, `AssetArtifactCacheTests`).
- `dotnet run --project Test/Audio/AudioPackageTests/AudioPackageTests.csproj -c Release`: **PASS** (`EXIT=0`).
- `out/build/x64-{relWithDebugInfo,debug}/bin/CoreTests.exe`: **PASS** (`EXIT=0`).
- `Tools/check_interface_encapsulation.py --build-dir out/build/x64-{relWithDebugInfo,debug}`: **PASS** (`0 violations`).
- `out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe` (Vulkan & D3D12 × `TestImGuiBinding --headless 10`): **2/2 PASS** (native C++ FFI assertions verifying `IImGui::KeyModifiers()` across `0` / `Ctrl=1` / `Ctrl+Shift=3` / `Alt=4` / release=`0`).
- `out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe` (Vulkan & D3D12 × `TestEditorImGuiShell`, `TestEditorAssetBrowser`, `TestCefWebPanel`, `--headless 1`): **6/6 PASS**.

## 3. Quiet Launcher, Project Manager (CJK), External SDK & Spec Gates
- `Tools/check_project_manager.py --exe out/build/x64-{relWithDebugInfo,debug}/bin/CascadedEditor.exe`: **PASS** (`cjk_glyph_coverage=PASS (406 unique CJK chars covered)`, dual-backend headless, 0 CEF).
- `Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (incl. `pruned_export` & `pruned_sandbox3d` Vulkan/D3D12).
- `Tools/check_editor_launcher.py --exe out/build/x64-{relWithDebugInfo,debug}/bin/CascadedEditor.exe`: **PASS** (clean-env quiet gates, 0 lingering processes, 0 temp leaks).
- `python -O -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (10/10 steps, incl. zero-write read-only SDK invariant & ASSET-06/SDK-01/SCRIPT-01 E2E).
- `openspec validate --all`: **PASS** (210/210).
- `python Tools/check_roadmap.py`: **PASS** (`errors=0`).

## 4. Real-Desktop Interactive Gate, Visual Inspection & Dual Independent Final Reviews
- `python -O -B Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive --backends vulkan` & `--backends d3d12`: **PASS** (11/11 on both Vulkan & D3D12: DPI 1.25, maximize 2560x1511, minimize/restore, custom resize, SendInput pick + RGB Gizmo `gizmoPixels=47`, orbit/wheel/frame keys `orbitDiff=15.81 / wheelDiff=3.50 / frameKeyDiff=12.71`, docked Game Play input/pause/step `popupWindows=0`, Unity Asset Browser, 0 graph errors).
- `python -O -B Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo --interactive --backends vulkan d3d12`: **PASS** (5/5 on both Vulkan & D3D12).
- **Visual Screenshot Inspection**: Verified Vulkan & D3D12 `03_picked_gizmo.png`, `07_game_docked_after.png`, `10_unity_asset_browser_maximized.png`, and `standalone-shots-{vulkan,d3d12}/03_pause_menu_clicked.png` (Toolbar camera speed slider, Hierarchy drop root zone, Unity dual-pane asset browser, crisp 3D SceneView & docked Game HUD, zero missing glyphs).
- **Dual Independent Final Reviews**: Execution & Acceptance Reviewer (`PASS`, 0 Blocking / 0 Major) and Implementation, Regression & Adversarial Reviewer (`PASS`, 0 Blocking / 0 Major) both signed off after commit `04e052a0` remediation (plus `941a0999`).
