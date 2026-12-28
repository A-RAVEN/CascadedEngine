# Verification Evidence — `3D-08` (`track-stable-asset-references`)

Date: 2026-12-28

## 1. Implementation Scope

- **Godot 4 Hybrid Asset Identity (`Scripting/Managed/Assets/AssetMeta.cs`, `AssetIdentityIndex.cs`)**:
  - Engine-owned structured JSON assets (`.scene`, `[GameAsset]`) embed `"assetGuid"` directly in the top-level JSON header with zero `.meta` sidecar files.
  - External native source files (`.png`, `.obj`, `.slang`, etc.; excluding directories, `.cs`, `.meta`, `obj`/`bin`) use optional lightweight sidecar `<file>.meta` (`{ "formatVersion": 1, "guid": "<uuid-d>" }`).
  - `AssetIdentityIndex.Build(contentRoot)` performs read-only scanning (skips `obj`/`bin`/`ReparsePoint`) and exposes bidirectional `guid ↔ path` mappings alongside explicit `DuplicateGuids`, `OrphanMetas`, and `MalformedMetas` diagnostics.
- **Controlled Move, Duplicate Re-signing & `.meta` Sync (`AssetAuthoring.cs`, `AssetTypeCapabilities.cs`)**:
  - `RenameEntry` / `DeleteEntry` reject direct `.meta` manipulation and atomically synchronize sidecar `.meta` files with reparse-point guards.
  - Added `MoveEntry` (blocks self-nesting, root escape, collisions, reparse points, and syncs `.meta` + product root) and `DuplicateEntry` (forces fresh GUID on both header and `.meta` copies).
  - `SceneCreator` stamps `"assetGuid"` on newly created `.scene` files; `CreateDeclared` keeps exact legacy byte compatibility until identity is ensured.
- **Dual-Write References & Compatibility (`AssetRef.cs`, `GeneratedAssetCodec.cs`, `AssetEmitter.cs`, `SceneComponents.cs`, `SceneReferences.cs`, `Scene.cs`, `SceneCodec.cs`)**:
  - `AssetRef<T>` supports optional `Guid` and dual-write `{ "guid": "...", "path": "..." }` while keeping legacy bare string output when `Guid == null`.
  - Resolution order: GUID lookup → explicit conflict error → path fallback recovery → explicit missing diagnostic preserving original reference.
  - `SceneCodec` upgraded to `FormatVersion = 5` (reads v1–v5, writes v1–v4 unchanged when no v5 fields exist, writes v5 when `AssetGuid`/`MeshGuid`/`ShaderGuid` exist).
- **Editor, 3-Way Protocol Mirror & Static Validator (`PROTOCOL.md`, `EditorWeb/src/protocol.ts`, `EditorProtocol.cs`, `EditorService.cs`, `ImGuiEditorShell.cs`, `ReferenceFields.cs`, `EditorWeb/src/assets.ts`, `Tools/check_assets.py`, `Tools/test_check_assets.py`)**:
  - Purely additive `asset-authoring: move` synchronized verbatim across all 3 protocol mirrors (12 commands, 3 events, 12 error codes, protocol version 1).
  - `EnumerateAssets` hides `*.meta` sidecars; Asset Browser adds non-blocking「移动到目录…」DOM dialog; `MoveAsset` enforces `Play.Busy` and open-scene guards; `ReferenceFields.Draw` reads/writes dual-write references without breaking legacy `ReferenceTest.inc`.
  - `Tools/check_assets.py` provides offline read-only validation of duplicate GUIDs, orphan `.meta`, malformed `.meta`, and broken dual-write references.

## 2. Build & Automated Verification Results

| Check | Command | Result |
| --- | --- | --- |
| RelWithDebInfo full build + fixtures + EditorWeb | `python build.py --config RelWithDebInfo --render-fixtures` | **PASS** (0 errors, `tsc --noEmit && vite build` clean) |
| Debug full build + fixtures | `python build.py --config Debug --render-fixtures` | **PASS** (0 errors) |
| PhysicsSandbox3D sample build | `python Samples/PhysicsSandbox3D/build.py` | **PASS** (0 errors) |
| Native CoreTests (RelWithDebInfo & Debug) | `out\build\RelWithDebInfo\Test\CoreTests\CoreTests.exe` & `Debug` | **PASS** (0 failures) |
| Managed GameInputTests (incl. `AssetIdentityTests`) | `dotnet run --project Test\GameInputTests\GameInputTests.csproj --no-launch-profile` | **PASS** (0 C# compiler warnings; `PASS: AssetIdentityTests` + all prior suites) |
| Static asset validator unit tests | `python -B Tools/test_check_assets.py` | **PASS** (clean, duplicate GUID, orphan `.meta`, malformed `.meta`, broken ref) |
| Static asset validator on PhysicsSandbox3D | `python -B Tools/check_assets.py --project Samples/PhysicsSandbox3D` | **PASS** (0 errors) |
| Interface encapsulation audit (RelWithDebInfo & Debug) | `python -B Tools/check_interface_encapsulation.py --build-dir ...` | **PASS** (0 violations) |
| Dual-backend GPU regression | `python -B Tools/run_gpu_regression.py` | **PASS** (Vulkan 16/16, D3D12 16/16, 0 visible windows) |
| 12/12 headless editor GPU suites (Vulkan & D3D12) | `GPUBackendTester.exe --headless 1 --backend vulkan/d3d12 --run <12 suites>` | **PASS** (12/12 Vulkan, 12/12 D3D12, zero existing test assertions modified) |
| Quiet launcher gate (RelWithDebInfo & Debug) | `python -O Tools/check_editor_launcher.py --config RelWithDebInfo/Debug` | **PASS** (0 visible windows, 0 lingering processes, 0 temp leaks) |

## 3. Notes

- Zero C++ native interface or binding changes (`IResource`, `IResourceFactory`, `CodeGen` outputs untouched).
- Interactive real-desktop `--interactive` verification for both `3D-08` (`asset-authoring: move`) and `3D-09` (`scene-asset-action: instantiate-scene`) will additionally be executed as part of the combined dual-gate acceptance in `3D-09`.
