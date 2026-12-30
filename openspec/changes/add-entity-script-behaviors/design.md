# Design — SCRIPT-01 (`add-entity-script-behaviors`)

## 1. Public Contract (`Scripting/Managed/Scene/EntityBehavior.cs`)

```csharp
[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class EntityScriptAttribute(string id) : Attribute
{
    public string Id { get; } = id;
    public string DisplayName { get; set; }
}

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property, Inherited = true)]
public sealed class InspectableAttribute : Attribute
{
    public string DisplayName { get; set; }
}

public abstract class EntityBehavior
{
    public Scene Scene { get; internal set; }
    public Entity Entity { get; internal set; }
    public string EntityId => Entity?.Id ?? string.Empty;
    public Transform Transform => Entity?.Transform;
    public bool Enabled { get; set; } = true;

    public virtual void OnStart() { }
    public virtual void OnUpdate(GameUpdateContext update) { }
    public virtual void OnFixedUpdate(double fixedDeltaSeconds) { }
    public virtual void OnDestroy() { }

    protected bool TryGetComponent<T>(out T value) where T : struct { ... }
    protected T GetComponent<T>() where T : struct { ... }
    protected void SetComponent<T>(T value) where T : struct { ... }
    protected T GetBehavior<T>() where T : EntityBehavior { ... }
}
```

### Field Discovery & Serialization Rules
- For each discovered non-abstract `EntityBehavior` subclass with a public parameterless constructor:
  - Script ID: `[EntityScript("...")]?.Id` if present, else `type.FullName`. Rejects whitespace/control chars or duplicate IDs across the same `GameScriptVersion`.
  - Inspectable members: all public instance fields (not `readonly`/`const`/`static`) and public instance properties with public getter + setter (excluding base `EntityBehavior` properties `Scene`, `Entity`, `EntityId`, `Transform`, `Enabled`) that either have `[Inspectable]` OR are declared directly on the behavior class (and not marked `[NonSerialized]` / `[JsonIgnore]`), whose type is one of:
    - `bool`, `int`, `float`, `string`, `System.Numerics.Vector3`, or `enum` (`FieldKind` reuses existing `InspectorFields` / `ComponentInspector` kinds!).
  - Default values are captured once from a fresh default instance during `Discover()` and serialized as canonical JSON (`JsonElement`), so Inspector can display defaults immediately without re-instantiating gameplay classes during edit mode!
  - **ALC Unload Safety**: `EntityBehaviorRegistry` is owned by `GameScriptVersion` (just like `SceneComponentRegistry`). On `GameScriptVersion.Retire()`, `EntityBehaviorRegistry.Retire()` clears all `Type` / `MethodInfo` / `FieldInfo` references, ensuring the collectible `AssemblyLoadContext` can still be garbage-collected cleanly!

## 2. Additive `.scene` v5 Schema (`EntityScriptData`)
In `Scripting/Managed/Scene/Entity.cs` & `SceneCodec.cs`:
```json
{
  "id": "10000000-0000-4000-8000-000000000001",
  "name": "Spinner",
  "transform": { ... },
  "scripts": [
    {
      "id": "game.spinner",
      "enabled": true,
      "fields": {
        "degreesPerSecond": 90.0,
        "axis": [0, 1, 0]
      }
    }
  ]
}
```
- When `entity.Scripts.Count == 0`, `"scripts"` is NOT written — preserving 100% byte-for-byte compatibility with every existing `.scene` fixture and golden test.
- Unknown script IDs or unknown field keys in `"fields"` are preserved losslessly on load/save (never silently dropped if a script fails to compile temporarily!), and displayed as `缺少脚本类型 · 只读` in Inspector.
- Validation rejects missing/empty `id`, duplicate script `id` on the same entity, or non-object `fields`.

## 3. Runtime Lifecycle (`EntityBehaviorHost`)
Location: `Scripting/Managed/Scene/EntityBehaviorHost.cs` (`internal sealed class EntityBehaviorHost`).
- Owned per active game session (wired inside `SceneRuntime` / `GameSession` / `Host.Tick` game update path):
  - **Attachment point**:
    - When `SceneRuntime.Active` becomes active for gameplay (both Editor Play mode via `EditorScenePlay` AND Standalone Player `CascadedPlayer.exe`), `EntityBehaviorHost` binds to that `Scene` instance (and ONLY runs when `GameUpdateContext` ticks active gameplay — NEVER in editor edit mode!).
    - On first update (and when new entities/scripts appear dynamically during runtime): instantiates each `EntityScriptData` whose `Enabled == true` and whose `Id` exists in `EntityBehaviorRegistry.Active`, injects `Scene` / `Entity` / `Enabled` and deserialized field values, and calls `OnStart()` once per instance.
    - Every frame:
      1. If `update.Simulation != null`, advances fixed steps (`OnFixedUpdate(fixedDt)`) aligned with `update.Simulation` (NOTE: we must NOT double-consume `update.Simulation.Advance(...)` if project scripts like `PhysicsSandbox3D` also call `playWorld.Step(update.Simulation, ...)`! Instead, let `FixedStepSimulation` record `LastStepCount` / `LastFixedDelta` OR run `EntityBehaviorHost` fixed steps from a dedicated `FixedStepClock` synchronized to `update.Simulation.Paused` / `TimeScale` / `FixedDeltaSeconds` / single-step counter!).
         - **Critical design choice**: giving `EntityBehaviorHost` its own synchronized fixed-step accumulator reading `Paused`, `TimeScale`, `FixedDeltaSeconds`, and `SingleStepGeneration` guarantees ZERO interference with `JoltSceneWorld.Step(update.Simulation, ...)` while still honoring Play/Pause/Step identically!
      2. Calls `OnUpdate(update)` on each active, enabled behavior (if `Enabled` was flipped `false` at runtime, skips `OnUpdate`/`OnFixedUpdate`).
    - On `SceneRuntime.Unregister` / `EditorScenePlay.Finish` / `Host.Shutdown`: calls `OnDestroy()` in reverse creation order (each wrapped in `try/catch` diagnostic logging), clears all instance references.
    - On C# hot-reload: remember `EditorScenePlay` defers script reload while `Play.Busy == true`, so running behaviors are never torn mid-play; after Play stops, the new `GameScriptVersion` publishes the refreshed `EntityBehaviorRegistry`.

## 4. Inspector & Asset Creator Integration
- `Scripting/Managed/Editor/ScriptInspector.cs`:
  - Draws `脚本` section under `ComponentInspector` in `EditorSceneDocument.DrawInspector`.
  - `+ 添加脚本` lists all registered scripts not yet on the entity; selecting one appends `EntityScriptData` with default fields, marks `SceneInstanceOverrides.Script(id)`, and records a pure-data `ScriptDeltaOp` (`IUndoOperation` in `ED-07` `UndoHistory`, recording ONLY the single `EntityScriptData` JSON bytes + overrides — `O(1)` on large scenes and zero ALC references!).
  - Each attached script shows toggle button + `启用` checkbox + editable inspectable fields (`bool`/`int`/`float`/`string`/`Vector3`/`enum`) + `移除` button (all recording single-script `ScriptDeltaOp` steps & `3D-09` overrides).
- `Scripting/Managed/Assets/AssetTypeCapabilities.cs`:
  - Adds built-in creator `script.entity-behavior` ("实体行为脚本 (C#)", `.cs`, `TargetRoot: SourceFiles`, `IdentityStorage: None`) generating a ready-to-attach `EntityBehavior` subclass under `CAResources/Game/`.
