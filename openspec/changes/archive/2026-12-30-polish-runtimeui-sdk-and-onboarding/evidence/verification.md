# Verification Evidence — SDK-01 (`polish-runtimeui-sdk-and-onboarding`)

- **Date**: 2026-12-30
- **Base Commit**: `3bfbb6de` (after pre-execution independent review)

## 1. Red Baseline (Before Implementation, Commit `3bfbb6de`)

- Staged temporary read-only Engine SDK in `%TEMP%` and created external project `UiRed` via `<SDK>/tools/cascaded_project.py new --name UiRed --template 2d --packages RuntimeUI`:
  - `RED_SDK_HAS_SHADER=False` (`sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang` absent)
  - `RED_SDK_HAS_DOCS=False` (`sdk/docs/` absent)
  - `RED_PROJ_HAS_SHADER=False` (`CAResources/Shaders/RuntimeUi.slang` absent)
- Built and exported `UiRed`, ran `CascadedPlayer.exe --backend vulkan --headless 2`:
  - `RED_RENDER_OK=False`
  - `[托管侧] Game viewport 1: RuntimeUI shader 'Shaders/RuntimeUi' is not mounted.`

## 2. Dual-Config Build & Binding Fingerprint

| Command | Result |
| --- | --- |
| `python build.py --config RelWithDebInfo` | `BUILD SUCCESSFUL` (0 errors, `CA_BIND` fingerprint unchanged: 53 interfaces, 0 issues) |
| `python build.py --config Debug` | `BUILD SUCCESSFUL` (0 errors, `CA_BIND` fingerprint unchanged: 53 interfaces, 0 issues) |
| `dotnet build Packages/RuntimeUI/Cascaded.RuntimeUI.csproj -c Release -p:NuGetAudit=false` | 0 errors |
| `python Samples/PhysicsSandbox3D/build.py` | 0 errors (`GameScripts.dll` + 3 native DLLs + 4 `.aud`) |
| `python Test/RuntimeUI/build_gpu_fixture.py --build-dir out/build/x64-relWithDebugInfo` & `--build-dir out/build/x64-debug` | 0 errors |

## 3. Unit, GPU Readback, Encapsulation & Asset Checks

| Suite | Result |
| --- | --- |
| `dotnet run --project Test/RuntimeUI/RuntimeUiPackageTests/RuntimeUiPackageTests.csproj` | `PASS` (incl. `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` == `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang` byte parity & `RenderOverlay`/`RenderToTarget` null-arg guards) |
| `out/runtimeui/Release/RuntimeUiNativeTests.exe` | `PASS` |
| `GPUBackendTester.exe --backend vulkan --test TestRuntimeUiGpu --headless 1` (RelWithDebInfo & Debug) | `PASS` (Frames 1–2 overlay/click + Frame 3 `RenderToTarget` offscreen draw & composite + Frame 4 empty-UI-frame transparent clear + live null-target `ArgumentNullException` check; visually inspected `runtimeui-gpu-offscreen-vulkan.png` & `runtimeui-gpu-offscreen_empty_clear-vulkan.png`) |
| `GPUBackendTester.exe --backend d3d12 --test TestRuntimeUiGpu --headless 1` (RelWithDebInfo & Debug) | `PASS` (Frames 1–4 identical pixel parity) |
| `dotnet run --project Test/GameInputTests/GameInputTests.csproj` | `PASS` |
| `CoreTests.exe` (RelWithDebInfo & Debug) | `PASS` |
| `python Tools/check_interface_encapsulation.py` (RelWithDebInfo & Debug) | `PASS: 0 interface encapsulation violations` |
| `python Tools/check_assets.py` (`.`, `Samples/PhysicsSandbox3D`, `Samples/Mesh3D`) | `PASS` (`errors: 0`, `broken_refs: 0`) |

## 4. Pure Read-Only Engine SDK External E2E & Standalone Player

| Suite | Result |
| --- | --- |
| `python -O -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo` | `10/10 PASS` (747 staged SDK entries; `sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang` & `sdk/docs/{SDK-Quickstart.md,project-rendering.md,RuntimeUI.md}` verified, no `Ecs.md`; non-UI `EmptyApp`/`TwoDApp`/`ThreeDApp` zero `RuntimeUi.slang` pollution; `[7e/10]` `UiProbe` Vulkan & D3D12 first-frame 2D scene + Chinese HUD + slider drag `1.00`/`增益 1.00` + `BlocksGameplayInput` `0->1` + reset `0.50` + destroy/recreate `restart_resets=1` + `960x540` resize; `[9/10]` read-only SDK 0 added/removed/modified) |
| `python -O -B Tools/check_external_project.py --build-dir out/build/x64-debug` | `10/10 PASS` (719 staged SDK entries; identical `[7e/10]` dual-backend & `[9/10]` 0-write pass) |
| `python Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo` | `PASS` (`TwoPass2D` & `PhysicsSandbox3D` Vulkan/D3D12 + hostile manifest checks) |

## 5. Dual-Gate Editor Launcher & Visual Screenshot Inspection

| Gate | Result |
| --- | --- |
| `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe` | `PASS` (Vulkan & D3D12 clean-env quiet gate, 0 lingering processes, 0 temp leaks) |
| `python Tools/check_editor_launcher.py --exe out/build/x64-debug/bin/CascadedEditor.exe` | `PASS` (Vulkan & D3D12 clean-env quiet gate) |
| `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive` | `PASS` on `['vulkan', 'd3d12']` (all 11 interactive checks incl. DPI, maximize/minimize/resize, SendInput pick/gizmo/camera, docked Game Play with RuntimeUI HUD, asset browser; visually inspected `01_initial.png`, `07_game_docked_after.png` Vulkan & D3D12, `10_unity_asset_browser_maximized.png`) |

## 6. Dual Independent Review Remediation

- Both independent reviewers (`dad518ec` & `d48f6e1d`) caught 3 documentation issues on commit `af156917` (all runtime, GPU, SDK staging, and adversarial tests passed):
  1. `Packages/RuntimeUI/README.md` (`FeedViewportNavigation(in frame.Navigation)` → `CS8156` compile error on property): fixed to `FeedViewportNavigation(frame.Navigation)` and verified verbatim C# snippet compiles with 0 warnings / 0 errors against staged SDK.
  2. `Packages/RuntimeUI/README.md` (`ui.GetStats()` `DrawCalls` → actual field `LastDrawCount` / `LoadedDocuments`): fixed to match `RuntimeUiStats`.
  3. `docs/sdk-quickstart.md` (relative link `[RuntimeUI.md](RuntimeUI.md)` broken in source repo): switched to inline code `RuntimeUI.md` with source-repo path note (0 broken links in both source repo and staged `sdk/docs/`).

