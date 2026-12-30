# Verification — ASSET-07 (`editor-auto-reimport-and-asset-hot-reload`)

- **Date**: 2026-12-30
- **Branch**: `main` (base `6794f8bc` after `ASSET-05`)
- **Bindings / Native ABI Drift**: 0 changes (53 interfaces / 597 slots fingerprint unchanged; zero C++ public header or `CA_BIND` edits).

## 1. Red-State Baseline

Before implementing `ASSET-07`:
- Editing or adding `.png`, `.obj`, or `.wav` under `CAResources/` while `CascadedEditor.exe` ran produced no automatic `.tex` / `.mesh` / `.aud` artifacts in `CAAssets/` (`GameScriptCompiler` watched only `.cs`, `.slang`, `.hslang`).
- External edits under `CAAssets/` did not automatically broadcast `assets-changed` to the asset browser or push hot-reload notifications to `AssetDatabase`, `AssetInspector`, `AudioSceneWorld`, `RuntimeUiContext`, or `Samples/Mesh3D` `SceneRenderer`.

## 2. Build & CodeGen Verification (Foreground `python build.py`)

| Config | Command | Result |
| --- | --- | --- |
| `RelWithDebInfo` | `python build.py --config RelWithDebInfo` | PASS (0 errors, 53 interfaces / 597 slots unchanged) |
| `Debug` | `python build.py --config Debug` | PASS (0 errors, 53 interfaces / 597 slots unchanged) |
| `Mesh3D` sample | `dotnet build Samples/Mesh3D/Scripting/Game/Cascaded.Game.csproj --nologo -p:NuGetAudit=false -p:GameHostAssembly=...` | PASS (0 warnings, 0 errors) |
| `PhysicsSandbox3D` sample | `python Samples/PhysicsSandbox3D/build.py` | PASS (0 warnings, 0 errors, imported 4 `.aud`) |

## 3. Unit, Package & Governance Verification

| Suite | Command | Result |
| --- | --- | --- |
| Managed Input / Asset / Auto-Reimport | `dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false` | PASS (incl. `AssetAutoReimportTests`: registration/reserved ext/conflict/ALC reload cleanup, PNG/OBJ auto-reimport, hash-skip, corrupt preservation & recovery, `.meta` trigger, file/dir rename & `I2` hash-verified mirror delete preserving hand-edited files, Play-mode deferral, inactive & active dirty `AssetInspector` doc protection) |
| Audio Package | `dotnet run --project Test/Audio/AudioPackageTests/AudioPackageTests.csproj -p:NuGetAudit=false` | PASS (incl. `TestAudioAutoReimportAndHotReload`: atomic `.wav` + `.meta` `forceMono` auto-reimport, corrupt `.wav` preservation, `AudioEngineRuntime` clip cache invalidation, `AudioSceneWorld` `AssetHotReloadHub` refresh) |
| RuntimeUI Package | `dotnet run --project Test/RuntimeUI/RuntimeUiPackageTests/RuntimeUiPackageTests.csproj -p:NuGetAudit=false` | PASS (incl. `TestAssetHotReloadHubPushReload`: push reload via `AssetHotReloadHub` updates document immediately with `PollHotReload == 0` afterward) |
| Native CoreTests (`RelWithDebInfo` & `Debug`) | `out/build/x64-{relWithDebugInfo,debug}/bin/CoreTests.exe` | PASS (both configs) |
| Interface Encapsulation (`RelWithDebInfo` & `Debug`) | `python -O -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-{relWithDebugInfo,debug}` | PASS (0 violations both configs) |
| Asset Policy & Static Check | `python -O -B Tools/test_check_assets.py` + `check_assets.py` on `PhysicsSandbox3D`, `Mesh3D`, `TwoPass2D` | PASS (0 errors, 0 broken refs across all 3 samples) |

## 4. Gate ① — Quiet E2E Gates (`python -O -B`, Clean Environment)

| Gate | Configs | Result |
| --- | --- | --- |
| `Tools/check_external_project.py` (incl. `[6b/10]` live PNG/OBJ auto-reimport, hash-skip, corrupt preservation & recovery on external `TwoDApp` + read-only SDK zero-write) | `RelWithDebInfo` & `Debug` | PASS (10/10 both configs, 0 SDK writes) |
| `Tools/check_editor_launcher.py` (clean-env quiet gate: 2D + 3D dual-backend, logDelta, watchdog, freshness, negatives, 0 visible) | `RelWithDebInfo` & `Debug` | PASS (both configs) |
| `Tools/check_project_manager.py` (CJK 229/229, negatives, dual-backend headless, 0 visible, 0 CEF) | `RelWithDebInfo` & `Debug` | PASS (both configs) |
| `Tools/check_standalone_player.py` (2D + 3D dual-backend, zero-bloat, zero-arg manifest, screenshots) | `RelWithDebInfo` | PASS |

## 5. Gate ② — Real-Desktop Interactive Gates (`--interactive`, Vulkan & D3D12)

| Gate | Command | Result |
| --- | --- | --- |
| Editor Interactive Gate | `python -O -B Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive --backends vulkan d3d12` | PASS (`vulkan` & `d3d12`: 1_initial_and_dpi through 8_clean_exit_and_scene_intact, 0 graph errors; note: initial single run hit a 1-frame `wait_scene_rt_sync` race on maximize before ImGui emitted post-maximize `shell_rect_sceneview`, clean on full rerun) |
| Project Manager Interactive Gate | `python -O -B Tools/check_project_manager.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive --backends vulkan d3d12 --shots-root tmp/pm-shots-b` | PASS (`vulkan` & `d3d12`: 1_launch_and_recent through 5_clean_exit_and_recent_persisted) |
| Visual Screenshot Inspection | Inspected `01_initial.png`, `03_picked_gizmo.png`, `07_game_docked_after.png`, `11_unity_asset_browser_context_menu.png` (Vulkan & D3D12) and `03_pm_filled.png`, `04_child_editor_3d.png` (Vulkan & D3D12) | PASS (scene geometry, RGB gizmo, docked Game HUD overlay, Unity-style asset browser & context menu, project manager form & handed-off 3D editor all verified visually) |
