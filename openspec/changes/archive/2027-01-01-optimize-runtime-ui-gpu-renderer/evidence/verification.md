# Verification Evidence: `optimize-runtime-ui-gpu-renderer` (`UI-PERF`)

## Summary

- **Change**: `optimize-runtime-ui-gpu-renderer` (`UI-PERF`)
- **Result**: **PASS** (Dual-config `RelWithDebInfo` + `Debug`, dual-backend `Vulkan` + `D3D12`, quiet + real-desktop `--interactive` gates)
- **Lockfile Impact**: **0 changes** (`Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock` untouched; 55 interfaces / 643 slots)

## Key Implementation Highlights

1. **Cross-Backend Per-Instance Draw Indexing (`TEXCOORD1`)**:
   - Updated both `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` and `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang` to read `uiParams.drawData[v.drawIndex]` via 4-byte per-instance vertex stream (`TEXCOORD1`, `VertexInputFormat.eR32_UInt`, `perInstance = true`, `DrawIndexed(..., firstInstance = i)`).
   - Verified 100% bit-exact Vulkan vs D3D12 pixel equivalence across all 6 test frames (`max_diff = 0`, `exact_equal = True`).
2. **Single-Graph Merged Uploads & Unified `StructuredBuffer<UiDrawData>`**:
   - Eliminated all `frame.Device.ExecuteGraphWithResult(upload)` synchronous extra submissions (`LastExtraUploadSubmissions == 0`).
   - Consolidated `whiteTexture`, compiled geometry VB/IB, RGBA8 textures, static sequential `drawIndexBuffer`, and 2x-growable `unifiedUniformBuffer` directly into `frame.Graph` using `ReadOnlySpan<byte>` overloads with content-equality skip.
3. **Texture-Keyed `ShaderStruct` Cache, `DrawCallBatch` Merging & Instance-Scoped Reflection Cache**:
   - Cached `ShaderStruct` by `textureId` (`0` for `whiteTexture`), invalidated automatically on texture release / unified buffer growth / `ResetSessionCache()` / `Dispose()`.
   - Merged contiguous same-texture `DrawCall`s into one `DrawCallBatch` while preserving explicit per-`DrawCall` `Scissor` (preventing Vulkan sticky scissor state).
   - Cached `structTypeName` on renderer instance lifetime (reset on `ResetSessionCache()` / `Dispose()`, zero per-frame `FindShaderRootStructData` or LINQ).

## Executed Verification Commands & Measured Results

| Check | Command | Result |
|---|---|---|
| Dual-Config Build (`RelWithDebInfo` & `Debug`) | `python build.py --config RelWithDebInfo` & `python build.py --config Debug` | **PASS** (0 warnings, 0 errors, 0 lock changes, `check_bindings.py` 0 issues) |
| Fixture & Sample Rebuild | `python -B Test/RuntimeUI/build_gpu_fixture.py` & `python -B Samples/PhysicsSandbox3D/build.py --build-dir out/build/x64-relWithDebugInfo` | **PASS** |
| RuntimeUI GPU 220-Widget Batching & Negative-Origin Scissor (`RelWithDebInfo`, Vulkan + D3D12) | `GPUBackendTester.exe --backend vulkan/d3d12 --test TestRuntimeUiGpu --headless 1` | **PASS** — `[UI-PERF] steady-state 220-widget frame: draws=220+, batches=1, extraUploads=0, shaderStructAllocs=0`; negative-origin `.neg-clip` (`left=-50, width=100`) strictly clipped to `[0, 50)` and `.offscreen-clip` (`left=-120, width=80`) completely culled; all 6 PNG pairs Vulkan vs D3D12 **`max_diff=0`, `exact_equal=True`** |
| RuntimeUI GPU 220-Widget Batching & Negative-Origin Scissor (`Debug`, Vulkan + D3D12) | `out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan/d3d12 --test TestRuntimeUiGpu --headless 1` | **PASS** (`vk_dbg=0`, `dx_dbg=0`, identical metrics and negative-scissor pixel readback) |
| Dual-Config Interface Encapsulation | `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` & `x64-debug` | **PASS** (`0 violations` both configs) |
| Standalone Player Gate | `python -B -O Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo` | **PASS** (`PhysicsSandbox3D` HUD `hudB=140.9 vs skyB=219.0` identical on Vulkan & D3D12, normal & pruned) |
| External Read-Only SDK Gate | `python -B -O Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo` | **PASS** (10/10 incl. `[7e/10] SDK-01 external RuntimeUI E2E` on Vulkan & D3D12 and `[9/10]` read-only SDK zero-write invariant) |
| Editor Quiet Gate | `python -B -O Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe` | **PASS** |
| Command Bus & Monitor CLI Regression | `python -B Tools/test_command_bus_cli.py --build-dir out/build/x64-relWithDebugInfo` | **PASS** (6/6) |
| Real-Desktop Interactive Gate (Vulkan + D3D12) | `python -B -O Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive` | **PASS** (13/13 Vulkan + 13/13 D3D12 incl. `7d_engine_stats_monitor`, `7e_monitor_behavior_click_to_inspector`, & `7a/7b` Play/HUD via zero-focus-steal background input channel; key-state screenshots visually inspected; dual independent final reviews **BOTH PASS**) |
