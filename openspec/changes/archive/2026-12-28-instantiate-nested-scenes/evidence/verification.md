# Verification Evidence — `3D-09` (`instantiate-nested-scenes`)

Date: 2026-12-28

## 1. Implementation Scope

- **Unified `.scene` Data Model & `SceneCodec` v5 (`Scripting/Managed/Scene/SceneInstanceLink.cs`, `Scene.cs`, `SceneCodec.cs`)**:
  - Zero `.prefab` format, zero second codec, zero duplicate builtin asset creator.
  - Added `SceneInstanceLink` (`SourceSceneGuid`, `SourceScenePath`, `InstanceId`, `SourceEntityId`, `Overrides`) and `SceneInstanceOverrides` constants, integrated into `Entity.SceneInstance` with deep copy in `Entity.Snapshot()`.
  - `SceneCodec` v5 reads/writes optional `"sceneInstance"` on entities while preserving exact v1–v4 format selection when no v5 fields exist, rejecting v5 fields in v1–v4 and malformed `sceneInstance` payloads with `SceneFormatException`.
- **Generic Sub-Scene Instancing & Recursive Sync (`Scripting/Managed/Scene/SceneInstancing.cs`)**:
  - `ExtractSubScene`: transitively collects selected entities and any entities referencing them in component JSON strings (dimension-agnostic), writes fresh `AssetGuid`, and optionally links source entities.
  - `Instantiate`: detects direct self-nesting (`A → A`), indirect cycles (`A → B → A`), and nesting depth overflow (`MaxNestingDepth = 16`) atomically before mutating target scene; allocates fresh runtime `Entity.Id` and shared `InstanceId`; generically remaps all component JSON string values matching source entity IDs while leaving external IDs untouched; applies optional `rootOffset` and default `"transform.position"` override on top-level roots.
  - `SyncScene`: resolves sources via `3D-08` `AssetIdentityIndex` (`SourceSceneGuid` first, `SourceScenePath` fallback), recursively syncs nested sub-scenes before propagating non-overridden fields to target entities (strictly idempotent; `UpdatedEntities`/`UpdatedFields` count only the target scene itself), preserves `Overrides`, and preserves entities intact with explicit diagnostics on missing source / cycle / GUID conflict.
  - `MarkOverride`, `RevertOverride`, `RevertAllOverrides`, `ApplyToSourceScene` (groups by `InstanceId`, reverse-remaps internal IDs back to `SourceEntityId`, atomically saves source `.scene`, syncs sibling instances), and `UnpackInstance`.
- **3-Way Protocol Mirror, Asset Browser & Inspector (`PROTOCOL.md`, `EditorWeb/src/protocol.ts`, `EditorProtocol.cs`, `EditorWeb/src/assets.ts`, `EditorSceneDocument.cs`, `ComponentInspector.cs`, `ImGuiEditorShell.cs`)**:
  - Purely additive `scene-asset-action: instantiate-scene` mirrored across all 3 protocol files (12 commands, 3 events, 12 error codes, protocol version 1).
  - Asset Browser adds「实例化到当前场景」in `.scene` context menu and details panel (keeping dblclick &「打开场景」unchanged).
  - Editor handles `instantiate-scene` (rejecting self-nesting & `Play.Busy`), non-destructively syncs sub-scene instances on open, automatically records `Overrides` on Inspector/Component/Gizmo commits, and provides Inspector「保存为子场景 (.scene)」「同步源场景」「应用到源场景」「还原覆盖」「解包」controls with source/override/diagnostic status.

## 2. Build & Dual-Gate Verification Results

