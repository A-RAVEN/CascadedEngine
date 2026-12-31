# ED-10 (`add-editor-multi-select-asset-drop-and-prefs`) Verification Evidence

- **Date**: 2026-12-31
- **Status**: `PENDING_INTERACTIVE_DESKTOP_VERIFY` (All automated builds, binding lock checks, frontend build, unit tests, GPU headless regressions, static/CJK/encapsulation checks, external-project SDK E2E, and dual-config quiet gates **PASS**; pending Batch D dual independent final review & unlocked desktop `--interactive` gate before archival).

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
