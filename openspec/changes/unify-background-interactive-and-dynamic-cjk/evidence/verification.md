# Verification Evidence: `ED-11` (`unify-background-interactive-and-dynamic-cjk`)

## 1. Build & Binding Lock Verification
- `python build.py --config RelWithDebInfo`: **BUILD SUCCESSFUL**
- `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`: **0 diff**
- `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: **PASS (0 violations)**

## 2. Dynamic CJK Glyph Atlas & Background Isolation Tests (`GPUBackendTester`)
- `GPUBackendTester.exe --backend vulkan --test TestImGuiDynamicCjk --headless 1`: **PASS** (rare CJK `饕餮鎏` U+9955/992E/938F absent on frame 0 -> registered on frame 1 -> rebuilt & uploaded on same `GPUGraph` on frame 2 -> 0 rebuilds on steady frame 3, `FindGlyphNoFallback` hit, GPU readback pixels non-whitebox and distinct from `"???"` control)
- `GPUBackendTester.exe --backend d3d12 --test TestImGuiDynamicCjk --headless 1`: **PASS**
- `GPUBackendTester.exe --backend vulkan --test TestWindowBackgroundIsolation --headless 1`: **PASS** (`SetNoActivateMode(true)` zero OS focus theft + `SetSyntheticInputIsolated(true)` synthetic Focus/Move/Key/Button press & release)
- `GPUBackendTester.exe --backend vulkan --test TestImGuiBinding --headless 8`: **PASS**
- `GPUBackendTester.exe --backend d3d12 --test TestImGuiBinding --headless 8`: **PASS**

## 3. Quiet & Background Interactive Gates
- `python -B Tools/check_project_manager.py`: **PASS** (`cjk_glyph_coverage=PASS (519 unique CJK chars covered)`, dual-backend headless, 0 CEF)
- `python -B Tools/test_command_bus_cli.py`: **PASS** (all 6/6 checks passed, release zero-pipe vs development auto-pipe preserved)
- `python -B Tools/check_standalone_player.py`: **PASS** (TwoPass2D + PhysicsSandbox3D + pruned_export + pkg03 purity on Vulkan & D3D12)
- `python -B Tools/check_standalone_player.py --interactive` (default `--input-mode background`, Vulkan & D3D12, zero OS focus theft verified continuously via `GetForegroundWindow()` + GPU-readback `player.screenshot`):
  - Vulkan: `1_launch_and_hud=PASS`, `2_wasd_jump_gameplay=PASS (diff=13.93)`, `3_hud_button_click_pause_menu=PASS (centerDiff=73.08)`, `4_slider_drag_button_resume_and_esc_toggle=PASS (sliderDiff=8.13, btnDiff=75.60, escDiff=75.32)`, `5_resize_minimize_restore_and_clean_exit=PASS (resized=942x493)`
  - D3D12: `1_launch_and_hud=PASS`, `2_wasd_jump_gameplay=PASS (diff=13.92)`, `3_hud_button_click_pause_menu=PASS (centerDiff=73.01)`, `4_slider_drag_button_resume_and_esc_toggle=PASS (sliderDiff=8.13, btnDiff=75.83, escDiff=75.31)`, `5_resize_minimize_restore_and_clean_exit=PASS (resized=942x493)`

## 4. Pending Final Batch Gate
- Task 3.1 (Debug build + explicit `--input-mode foreground` desktop gate + `check_external_project.py` + `check_editor_launcher.py` full dual-gate) will be completed in the final Batch G+H verification pass before archive.
