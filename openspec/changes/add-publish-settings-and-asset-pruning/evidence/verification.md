# PKG-02 (`add-publish-settings-and-asset-pruning`) Verification Evidence

- **Date**: 2026-12-31
- **Status**: `PENDING_INTERACTIVE_DESKTOP_VERIFY` (All automated builds, unit tests, static/CJK/encapsulation checks, dual-backend pruned standalone player E2E, and dual-config quiet gates **PASS**; pending Batch D dual independent final review & unlocked desktop `--interactive` gate before archival).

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
