# Verification — ED-07 (`add-scene-undo-redo-and-hierarchy-editing`)

- **Date**: 2026-12-30
- **Branch**: `main` (base `40d189b4`)
- **Bindings Update**: Added 2 generic ImGui primitives (`WantTextInput`, `KeyChordPressed`) to `imgui_display::IImGui` (`37 → 39` methods; `bindable-audit.md` updated to 209 total methods; `Tools/CodeGen/binding-methods.lock` refreshed via `python build.py --config RelWithDebInfo --update-methods`; `check_bindings.py` and `check_bindable_audit.py` both 0 issues).

## 1. Red-State Baseline

Before implementing `ED-07`:
- `EditorSceneDocument` maintained no scene-level Undo/Redo history stack; Gizmo commits, Inspector Transform/Component edits, and entity mutations could only be reverted by discarding and reopening the entire scene.
- Hierarchy only allowed clicking to select entities (no create empty entity, duplicate, rename, or delete).

## 2. Build & CodeGen Verification (Foreground `python build.py`)

| Target / Config | Command | Result |
| --- | --- | --- |
| Method lock update | `python build.py --config RelWithDebInfo --update-methods` | PASS (0 issues, `binding-methods.lock` updated) |
| `RelWithDebInfo` full build | `python build.py --config RelWithDebInfo` | PASS (0 errors, `check_bindings.py` 0 issues, `check_bindable_audit.py` 0 issues) |
| `Debug` full build | `python build.py --config Debug` | PASS (0 errors, `check_bindings.py` 0 issues, `check_bindable_audit.py` 0 issues) |
| Samples | `python Samples/PhysicsSandbox3D/build.py` + `dotnet build Samples/Mesh3D/Scripting/Game/Cascaded.Game.csproj` | PASS (0 warnings, 0 errors) |

## 3. Unit, Native & Governance Verification

| Suite | Command | Result |
| --- | --- | --- |
| Managed Unit & 10k-Entity Large-Scene Stress | `dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false` | PASS (`SceneUndoRedoTests`: Gizmo 3x Preview + Commit single `TransformDeltaOp`, Cancel 0 history, saved baseline clears `Dirty`, Hierarchy CRUD + atomic dangling `transform.parent` cleanup & restore, 10,000-entity `O(1)` stress test `< 2048 B/step` & zero untouched entity rebuild, custom `IUndoOperation` + `TryMergeWith` + `ClearForOwner` + dual-budget eviction, Play-mode guard) |
| Native `CoreTests` (`RelWithDebInfo` & `Debug`) | `out/build/x64-{relWithDebugInfo,debug}/bin/CoreTests.exe` | PASS (both configs) |
| Interface Encapsulation (`RelWithDebInfo` & `Debug`) | `python -O -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-{relWithDebugInfo,debug}` | PASS (0 violations both configs) |
| Static Asset Validation | `python -O -B Tools/check_assets.py --project Samples/{PhysicsSandbox3D,Mesh3D,TwoPass2D}` | PASS (0 errors, 0 broken refs across all 3 samples) |

## 4. Gate ① — Quiet E2E Gates (`python -O -B`, Clean Environment)

| Gate | Configs | Result |
| --- | --- | --- |
| `Tools/check_editor_launcher.py` (clean-env quiet gate) | `RelWithDebInfo` & `Debug` | PASS (both configs, 0 visible) |
| `Tools/check_project_manager.py` (CJK glyph coverage `235/235` + dual-backend headless, 0 CEF) | `RelWithDebInfo` & `Debug` | PASS (both configs) |

## 5. Gate ② — Real-Desktop Interactive Gate (`--interactive`, Vulkan & D3D12)

| Gate | Backend | Result |
| --- | --- | --- |
| `Tools/check_editor_launcher.py --interactive` | `vulkan` & `d3d12` | PASS (`1_initial_and_dpi` through `8_clean_exit_and_scene_intact`, 0 graph errors; note: D3D12 first run hit the pre-existing 1-frame `wait_scene_rt_sync` maximize race, clean on rerun) |
| Visual Screenshot Inspection | `01_initial.png` & `03_picked_gizmo.png` (Vulkan & D3D12) | PASS (verified top menu `文件 / 编辑 / 窗口`, Hierarchy bottom `+ 空实体 / 复制 / 删除` bar with selection-sensitive disable state, Inspector `实体名称` box below `旋转 / 缩放`, 0 missing glyphs) |
