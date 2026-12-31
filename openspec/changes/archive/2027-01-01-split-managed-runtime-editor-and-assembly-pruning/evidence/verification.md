# Verification Evidence: `split-managed-runtime-editor-and-assembly-pruning` (`PKG-03`)

- **Gate 1 (Clean-Env Quiet Gate)**: `PASS`
- **Gate 2 (Real-Desktop Interactive Gate)**: `PASS` (2027-01-01, `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive` — Vulkan & D3D12 11/11 checks PASS, key-state screenshots `01_initial.png` & `03_picked_gizmo.png` visually verified pixel-identical across both backends)
- **Dual Independent Final Review**: `PASS` (both Execution & Acceptance Reviewer and Implementation & Adversarial Reviewer signed off on `c01ee881..93e44f60`)

## Build & Binding Lock Verification
- `python build.py --config RelWithDebInfo --render-fixtures`: `BUILD SUCCESSFUL` (`check_bindings.py`: 53 interfaces, 7 reverse, 604 physical slots, 0 issues; `EngineApi.Bindings.cs` pure runtime + `EngineApi.Editor.Bindings.cs` editor bindings).
- `python build.py --config Debug --render-fixtures`: `BUILD SUCCESSFUL` (`check_bindings.py`: 53 interfaces, 604 physical slots, 0 issues).
- `git diff Tools/CodeGen/interface-ids.lock Tools/CodeGen/binding-methods.lock`: 0 changes (ABI v13 & 604 slots 100% preserved).

## Automated Quiet Gate Results
| Suite | Config / Scope | Result |
|---|---|---|
| `CoreTests.exe` | RelWithDebInfo | PASS |
| `GameInputTests` (incl. `EditorPublishSettingsTests` PKG-03 cases) | Release | PASS |
| `AudioPackageTests` | Release | PASS |
| `GameModuleTests` | Release | PASS |
| `NativeModuleTests` (`Test/Jolt/Managed/NativeModuleTests.csproj`) | Release build | PASS (builds cleanly against split `Scripting.Managed.dll`; runtime harness takes 3 native DLL paths) |
| `Tools/test_export_pruning.py` | `-O -B` | PASS |
| `Tools/test_export_assembly_pruning.py` | RelWithDebInfo & Debug (`-O -B`) | PASS (all 5 scenarios: real engine ECMA-335 + deps.json isolation, `*.DebugTools` prune, static `AssemblyRef` & P/Invoke `ModuleRef` fail-closed + cleanup, poisoned `.deps.json` + `resources`/`compile` sections + corrupted `BSJB` fail-closed, profile/glob-class/module rules & positive `development` module export) |
| `Tools/check_interface_encapsulation.py` | RelWithDebInfo & Debug | PASS (0 violations) |
| `Tools/check_project_manager.py` | RelWithDebInfo quiet | PASS (426 unique CJK chars covered, Vulkan & D3D12 headless, 0 CEF) |
| `Tools/check_standalone_player.py` | RelWithDebInfo quiet | PASS (2D/3D/pruned + 3-channel ECMA-335/deps.json purity + missing `Scripting.Editor.dll` fail-closed `rc=3`) |
| `Tools/check_editor_launcher.py` | RelWithDebInfo & Debug quiet | PASS |
| `GPUBackendTester.exe --backend vulkan --headless 10` (`TestReverseRoutes`, `TestImGuiBinding`, `TestEditorImGuiShell`, `TestCefWebPanel`, `TestEditorAssetBrowser`) | RelWithDebInfo | PASS (5/5) |
| `Tools/check_external_project.py` | RelWithDebInfo | PASS (10/10 incl. SDK staging, read-only invariant, hot-reload, ASSET-06, standalone export) |

## Real-Desktop Interactive Gate (`PASS`)
- Command: `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive`
- **Vulkan**: `1_initial_and_dpi` (`1280x720`, dpi=1.25), `2_maximize_sync` (`0.047s`, `2560x1511`), `3_minimize_restore` (`minCpu=0.000s/1s`), `4_custom_resize`, `5_sendinput_pick_gizmo` (`gizmoPixels=47`), `6_sendinput_camera_and_keys` (`orbitDiff=15.81`), `6b_file_close_and_empty_reopen`, `7a_docked_game_play_input_pause_step_focus` (`gamePixelDiff=12.20`, `popupWindows=0`), `7b_game_edit_preview_presets_and_popup_smoke`, `7c_unity_asset_browser_authoring_and_panel`, `8_clean_exit_and_scene_intact` (0 graph errors) — **ALL PASS**.
- **D3D12**: All 11/11 stages **PASS** (`gamePixelDiff=11.80`, `gizmoPixels=47`, `orbitDiff=15.81`, 0 graph errors).
- **Visual Screenshot Inspection**: Inspected `01_initial.png` and `03_picked_gizmo.png` on both Vulkan and D3D12 — crisp 3D scene, gizmo overlay, Inspector, Hierarchy, and CEF Asset Browser thumbnails confirmed intact and consistent across backends.
