# ED-02 Verification Evidence (`rebuild-editor-product-acceptance-and-governance`)

## 1. Clean-Env Quiet Gate (`python -O Tools/check_editor_launcher.py`)

Verified under `python -O` (proving `require()` cannot be stripped by bytecode optimization) with all inherited `CASCADED_*` variables stripped:

### RelWithDebInfo (`out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe`)
- `--help`, `negative_missing_project`, `negative_bad_project`, `negative_bad_backend`, `missing_initial_scene_safe`: **5/5 PASS**
- `TwoPass2D (vulkan)`: `35f, steadyMax=1.55ms, p95=1.55ms, bytes=19344, 0 visible` -> **PASS**
- `TwoPass2D (d3d12)`: `35f, steadyMax=4.88ms, p95=4.88ms, bytes=15039, 0 visible` -> **PASS**
- `PhysicsSandbox3D (vulkan)`: `35f, steadyMax=22.42ms, p95=22.42ms, logDelta=35.6B/f, total=21955B, 0 rebuilds, 0 visible` -> **PASS**
- `PhysicsSandbox3D (d3d12)`: `35f, steadyMax=21.78ms, p95=21.78ms, logDelta=19.1B/f, total=17581B, 0 rebuilds, 0 visible` -> **PASS**
- `slow_frame_watchdog_selftest` (`CASCADED_EDITOR_SLOW_FRAME_MS=1`): C++ 5-stage + C# 4-stage present -> **PASS**
- `atomic_reload_freshness (vulkan)`: newer `EditorProject.json` `gameAssembly` preferred and stale `.cascaded/shader-reload` `.shLib` invalidated atomically -> **PASS**
- `zero_lingering_processes` + `zero_temp_leaks`: **PASS**

### Debug (`out/build/x64-debug/bin/CascadedEditor.exe`)
- `--help` + 4 negative/fallback checks: **5/5 PASS**
- `TwoPass2D (vulkan)`: `35f, steadyMax=20.13ms, p95=11.26ms, bytes=22389, 0 visible` -> **PASS**
- `TwoPass2D (d3d12)`: `35f, steadyMax=30.79ms, p95=24.87ms, bytes=16972, 0 visible` -> **PASS**
- `PhysicsSandbox3D (vulkan)`: `35f, steadyMax=17.99ms, p95=16.48ms, logDelta=-11.8B/f, total=23505B, 0 rebuilds, 0 visible` -> **PASS**
- `PhysicsSandbox3D (d3d12)`: `35f, steadyMax=28.57ms, p95=23.98ms, logDelta=0.2B/f, total=18476B, 0 rebuilds, 0 visible` -> **PASS**
- `slow_frame_watchdog_selftest`, `atomic_reload_freshness`, `zero_lingering_processes`, `zero_temp_leaks`: **PASS**

## 2. Real Desktop Interactive Gate (`python -O Tools/check_editor_launcher.py --interactive`)

### Locked-Desktop Negative Check (`--simulate-blocked`)
- Command: `python -O Tools/check_editor_launcher.py --interactive --simulate-blocked --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --backends vulkan`
- Result: printed `ENVIRONMENT_BLOCKED: cannot acquire foreground focus for SendInput` and exited with code **`3`** -> **PASS**

### Live Unlocked Desktop Run (`--backends vulkan d3d12`, 125% Windows DPI `2560x1600`)
Command: `python -O Tools/check_editor_launcher.py --interactive --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --backends vulkan d3d12` (exit code `0`)

| Stage | Vulkan | D3D12 |
| --- | --- | --- |
| `1_initial_and_dpi` | `PASS (dpi=1.25, client=(1280,720), rt=1280x697)` | `PASS (dpi=1.25, client=(1280,720), rt=1280x697)` |
| `2_maximize_sync` | `PASS (elapsed=0.172s, client=2560x1511, rt=1916x1090)` | `PASS (elapsed=0.156s, client=2560x1511, rt=1916x1090)` |
| `3_minimize_restore` | `PASS (minCpu=0.000s/1s, restore=0.032s)` | `PASS (minCpu=0.016s/1s, restore=0.047s)` |
| `4_custom_resize` | `PASS (elapsed=0.140s, client=1102x633, rt=458x212)` | `PASS (elapsed=0.141s, client=1102x633, rt=458x212)` |
| `5_sendinput_pick_gizmo` | `PASS (selection=10000000-...-0001, gizmoPixels=44)` | `PASS (selection=10000000-...-0001, gizmoPixels=44)` |
| `6_sendinput_camera_and_keys` | `PASS (meanAbsDiff=15.76)` | `PASS (meanAbsDiff=15.76)` |
| `7a_play_input_resize_os_close` | `PASS` | `PASS` |
| `7b_play_inspector_stop` | `PASS` | `PASS` |
| `8_clean_exit_and_scene_intact` | `PASS` (`Sandbox.scene` byte-identical, 0 lingering) | `PASS` (`Sandbox.scene` byte-identical, 0 lingering) |

### Visual Inspection of Exported Keyframe Screenshots
Directly inspected via `read_file` on local `tmp/interactive-shots-{vulkan,d3d12}/{02_maximized,03_picked_gizmo,04_after_camera_drag}.png`:
- `02_maximized.png` (Vulkan & D3D12): Full `2560x1511` Unity-style 5-panel layout; SceneView fills center node 1:1 with crisp lit 3D sandbox geometry (ground, 30° ramp, 65° steep wall, crates, bouncy sphere, T-pillar, player capsule); bottom CEF Asset Browser shows `共 11 条 · 已连接` with crisp Chinese typography; zero white screen or clipping.
- `03_picked_gizmo.png` (Vulkan & D3D12): Custom `1102x633` window; `Ground` selected in Hierarchy, Inspector displays `Ground · 位置` (`0.000, -0.500, 0.000`) & `physics.box_collider`, SceneView renders bright R/G/B 3-axis Transform Gizmo on the picked entity.
- `04_after_camera_drag.png` (Vulkan & D3D12): Camera visibly orbited upward after real `SendInput` RMB drag, matching identically across Vulkan and D3D12.
- Observation: Offscreen mirror RT PNGs store ImGui's alpha-blended font pixels with `A < 255` over dark panel chrome (which looks brighter over white PNG viewers, unlike opaque CEF text and opaque swapchain presentation); non-blocking display artifact of alpha-preserved offscreen capture.

## 3. Full Regression & Governance Verification

- **Builds**: `RelWithDebInfo --render-fixtures`, `Debug --render-fixtures`, `Samples/PhysicsSandbox3D/build.py` -> **PASS** (binding audit `18 interfaces / 192 methods / 0 issues`).
- **CoreTests**: RelWithDebInfo PASS, Debug PASS.
- **Interface Encapsulation**: `check_interface_encapsulation.py` on both `RelWithDebInfo` and `Debug` -> **0 violations**.
- **GPU Quiet Regression**: `run_gpu_regression.py` -> Vulkan 16/16 PASS, D3D12 16/16 PASS.
- **Agent Control Regression**: `TestEditorAgentControl` (Vulkan & D3D12) -> **2/2 PASS**.
- **Governance Docs**: Updated `AGENTS.md`, `docs/unattended-batch-guide.md`, `docs/testing.md`, and `docs/ROADMAP.md`.