### Gate ① — Quiet Automated Verification
| Check | Command | Result |
| --- | --- | --- |
| RelWithDebInfo build + fixtures + EditorWeb | `python build.py --config RelWithDebInfo --render-fixtures` | **PASS** (0 errors, `tsc --noEmit && vite build` clean) |
| Debug build + fixtures | `python build.py --config Debug --render-fixtures` | **PASS** (0 errors) |
| PhysicsSandbox3D sample build | `python Samples/PhysicsSandbox3D/build.py` | **PASS** (0 errors) |
| Native CoreTests (RelWithDebInfo & Debug) | `CoreTests.exe` (both configs) | **PASS** (0 failures) |
| Managed GameInputTests (incl. `AssetIdentityTests` & `SceneInstancingTests`) | `dotnet run --project Test\GameInputTests\GameInputTests.csproj --no-launch-profile` | **PASS** (`PASS: SceneInstancingTests`, `PASS: AssetIdentityTests`, all prior suites) |
| Static asset validator tests & PhysicsSandbox3D check | `python -B Tools/test_check_assets.py` & `Tools/check_assets.py --project Samples/PhysicsSandbox3D` | **PASS** (0 errors) |
| Interface encapsulation audit (RelWithDebInfo & Debug) | `python -B Tools/check_interface_encapsulation.py --build-dir ...` | **PASS** (0 violations) |
| Dual-backend GPU regression | `python -B Tools/run_gpu_regression.py` | **PASS** (Vulkan 16/16, D3D12 16/16, 0 visible windows) |
| 12/12 headless editor GPU suites (Vulkan & D3D12) | `GPUBackendTester.exe --headless 1 --backend vulkan/d3d12 --test <12 suites>` | **PASS** (24/24 PASS, zero existing assertions weakened) |
| Quiet launcher gate (RelWithDebInfo & Debug) | `python -O Tools/check_editor_launcher.py --exe out/build/.../CascadedEditor.exe` | **PASS** (RelWithDebInfo + Debug: 2D + 3D + watchdog + freshness + 0 lingering + 0 temp leaks) |
| Blocked desktop red-state self-test | `python -O Tools/check_editor_launcher.py ... --interactive --backends vulkan --simulate-blocked` | **PASS** (`ENVIRONMENT_BLOCKED`, exit code `3`) |

### Gate ② — Real Unlocked-Desktop Interactive Verification
- Command: `python -O Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive --backends vulkan d3d12`
- Result: **PASS on both `vulkan` and `d3d12`**:
  - `1_initial_and_dpi` through `7b_game_edit_preview_presets_and_popup_smoke`: **PASS** on both backends (including `Play.Busy` rejection of `asset-authoring: move` and `scene-asset-action: instantiate-scene`).
  - `7c_unity_asset_browser_authoring_and_panel`: **PASS** on both backends (`contextMenuDiff=1.63`), verifying `.scene` creation with embedded `"assetGuid"` & zero `.meta`, `rename`, `asset-authoring: move` preserving `"assetGuid"`, `scene-asset-action: instantiate-scene` adding `+2` entities to live `Sandbox.scene`, self-nesting rejection (`E_SCENE_EDIT`), open-scene/parent guards on rename/move/delete, clean delete, and live context menu via real `SendInput`.
  - `8_clean_exit_and_scene_intact`: **PASS** on both backends (`0` graph errors, `Sandbox.scene` byte-for-byte intact, `0` lingering processes).
- **High-Resolution Screenshot Inspection (`read_file` with `MediaResolution=high`)**:
  - Inspected `tmp/interactive-shots-vulkan/10_unity_asset_browser_maximized.png`, `11_unity_asset_browser_context_menu.png`, `tmp/interactive-shots-d3d12/10_unity_asset_browser_maximized.png`, `11_unity_asset_browser_context_menu.png`, plus a close-up Inspector crop:
  - Confirmed 3D SceneView renders cleanly, Hierarchy shows the 2 instantiated entities (`TempPropRoot`, `TempPropChild`), Inspector「子场景实例 (.scene)」section renders all Chinese labels and 4 buttons (`同步源场景`, `应用到源场景`, `还原覆盖`, `解包`, `覆盖字段：1`, `来源：...`) cleanly with zero missing glyphs, and bottom Unity-style dual-pane Asset Browser & right-click context menu render clearly without clipping or overlap on both Vulkan and D3D12.
