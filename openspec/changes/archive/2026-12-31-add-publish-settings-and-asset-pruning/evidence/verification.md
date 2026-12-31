# PKG-02 (`add-publish-settings-and-asset-pruning`) Verification Evidence

- **Date**: 2026-12-31
- **Status**: `PASS` (All dual-config builds, unit tests, static/CJK/encapsulation checks, dual-backend pruned standalone player E2E, dual-config quiet gates, dual-backend real-desktop `--interactive` gates with visual screenshot inspection, and dual independent final reviews **PASS**).

## 1. Dual-Config Build & Binding Lock Verification
- `python build.py --config RelWithDebInfo`: **PASS** (`BUILD SUCCESSFUL`, `check_bindings.py`: 53 interfaces, 7 reverse, 603 physical slots, 0 issues).
- `python build.py --config Debug`: **PASS** (`BUILD SUCCESSFUL`, `check_bindings.py`: 53 interfaces, 7 reverse, 603 physical slots, 0 issues).
- `git diff -- IMGUIContext/header/ Tools/CodeGen/binding-methods.lock Tools/CodeGen/interface-ids.lock`: **empty (0 bytes changed)**.

## 2. Unit Tests, Static & Encapsulation Gates
- `python -O -B Tools/test_export_freeze.py`: **PASS** (`EXIT=0`).
- `python -O -B Tools/test_export_pruning.py`: **PASS** (`EXIT=0`, cycles, moved GUID `.mesh`/`.aud`, custom `.dlg -> .tex`, `.cue`/`.aud`, `.rml`/`.rcss`/fonts incl. CSS comments & `@import` & in-root `../` non-escape, `alwaysInclude`, fail-closed seeds, `publish` priority, `--backend d3d12` without `--default-backend` compat, `--no-fullscreen` override, control-char title rejection, non-export non-empty & `Scripting/` & Junction refusal, `--report-json`).
- `python -O -B Tools/test_check_assets.py`: **PASS** (`EXIT=0`).
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release`: **PASS** (`EXIT=0`, incl. `EditorPublishSettingsTests` covering unknown nested `publish` keys preservation, Play-mode export rejection, ancestor junction refusal & concurrent re-entry).
- `dotnet run --project Test/Audio/AudioPackageTests/AudioPackageTests.csproj -c Release`: **PASS** (`EXIT=0`).
- `out/build/x64-{relWithDebugInfo,debug}/bin/CoreTests.exe`: **PASS** (`EXIT=0`).
- `Tools/check_interface_encapsulation.py --build-dir out/build/x64-{relWithDebugInfo,debug}`: **PASS** (`0 violations`).

## 3. Quiet Launcher, Project Manager (CJK) & Standalone Player Pruning E2E Gates
- `Tools/check_project_manager.py --exe out/build/x64-{relWithDebugInfo,debug}/bin/CascadedEditor.exe`: **PASS** (`cjk_glyph_coverage=PASS (406 unique CJK chars covered)`, dual-backend headless, 0 CEF).
- `Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (`pruned_export=PASS (kept=12, pruned=5, savedBytes=313, title/fullscreen manifest verified)`, `pruned_sandbox3d (vulkan/d3d12)=PASS (1280x720, bins=262, hudB=149.7 vs skyB=219.0, 0 visible)`).
- `Tools/check_editor_launcher.py --exe out/build/x64-{relWithDebugInfo,debug}/bin/CascadedEditor.exe`: **PASS** (clean-env quiet gates, 0 lingering processes, 0 temp leaks).

## 4. Real-Desktop Interactive Gate, Visual Inspection & Dual Independent Final Reviews
- `python -O -B Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive --backends vulkan` & `--backends d3d12`: **PASS** (11/11 on both Vulkan & D3D12: DPI 1.25, maximize 2560x1511, minimize/restore, custom resize, SendInput pick + RGB Gizmo `gizmoPixels=47`, orbit/wheel/frame keys, docked Game Play input/pause/step `popupWindows=0`, Unity Asset Browser, 0 graph errors).
- `python -O -B Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo --interactive --backends vulkan d3d12`: **PASS** (5/5 on both Vulkan & D3D12: zero-arg launch & HUD `1280x720`, WASD+Space gameplay `diff=7.63/8.84`, HUD pause menu click `centerDiff=76.03`, slider drag `8.13` + resume `78.45/78.46` + Esc `77.74/77.75`, resize `942x493` & clean exit).
- **Visual Screenshot Inspection**: Verified Vulkan & D3D12 `03_picked_gizmo.png`, `07_game_docked_after.png`, `10_unity_asset_browser_maximized.png`, and `standalone-shots-{vulkan,d3d12}/03_pause_menu_clicked.png` (crisp 3D scene, RuntimeUI Chinese HUD & pause menu modal, zero missing glyphs, zero clipping).
- **Dual Independent Final Reviews**: Execution & Acceptance Reviewer (`PASS`, 0 Blocking / 0 Major) and Implementation, Regression & Adversarial Reviewer (`PASS`, 0 Blocking / 0 Major) both signed off after commit `04e052a0` remediation (plus `941a0999` test filename fix).
