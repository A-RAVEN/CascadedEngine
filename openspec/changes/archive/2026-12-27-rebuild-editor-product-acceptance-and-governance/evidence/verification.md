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
- **Agent Control Regression**: `TestEditorAgentControl --headless 1` (Vulkan & D3D12) -> **2/2 PASS**.
- **Governance Docs**: Updated `AGENTS.md`, `docs/unattended-batch-guide.md`, `docs/testing.md`, and `docs/ROADMAP.md`.

## 4. Dual-Reviewer Remediation & Post-Fix Re-Verification

All confirmed findings from the independent dual-subagent review (Reviewer A: 3 Major + 2 Minor; Reviewer B: 5 Minor) plus a real Win32 Chinese IME keyboard interception bug exposed by the strengthened Stage 6 `'F'` key assertion were fixed at root cause and re-verified:

1. **Vulkan Cold-Start External Descriptor Pre-Warm & Exact 10-Frame Steady Window** (Major 1):
   - Pre-warmed `RenderBackend_Vulkan::EnsureExternalDescriptorDevice()` inside `QueryExternalTextures()`, removing the one-time ~190ms D3D11 descriptor device creation hitch from steady frames.
   - Reverted `Editor/Main.cpp` steady-state window to exact `boundFrames > 10 && !modalResize` (`steadySamples == 25` on `--headless 35`) and added `steadySamples >= 20`, no unsolicited `"正在编译版本"`, and dual-backend `atomic_reload_freshness` (`vulkan` + `d3d12`) assertions to `Tools/check_editor_launcher.py`.
2. **Zero Vulkan `GraphError::Acquire` on Minimize/Restore** (Major 2):
   - `WindowImpl::GetWindowMinimized()` checks Win32 `::IsIconic()`, `VulkanWindowHandle::GetSizeSafe()` queries live Win32 `::GetClientRect()` (eliminating stale GLFW size vs live WSI extent mismatch on `SW_RESTORE`), `Editor/Main.cpp` skips zero-sized presents and checks `anyVisibleUnminimizedProcessWindow()`, and `--interactive` now asserts zero `"Vulkan ordinary graph failed"` / `"GraphError::Acquire"` log lines.
3. **Win32 IME Gating for SceneView & Play Keyboard Input** (caught by Reviewer A Minor 2):
   - On Simplified Chinese Windows (`HKL 0x08040804`), active Microsoft Pinyin IME intercepted `W/A/S/D/Q/E/R/F` as `VK_PROCESSKEY`, leaving `SceneView` and `Play` unresponsive to letter keys (`diff=0.00`).
   - Added generic `WindowInputSink::WantsTextInput(IWindow*)` (`IMGUIContext` overrides via `OwnsComposition || io.WantTextInput`) and `WindowImpl::SyncImeState()` (`ImmAssociateContextEx`) so IME is disabled by default on `SceneView`/Play windows and automatically re-enabled for ImGui text inputs and CEF web panels (`TestEditorAgentControl` Chinese IME `网` commit verified PASS).
4. **Play Window Transform Digest & DWM Visual Capture** (Major 3):
   - Added dimension-agnostic `scene_play_transforms_digest` in `ImGuiEditorShell.AgentShellSnapshot()` and DWM `BitBlt` PNG export (`06_play_before_input.png`, `07_play_after_input.png`, `08_play_after_resize.png`) with transform-digest + pixel-diff assertions (`> 1.5`) in `--interactive`.
5. **Lifecycle Polish** (Reviewer B Minors):
   - Guarded `GameSession` minimize/0x0 `WaitIdle()+ReleaseOutput()` behind `RenderViewport.HasLiveOutput`; reordered `EditorSceneView.Build()` to `WaitIdle()` before `ReleaseOutput()`; hardened `ModalSizeMoveTracker::Detach()`; cleaned stale `D3D12` semaphore comment.

### Post-Remediation Measured Results (`python -O`)
- **Quiet Gate (RelWithDebInfo)**: `TwoPass2D` vk `4.91ms` / d3d `40.84ms` (`samples=25`), `PhysicsSandbox3D` vk `42.18ms` / d3d `46.32ms` (`samples=25`, `0 rebuilds`), `atomic_reload_freshness` vk + d3d PASS -> **PASS**.
- **Quiet Gate (Debug)**: `TwoPass2D` vk `48.08ms` / d3d `51.83ms` (`samples=25`), `PhysicsSandbox3D` vk `23.02ms` / d3d `37.00ms` (`samples=25`, `0 rebuilds`), `atomic_reload_freshness` vk + d3d PASS -> **PASS**.
- **Blocked Guard**: `--simulate-blocked` exit code **`3`** -> **PASS**.
- **Live `--interactive` (RelWithDebInfo, Vulkan & D3D12, Chinese Windows 125% DPI)**:
  - Vulkan: `orbitDiff=15.76, wheelDiff=3.46, frameKeyDiff=12.82`, Play `digestChanged=True, playPixelDiff=13.48, resized=942x493`, **`0 graph errors`** -> **PASS**.
  - D3D12: `orbitDiff=15.76, wheelDiff=3.46, frameKeyDiff=12.83`, Play `digestChanged=True, playPixelDiff=13.57, resized=942x493`, **`0 graph errors`** -> **PASS**.
  - Visually inspected `04c_after_frame_key.png` and `06/07/08_play_*.png` on both backends via `read_file`: `'F'` frames `Ground` dead-center with RGB Gizmo; Play `W`/`Space` visibly moves and jumps the blue capsule onto the yellow crate; resized `942x493` Play viewport renders cleanly on both backends.
- **Full Regressions**: `CoreTests` (RelWithDebInfo & Debug) PASS; `check_interface_encapsulation.py` (RelWithDebInfo & Debug) 0 violations; `run_gpu_regression.py` 16/16 both backends PASS; `TestCefWebPanel`, `TestEditorAssetBrowser`, `TestEditorAgentControl --headless 1` (both backends) PASS; `check_roadmap.py` 0 errors; `openspec validate --all` 188/188 PASS.
