# Verification Summary — ASSET-05a (`separate-source-resources-and-runtime-assets`)

- **Date**: 2026-12-29
- **Scope**: Strict directory boundary separation (`CAResources/` pure source files vs `CAAssets/` all engine runtime assets), targeted `.gitignore`, `Tools/check_assets.py` boundary guard, `.cue` → `.aud` sourceless playback, sample migration (`PhysicsSandbox3D`, `Mesh3D`, `Ecs`), `EditorService` dual-root routing, and `Editor/main.cpp` headless mirror.

## Red Baseline
- `python -B Tools/check_assets.py --project Samples/PhysicsSandbox3D` → `EXIT=1` (6 `E_BOUNDARY_SOURCE_HAS_RUNTIME_ASSET` errors on `Sandbox.scene`, `*.cue`, `SandboxHud.rml`, `SandboxHud.rcss`).

## Final Verification Results (All PASS)
1. **Static Boundary & Asset Checks**:
   - `python -B Tools/check_assets.py --project Samples/PhysicsSandbox3D` → `PASS` (`source_files=12, asset_files=12, errors=0, broken_refs=0`)
   - `Samples/Mesh3D`, `Samples/Ecs`, `Samples/TwoPass2D`, `Samples/Empty` → all `PASS` (`errors=0`)
2. **Dual-Config Builds & Encapsulation**:
   - `python build.py --config RelWithDebInfo` → `BUILD SUCCESSFUL`
   - `python build.py --config Debug` → `BUILD SUCCESSFUL`
   - `python Samples/PhysicsSandbox3D/build.py` → `0 warnings, 0 errors, imported 4 .aud`
   - `python -B Tools/check_interface_encapsulation.py` (`RelWithDebInfo` + `Debug`) → `0 violations`
3. **Unit, Package, ECS & GPU Regression Suites**:
   - `CoreTests.exe` → `PASS`
   - `Test/EcsGame/EcsGameTests.csproj` → `PASS`
   - `Test/Audio/AudioPackageTests` (including `.cue` → `.aud` and sourceless `contentRoot=null` `CAAssets`-only playback) → `PASS`
   - `Test/RuntimeUI/RuntimeUiPackageTests` → `PASS`
   - `GPUBackendTester --headless 1 --backend vulkan/d3d12 --test TestPhysicsSandbox3D` → `PASS`
   - `Tools/run_gpu_regression.py` (`vulkan` + `d3d12`) → `16/16 PASS` each, 0 visible windows
4. **Dual-Gate Editor Launcher Verification**:
   - Quiet gate (`RelWithDebInfo` + `Debug`) → `PASS`
   - Real-desktop `--interactive --backends vulkan d3d12` → `8/8 PASS` each (verified `.scene` authoring lands in `CAAssets/` and not `CAResources/`, plus visual inspection of `06_game_docked_before.png` and `10_unity_asset_browser_maximized.png`).
