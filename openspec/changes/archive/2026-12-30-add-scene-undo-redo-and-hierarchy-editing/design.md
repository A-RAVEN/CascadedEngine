# Design — ED-07 (`add-scene-undo-redo-and-hierarchy-editing`)

## 1. Architecture & Encapsulation Boundaries

### 1.1 `IImGui` Minimal Generic Primitives
In `IMGUIContext/header/IMGUIContext/IImGui.h`:
- `virtual bool WantTextInput() = 0;` → returns `ImGui::GetIO().WantTextInput`.
- `virtual bool KeyChordPressed(int32_t glfwKey, bool ctrl, bool shift, bool alt) = 0;` → reuses existing `ImGui_ImplGlfw_KeyToImGuiKey(glfwKey)` to map GLFW/`CA_KEY_*` codes to `ImGuiKey`, checks modifiers via `io.KeyCtrl || ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl)` (and same for Shift/Alt), requires `!superDown` (so OS `Win+D`/`Win+S` never misfire), and returns `ImGui::IsKeyPressed(imKey, /*repeat=*/false)`.
- Implement overrides in `IMGUIContext/header/IMGUIContext/ImGuiBinding.h` + `IMGUIContext/IMGUIContext.cpp`, update `openspec/changes/archive/2026-10-18-csharp-bindable-surface/evidence/bindable-audit.md`, and run `python build.py --config RelWithDebInfo --update-methods` to update `Tools/CodeGen/binding-methods.lock`.
- Zero editor-specific command names or scene logic enter `IMGUIContext`.

### 1.2 Layer 1 — Domain-Agnostic Extensible `UndoHistory` (`Scripting/Managed/Editor/UndoHistory.cs`)

```csharp
public interface IUndoOperation
{
    void ApplyUndo();
    void ApplyRedo();
    int EstimatedBytes { get; }
    bool TryMergeWith(IUndoOperation next) => false;
}
```

- **Transaction (`UndoStep`)**:
  - `Label` (e.g. `"变换实体"`, `"修改组件"`, `"删除实体"`)
  - `IReadOnlyList<IUndoOperation> Operations` (1..N ordered ops; `Undo` executes in **reverse** order `Count-1 .. 0`; `Redo` executes in **forward** order `0 .. Count-1`)
  - `long OwnerInstance` (`0` for engine built-in pure-data ops; tagged with `GameAssembly.AssetAccessInstance` for any custom `IUndoOperation` whose concrete type lives outside `Scripting.Managed`)
  - `string BeforeSelection`, `string AfterSelection`
  - `long MergeKey` (optional coalescing key so continuous edits with the same `MergeKey` can invoke `TryMergeWith` in place without flooding history)
- **Dual-budget eviction**:
  - `MaxSteps = 100` AND `MaxEstimatedBytes = 16 * 1024 * 1024` (16 MiB default cap; always keeps at least the newest 1 step even if single step exceeds budget).
  - `savedCursor` tracks the saved baseline (`0` for freshly loaded saved scenes, `-1` for unsaved `Untitled.scene` or when the saved baseline is evicted/truncated). `IsAtSavedBaseline => savedCursor >= 0 && cursor == savedCursor`.
- **ALC Hot-Reload Safety**:
  - All built-in engine delta operations live in `Scripting.Managed` and hold ONLY primitive values, `string`, and `byte[]` — zero `Type` or object references from collectible `GameScripts.dll` ALCs. Therefore, **scene Undo/Redo history survives C# script hot-reloads 100% intact without pinning any old ALC**.
  - Any custom `IUndoOperation` supplied by a collectible game/package assembly is automatically tagged with `OwnerInstance`; `GameAssembly` calls `UndoHistory.ClearForOwner(ownerInstance)` (or `EditorSceneDocument` evicts steps owned by the retiring ALC) on script reload, guaranteeing zero ALC retention leaks.

### 1.3 Layer 2 — Fine-Grained `O(k)` Scene Delta Operations (`Scripting/Managed/Editor/SceneUndoOperations.cs`)

To avoid `O(N)` whole-scene serialization on large scenes (10,000+ entities) AND avoid fragile per-field inverse boilerplate for new components/scripts:

