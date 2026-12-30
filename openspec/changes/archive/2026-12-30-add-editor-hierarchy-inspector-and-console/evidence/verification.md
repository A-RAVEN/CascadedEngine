# ED-09 (`add-editor-hierarchy-inspector-and-console`) Verification Evidence

Date: 2026-12-30  
Branch: `main` (base `27c5d637`)

## 1. Pre-Change Red Baseline
Verified prior to implementation:
- `RED_DELETE_CHECKS_PARENTID=False` / `RED_DELETE_CHECKS_PARENTENTITYID=True` (`EditorSceneDocument.DeleteSelectedEntity` missed `"ParentId"` children used by `PhysicsSandbox3D` / `Jolt`).
- `RED_IIMGUI_HAS_DRAGDROP=False`, `RED_IIMGUI_HAS_INDENT=False`.
- `RED_INSPECTOR_HAS_CAMERA=False`, `RED_VIEWPORT_HAS_SNAP=False`, `RED_HAS_CONSOLE_LOG=False`.

## 2. Method-Lock & Bindable-Audit Governance
- `python build.py --config Debug --update-methods`: updated `Tools/CodeGen/binding-methods.lock` with **only 4 new `imgui_display::IImGui` physical slots** (`376/384/392/400`: `BeginDragDropTextSource`, `AcceptDragDropTextTarget`, `Indent`, `Unindent`), total slots `599 -> 603`. `interface-ids.lock` and all other 52 interfaces remained byte-identical.
- Updated `openspec/changes/archive/2026-10-18-csharp-bindable-surface/evidence/bindable-audit.md` (`IImGui` `39 -> 43`, total `209 -> 213`).
- `check_bindings.py` reported `53 interfaces / 7 reverse / 603 physical slots / 0 mismatches / 0 issues` on both `RelWithDebInfo` and `Debug`.

## 3. Dual-Config Build & Samples
- `python build.py --config RelWithDebInfo` → `BUILD SUCCESSFUL`
- `python build.py --config Debug` → `BUILD SUCCESSFUL`
- `python Samples/PhysicsSandbox3D/build.py` → `0 warnings, 0 errors`
- `dotnet build Samples/Mesh3D/Scripting/Game/Cascaded.Game.csproj -p:GameHostAssembly=.../Scripting.Managed.dll` → `0 warnings, 0 errors`

## 4. Verification Results

| Gate / Suite | Command | Result |
|---|---|---|
| Math3D + Gizmo Snap + `SceneTransformMath` Parity | `dotnet run --project Test/Math3DTests/Math3DTests.csproj -p:NuGetAudit=false` & `-- --negative` | **PASS** (`transform_gizmo_3d=PASS`, `scene_transform_math_parity=PASS`, `negative_wrong_order_detected=PASS`) |
| Managed Level Authoring & Full C# Regression | `dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false` | **PASS** (`EditorLevelAuthoringTests`, `SceneUndoRedoTests`, `SceneInstancingTests`, `AssetAutoReimportTests`, `EntityBehaviorTests`, `AssetThumbnailTests`, etc.) |
| Native CoreTests (RelWithDebInfo & Debug) | `out/build/x64-{relWithDebugInfo,debug}/bin/CoreTests.exe` | **PASS** (2/2) |
| Interface Encapsulation Gate (Dual-Config) | `python Tools/check_interface_encapsulation.py --build-dir out/build/x64-{relWithDebugInfo,debug}` | **PASS** (`0 violations` both configs) |
| CJK + `⚠` Glyph Coverage & Project Manager Gate | `python -O -B Tools/check_project_manager.py --exe out/build/x64-{relWithDebugInfo,debug}/bin/CascadedEditor.exe` | **PASS** (`363 unique CJK chars covered` + `⚠`, incl. `SceneParentLinks.cs` & `SceneTransformMath.cs`, negatives, dual-backend headless, 0 CEF) |
| GPUBackendTester Dual-Config × Dual-Backend (16 runs) | `GPUBackendTester.exe --backend {vulkan,d3d12} --headless 10 --test {TestImGuiBinding,TestEditorImGuiShell,TestEditorAgentControl,TestPhysicsSandbox3D}` | **PASS** (16/16; includes new `IImGui` FFI drag-drop/indent probe & `Sandbox.scene` Hierarchy pixel compatibility) |
| Game Modules + Live Component Inspector (Dual-Backend) | `python Tools/check_game_modules.py --backend {vulkan,d3d12} --build-dir out/build/x64-relWithDebugInfo --component-inspector` | **PASS** (2/2; also resolved pre-existing `Probe.cs` `Items.Count` drift from `0d7e3ef2` and `ASSET-05a` `CAAssets` scene path drift in `check_game_modules.py`/`SceneComponentsTest.inc`/`ComponentInspectorTest.inc`) |
| External SDK & Template E2E (Dual-Config) | `python -O -B Tools/check_external_project.py --build-dir out/build/x64-{relWithDebugInfo,debug}` | **PASS** (10/10 both configs) |
| Standalone Player Gate | `python Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo` | **PASS** (`TwoPass2D` + `PhysicsSandbox3D` Vulkan & D3D12) |
| Editor Quiet Gate (Dual-Config) | `python Tools/check_editor_launcher.py --exe out/build/x64-{relWithDebugInfo,debug}/bin/CascadedEditor.exe` | **PASS** (RelWithDebInfo `logDelta=51.4/60.2 B/f`, Debug `logDelta=-5.0/15.8 B/f`, well under `< 256 B/f`; 0 visible, 0 rebuilds, 0 leaks) |
| Editor Real-Desktop Interactive Gate (Dual-Backend) | `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive` | **PASS** (`vulkan` + `d3d12`, including `7b_game_edit_preview_presets_and_popup_smoke=PASS (incl. ED-09 snap, console clear/collapse, hierarchy fold, inspector)`) |

