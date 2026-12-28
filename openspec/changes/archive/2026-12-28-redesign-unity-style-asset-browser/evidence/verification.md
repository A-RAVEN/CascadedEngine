# ED-06 (`redesign-unity-style-asset-browser`) Verification Evidence

## Build Verification
- `python build.py --config RelWithDebInfo --render-fixtures`: **BUILD SUCCESSFUL** (`tsc --noEmit && vite build` 0 errors, `dist/assets.html` + `dist/assets/assets-*.js` built & copied to `out/build/x64-relWithDebugInfo/bin/editor-web`).
- `python build.py --config Debug --render-fixtures`: **BUILD SUCCESSFUL** (`EditorWeb` synced to `out/build/x64-debug/bin/editor-web`, 0 errors).
- `python Samples/PhysicsSandbox3D/build.py`: **BUILD SUCCESSFUL** (0 errors).

## Unit, Audit, GPU & Headless Editor Gates
- `out\build\x64-relWithDebugInfo\bin\CoreTests.exe` & `out\build\x64-debug\bin\CoreTests.exe`: **PASS** (exit 0).
- `dotnet run --project Test\GameInputTests\GameInputTests.csproj --no-launch-profile`: **PASS** (exit 0, including `AssetCapabilitiesTests`).
- `python Tools\check_interface_encapsulation.py` (RelWithDebInfo + Debug): **PASS** (0 violations).
- `python Tools\run_gpu_regression.py`: **PASS** (16/16 Vulkan + 16/16 D3D12, 0 visible windows / 0 foreground activations).
- `GPUBackendTester.exe --headless 1` (12/12 PASS across Vulkan & D3D12 with **zero** modifications to any existing DOM/drag/create test):
  - `TestImGuiDockingSceneView`, `TestEditorImGuiShell`, `TestCefWebPanel`, `TestEditorAssetBrowser`, `TestEditorAgentControl` (including `CreateMenuAsset.inc` & `ReferenceDrag.inc`), `TestPhysicsSandbox3D`.

## Dual-Gate Acceptance (Quiet Gate + Real Desktop Interactive Gate)
- **Quiet Gate (`RelWithDebInfo`)**: `python Tools\check_editor_launcher.py --exe out\build\x64-relWithDebugInfo\bin\CascadedEditor.exe` -> **PASS** (TwoPass2D & PhysicsSandbox3D Vulkan/D3D12, watchdog, freshness, negatives, 0 visible windows, 0 lingering processes, 0 temp leaks).
- **Quiet Gate (`Debug`)**: `python Tools\check_editor_launcher.py --exe out\build\x64-debug\bin\CascadedEditor.exe` -> **PASS**.
- **Blocked Desktop Red-State Self-Test**: `python Tools\check_editor_launcher.py --interactive --backends vulkan --simulate-blocked` -> **`ENVIRONMENT_BLOCKED` (exit code 3)** PASS.
- **Real Unlocked Desktop Interactive Gate (Vulkan + D3D12)**: `python Tools\check_editor_launcher.py --interactive --backends vulkan d3d12` -> **PASS (11/11 checks on both backends)**:
  - `1_initial_and_dpi`, `2_maximize_sync` (Vulkan 0.157s / D3D12 0.172s), `3_minimize_restore`, `4_custom_resize`, `5_sendinput_pick_gizmo`, `6_sendinput_camera_and_keys`, `6b_file_close_and_empty_reopen`, `7a_docked_game_play_input_pause_step_focus` (0 popup windows), `7b_game_edit_preview_presets_and_popup_smoke`, `7c_unity_asset_browser_authoring_and_panel` (live catalog/create folder+scene/empty-dir enumeration/rename/silent reveal/open-scene protection/delete + clean tree), `8_clean_exit_and_scene_intact` (0 graph errors, `Sandbox.scene` untouched).

## High-Resolution Visual Inspection (`read_file`, `MediaResolution: high`)
- Inspected `tmp/interactive-shots-vulkan/01_initial.png` (`1280x720`), `tmp/interactive-shots-vulkan/10_unity_asset_browser_maximized.png` (`2560x1511`), `tmp/interactive-shots-d3d12/01_initial.png` (`1280x720`), and `tmp/interactive-shots-d3d12/10_unity_asset_browser_maximized.png` (`2560x1511`):
  - Confirmed crisp Unity Project two-column layout on both backends and both window sizes: compact single-row top toolbar (`按路径过滤…`, `CAResources` breadcrumbs, `+ 新建`, `网格|列表`, zoom slider, `刷新`), left folder hierarchy sidebar (`CAResources` active highlight, `Game`/`Scenes`/`Shaders` amber folders, default-collapsed purple `.shLib` libraries), right icon-grid cards with crisp inline SVG icons (`C#`, scene cube, shader prism, folder, library, file) and Chinese kind labels, compact footer (`共 11 条` + `● 已连接`), zero clipping, zero overlap, zero visual regression.