1. **`Scene` Fast Entity Index & Single-Entity Codec (`Scene.cs` & `SceneCodec.cs`)**:
   - `Scene` maintains an internal `Dictionary<string, int>` index cache with `O(1)` verification on every lookup (`index < Entities.Count && Entities[index]?.Id == id`; lazily rebuilt once on mismatch so direct mutations to the public `List<Entity> Entities` never return stale indices!) providing `O(1)` amortized `FindEntity(id)`, `FindEntityIndex(id)`, `InsertEntityAt(index, entity)`, `RemoveEntityById(id)`, and `ReplaceEntityById(id, entity)`.
   - `SceneCodec.EncodeEntity(Entity entity)` and `SceneCodec.DecodeEntity(ReadOnlySpan<byte> bytes, string sourceName)` encode/decode a **single** `Entity` record at v5 format (reusing the exact same JSON writer/reader helpers as `SceneCodec.Encode`/`Decode`, so any future `Entity` field such as `SCRIPT-01`'s `Entity.Scripts` automatically round-trips!).
2. **Built-in `IUndoOperation` implementations** (each takes a `Func<SceneModel>` accessor to the active document's scene instance + `Action` to bump `ReferenceRevision` / reset `ComponentInspector`):
   - **`TransformDeltaOp`**: `{ EntityId, BeforePos/Rot/Scale, AfterPos/Rot/Scale, BeforeOverridesSnapshot, AfterOverridesSnapshot }` (~96–160 B, **zero JSON serialization**!). Implements `TryMergeWith` when `EntityId` matches within the same merge window.
   - **`EntityNameDeltaOp`**: `{ EntityId, BeforeName, AfterName, BeforeOverridesSnapshot, AfterOverridesSnapshot }`.
   - **`ComponentDeltaOp`**: `{ EntityId, ComponentId, BeforeComponentIndex, BeforeComponentJsonBytes, AfterComponentIndex, AfterComponentJsonBytes, BeforeOverridesSnapshot, AfterOverridesSnapshot }` — captures ONLY the single modified/added/removed `SceneComponentData` record! Any developer-added `[SceneComponent("...")]` automatically participates with **zero Undo code**.
   - **`EntityLifecycleOp`**: `{ EntityId, Index, BeforeEntityBytes, AfterEntityBytes }` — used for `CreateEmptyEntity` (`Before = null`), `DuplicateSelectedEntity` (`Before = null`), `DeleteSelectedEntity` (`After = null`), `add-mesh`, `instantiate-scene`, and sub-scene `revert`/`unpack` (where an entity or small sub-tree changes structurally).
   - *(Forward compatibility for `SCRIPT-01`)*: `SCRIPT-01` simply adds `ScriptDeltaOp` (same single-record pattern as `ComponentDeltaOp` for `Entity.Scripts[scriptId]`) and plugs directly into `EditorSceneDocument.RecordTransaction(...)`!

### 1.4 Gizmo Coalescing & ComponentInspector Delta Capture
- **Gizmo drag (`ApplyPreviewTransformEdit`)**:
  - First `Preview` frame records `preEditPosition/Rotation/Scale` + `preEditOverrides` (just ~120 B, `O(1)`!).
  - Subsequent `Preview` frames mutate `Transform` live with zero history allocation and zero `dirty` flip.
  - `Cancel` restores pre-edit `Transform` cleanly with zero history entry.
  - `Commit` checks if any transform value actually changed; if yes, applies final `Transform` + `SceneInstancing.MarkOverride(...)` and commits **1** `TransformDeltaOp` step!
- **Inspector `InputFloat` (`X/Y/Z`, `RX/RY/RZ`, `SX/SY/SZ`) coalescing**:
  - Because `ImGuiBinding::InputFloat` mutates live per-keystroke without `EnterReturnsTrue`, Inspector transform edits push `TransformDeltaOp` with a deterministic `(entityId, transformGroup)` `MergeKey` so consecutive keystrokes coalesce via `TryMergeWith` into 1 undo step (coalescing breaks automatically on selection change, Undo/Redo, Save, or any different op).
- **UI Layout Compatibility with Existing C++ Pixel-Offset Tests**:
  - Place Hierarchy's compact action bar (`+ 空实体` / `复制` / `删除`) **below** the entity list (after `ui.Separator()`), and place Inspector's entity-rename `InputTextOnEnter` **below** `旋转 / 缩放` (right above `DrawSceneInstanceSection`) so all 6 existing `Test/GPUBackendTester` pixel-offset suites remain 100% untouched.
- **`ComponentInspector` mutations**:
  - `ComponentInspector.Draw` captures the single target `ComponentId`'s before-state (only for the component currently being added, edited, removed, or reference-group switched!) and emits a `ComponentDeltaOp` (or a small multi-op transaction for reference-group swap where one component is removed and another added!) straight into `EditorSceneDocument.CommitTransaction(...)`. Idle frames execute **zero** JSON encoding!

### 1.5 Hierarchy Entity Operations
- **Create Empty Entity**: unique name (`Entity`, `Entity (2)`, ...), inserts at end, pushes 1 `EntityLifecycleOp` (`Before = null`).
- **Duplicate Selected Entity**: clones ONLY the selected entity via `SceneCodec.DecodeEntity(SceneCodec.EncodeEntity(selected))`, assigns fresh `Guid`, deduplicated ` Copy` name, clears `SceneInstance` link on the duplicate, inserts right after source entity, pushes 1 `EntityLifecycleOp` (`Before = null`).
- **Delete Selected Entity**: starts a single `UndoTransaction("删除实体")`:
  - Scans children referencing deleted `entity.Id` via `transform.parent` (recording a `ComponentDeltaOp` for each affected child whose `transform.parent` is removed);
  - Removes the entity and records 1 `EntityLifecycleOp` (`After = null`);
  - Commits all ops as 1 atomic step — `Undo` restores the deleted entity at its exact index AND restores every child's `transform.parent`!
- **Rename Selected Entity**: trims name, rejects empty/control chars, pushes 1 `EntityNameDeltaOp`.

### 1.6 Shortcut Routing & Focus Isolation
In `ImGuiEditorShell.OnFrame` (once per frame):
- Expose `internal bool SaveSubSceneOpen => saveSubSceneOpen;` on `EditorSceneDocument`.
- Compute `bool cefFocused = CefPanelHost.HasPanelRect && CefPanelHost.PanelRect.visible && (CefPanelHost.PanelRect.navFlags & SceneViewNavFocused) != 0;` (matching existing `GameInputAllowed` pattern).
- Block all editing shortcuts when: `Document.Play.Busy || Document.PendingConfirm || Document.SaveAsOpen || Document.SaveSubSceneOpen || s_confirmProjectManager || s_imgui.WantTextInput() || cefFocused`.
- Add safe `internal bool TryUndo()`, `TryRedo()`, `TrySave()` on `AssetInspector` (guarding `if (active == null || closing) return false;`, calling `CancelInteraction()` first, catching errors into `error`).
- If `AssetsPanel.Selection != "-"` (an open `[GameAsset]` document is active in `AssetInspector`):
  - `Ctrl+Z` → `AssetsPanel.TryUndo()`; `Ctrl+Y` / `Ctrl+Shift+Z` → `AssetsPanel.TryRedo()`; `Ctrl+S` → `AssetsPanel.TrySave()`; `Ctrl+D` / `Delete` do NOT touch the underlying scene.
- Otherwise (when `Document.Instance != null`):
  - `Ctrl+Z` → `Document.Undo()`
  - `Ctrl+Y` / `Ctrl+Shift+Z` → `Document.Redo()`
  - `Ctrl+S` → `Document.RequestSave(contentRoot)`
  - `Ctrl+D` → `Document.DuplicateSelectedEntity()`
  - `Delete` → `Document.DeleteSelectedEntity()`

## 2. Risks & Mitigations
- **Risk**: `TransformDeltaOp` / `ComponentDeltaOp` must also restore `Entity.SceneInstance.Overrides` accurately on Undo/Redo so sub-scene `3D-09` override tracking never drifts.
  - **Mitigation**: Every delta op snapshots the small `HashSet<string>` of `Overrides` (typically 0–5 short strings) on that single entity before & after the edit and restores it symmetrically in `ApplyUndo`/`ApplyRedo`.
- **Risk**: `DeleteSelectedEntity` scanning `transform.parent` across 10,000 entities if done naively with JSON parsing could take a few milliseconds.
  - **Mitigation**: Only inspect entities that actually contain a `"transform.parent"` `SceneComponentData` record (fast string check, zero JSON allocation for entities without parents).
