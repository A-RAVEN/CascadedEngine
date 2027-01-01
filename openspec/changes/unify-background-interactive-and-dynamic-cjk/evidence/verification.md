# ED-11 Verification Evidence

- **Build**: `python build.py --config RelWithDebInfo` & `python build.py --config Debug` (**BUILD SUCCESSFUL**, 0 errors, 0 `CA_BIND()` lock changes).
- **Interface Encapsulation**: `python -B Tools/check_interface_encapsulation.py` on both `out/build/x64-relWithDebugInfo` & `out/build/x64-debug` (**PASS, 0 violations**).

## 1. Native Dual-Backend & Dual-Config Tests (`GPUBackendTester.exe`)

- **`TestImGuiDynamicCjk` (Vulkan & D3D12, RelWithDebInfo & Debug)**:
  - Verified rare CJK codepoints `饕餮鎏` (`U+9955`, `U+992E`, `U+938F`) absent from initial pre-baked atlas → Frame 1 registers 3 dynamic codepoints (`GetDynamicGlyphCount()==3`, `rebuilds==0`) → Frame 2 rebuilds before `ImGui::NewFrame()` and uploads RGBA32 texture via `PrepareDrawData(GPUGraph*)` (`rebuilds==1`) → Frame 3 steady (`rebuilds==1`), pixel oracle confirms non-`?`/non-whitebox (`brightRare=101`, `diffVsQuestion=257`, `atlas=1024x1024`).
  - Debug build caught missing monitor list in headless `BeginFrameForTest`; fixed in `IMGUIContext::NewFrame()` (fallback `ImGuiPlatformMonitor`) + `ImGuiDynamicCjkTest.inc` (`UpdateSystem()`).
- **`TestWindowBackgroundIsolation` (RelWithDebInfo & Debug)**:
  - Verified `SetNoActivateMode(true)` zero OS foreground focus theft, `SetSyntheticInputIsolated(true)` synthetic `Focus`/`Move`/`Key`/`Button` routing, `GetKeyTransitionCount(1, 'W')` / `GetKeyTransitionCount(2, 0)` odd/even transition counts, OS interference rejection (`WM_MOUSEMOVE`, `WM_KEYDOWN('A')`, `WM_KILLFOCUS` ignored while isolated), and `SetSyntheticInputIsolated(false)` restoring OS `WM_SETFOCUS`/`WM_KEYDOWN`/`WM_KEYUP` routing (`transitions >= 2`).
- **`TestImGuiBinding --headless 8` (Vulkan & D3D12, RelWithDebInfo & Debug)**: **PASS**.

## 2. Standalone Player CLI Truth-Table & Dual-Mode Interactive Gates

- **Adversarial Release CLI Truth-Table** (Release-exported `PhysicsSandbox3D/CascadedPlayer.exe`):
  - Zero args (`--headless 4`): 0 CommandBus pipes (`inst_files=[]`).
  - `--no-activate` alone: 0 pipes, 0 OS focus theft, 1 visible window.
  - `--enable-command-bus --no-activate`: pipe enabled, all 4 background input/screenshot commands (`input.mouse_move`, `input.key`, `window.state`, `player.screenshot`) strictly return `E_CMD_NOT_FOUND`.
  - `--background-input`: pipe enabled, 0 OS focus theft, synthetic input & `player.screenshot` (1280×720 PNG) pass; invalid args return `E_CMD_INVALID_ARGS`; minimized screenshot returns `E_WINDOW_MINIMIZED`.
- **`python -B Tools/check_standalone_player.py --interactive`** (default `background`, Vulkan & D3D12): **PASS** (5/5 each, 0 OS focus theft).
- **`python -B Tools/check_standalone_player.py --interactive --input-mode foreground`** (Vulkan & D3D12 + visual inspection of `03_pause_menu_clicked.png`): **PASS** (5/5 each).
- **`python -B Tools/check_editor_launcher.py`** (clean-env quiet) + **`--interactive`** (background, Vulkan & D3D12) + **`--interactive --input-mode foreground`** (Vulkan & D3D12 + visual screenshot inspection of `01_initial.png`, `02_maximized.png`, `03_picked_gizmo.png`, `12_engine_stats_monitor_live.png`): **PASS**.
- **`python -B Tools/check_project_manager.py`**: **PASS** (`519 unique CJK chars covered`, dual-backend headless, 0 CEF).
- **`python -B Tools/test_command_bus_cli.py`**: **PASS (6/6)**.
- **`docs/backlog.md`**: `[2026-11-30]` moved to `# 已解决记录`.