## 5. Visual Screenshot Inspection
Inspected `02_maximized.png`, `03_picked_gizmo.png`, `08_game_edit_preview.png` (Vulkan & D3D12) and opaque RGB composite:
- All Chinese UI glyphs (`吸附:关`, `步进:0.5`, `拖到此处设为根级`, `+ 空实体`, `复制`, `删除`, `过滤`, `父级关系`, `当前父级：无（根级）`, `保持世界位姿`, `更改父级`) render crisply with zero `?` / `□` missing glyphs.
- Hierarchy renders `[-] PillarBase` with `PillarCap` cleanly indented underneath while preserving rows 0–6 compatibility.
- Top toolbar and Inspector upper/lower sections are cleanly aligned with zero overlap.

## 6. Dual-Review Remediation Verification
Addressed all 6 Major + 6 Minor findings from independent Execution/Acceptance & Implementation/Adversarial reviewers:
- **Real cross-FFI drag-drop & indent delivery (`TestImGuiBinding`)**: Dual-config × dual-backend synthetic drag gesture verifies `Indent(12)` exact +12px displacement, invalid `payloadType` rejections (empty, `_INTERNAL`, 32-char, embedded `\0`), `BeginDragDropTextSource` active state, `AcceptDragDropTextTarget` delivery + `AcceptedText()` UTF-8 (`"中文载荷_UTF8"`) & empty (`""`) payload readback, and post-drop reset.
- **`SceneParentLinks` & `EntityComponents` hardening**: `ValidateComponents` now plans & commits legacy single-alias migrations atomically only after full validation passes, never rewrites opaque unregistered (`codec == null`) records, rejects non-string `ParentId`/alias fields explicitly, keeps version-mismatched (`v99`) `transform.parent` strictly read-only (`CanEditParentComponent`), and safely strips legacy aliases before `codec.WithField`.
- **`SceneInstancing.ApplyToSourceScene` B5 guard**: External-parent/conflicting `transform.parent` entities now skip writing back both `transform.parent` AND their external-parent-space `transform.{position,rotation,scale}` overrides so source templates and sibling instances are never polluted under default `keepWorldTransform=true`.
- **`SceneTransformMath`, `EditorConsoleLog`, `ImGuiEditorShell`, `EditorSceneDocument`**: Added finite local TRS chain validation (`NaN`/`Infinity` rejection), UTF-16 surrogate-safe truncation (`...[已截断]`), zero-warning classification guard, full `ImGuiEditorShell.Shutdown()` static UI state reset, `SnapshotAllInstancedEntitiesForUndo` + `meshDraftEntityId` reset on sync/revert/unpack, `InspectorKeepWorldRect` per-frame reset, and expanded CJK coverage (`363` chars across 9 files + `⚠`).
- **Expanded unit & real-desktop interactive checks**: Added `Preview`/`Game` `ViewportFrame.Snap` isolation, sibling-instance `ApplyInstanceToSourceForUndo` Undo, disk-write-blocked `TrySaveSubScene` rollback, Hierarchy search filter + collapse restoration, and real Win32 `SendInput` clicks for Console collapse/clear, Hierarchy fold toggle, and Inspector `保持世界位姿` toggle on both Vulkan and D3D12.
