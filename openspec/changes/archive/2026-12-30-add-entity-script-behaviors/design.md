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
- For each discovered non-abstract `EntityBehavior` subclass (or class decorated with `[EntityScript]`):
  - Must have a public parameterless constructor; otherwise `Discover()` fails fast with `InvalidOperationException` naming the offending type (never silently skipped).
  - `EntityBehavior` retains an `internal EntityBehaviorHost Host` back-pointer (cleared on `OnDestroy()`) to implement `GetBehavior<T>()`.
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
- `SceneCodec.WriteDocument`'s `hasV5` check MUST include `entity?.Scripts?.Count > 0` so any scene carrying `scripts` writes `"formatVersion": 5` (along with `"components": []` required by v4+ readers). `Entity.Snapshot()` MUST deep-clone `Scripts` (`EntityScriptData` + `Fields.Clone()`). `SceneInstancing` (`MarkOverride`, `SyncEntityFromSource`, `ApplySingleOverrideToSource`) mirrors `Component`/`ComponentRemoved` handling for `Script`/`ScriptRemoved` overrides.
- Unknown script IDs or unknown field keys in `"fields"` are preserved losslessly on load/save (never silently dropped if a script fails to compile temporarily!), and displayed as `缺少脚本类型 · 只读` in Inspector.
- Validation rejects missing/empty `id`, duplicate script `id` on the same entity, or non-object `fields`.

## 3. Runtime Lifecycle (`EntityBehaviorHost`)
Location: `Scripting/Managed/Scene/EntityBehaviorHost.cs` (`internal sealed class EntityBehaviorHost`).
- **Exact Hook Points (guaranteed coverage for Play docked + popup + Standalone Player + `Host.Shutdown()`)**:
  - `SceneRuntime.Tick(GameUpdateContext update)` invokes `EntityBehaviorHost.Tick(s_Active, update)` (`s_Active == null` in Editor Edit mode → zero execution during editing!).
  - `SceneRuntime.DetachTasks()` invokes `EntityBehaviorHost.Detach(s_Active)` (which runs on Play Stop, scene replacement, AND `Host.Shutdown()` where `StopTasks()` clears `s_Active` before `Unregister()`!).
- **Fixed-Step Synchronization (`FixedStepSimulation.cs`)**:
  - Add `public ulong SingleStepRequestCount { get; private set; }` to `FixedStepClock` (incremented in `RequestSingleStep()`, cleared in `Reset()`, NEVER decremented by `Advance()`), because `GameAssembly.Update(update)` runs before `SceneRuntime.Tick(update)` and may already consume `PendingSingleSteps` for Jolt physics!
  - `EntityBehaviorHost` maintains its own `FixedStepClock` synced to `update.Simulation.Paused`, `TimeScale`, `FixedDeltaSeconds`, and `SingleStepRequestCount` delta — zero interference with `JoltSceneWorld.Step(...)` while honoring Pause/Step identically.
- **Per-Frame & Teardown Execution**:
  - Instantiates each enabled `EntityScriptData` whose `Id` exists in `EntityBehaviorRegistry.Active`, injects `Scene`/`Entity`/`Host`/`Enabled` and deserialized fields, calls `OnStart()` once per instance, drives `OnFixedUpdate(fixedDt)` and `OnUpdate(update)` while `Enabled == true`, isolates exceptions per behavior with entity+script ID logging, and calls `OnDestroy()` in reverse creation order on `Detach`.

## 4. Inspector & Asset Creator Integration
- `Scripting/Managed/Editor/ScriptInspector.cs`:
  - Draws `脚本` section **below** `旋转 / 缩放` and entity rename (right above `DrawSceneInstanceSection`, preserving all existing Inspector C++ pixel-offset tests).
  - `+ 添加脚本` lists all registered scripts not yet on the entity; selecting one appends `EntityScriptData` with default fields, marks `SceneInstanceOverrides.Script(id)`, and records a pure-data `ScriptDeltaOp` (`IUndoOperation` in `ED-07` `UndoHistory`, recording ONLY the single `EntityScriptData` JSON bytes + overrides — `O(1)` on large scenes and zero ALC references!).
  - Each attached script shows toggle button + `启用` checkbox + editable inspectable fields (`bool`/`int`/`float`/`string`/`Vector3`/`enum`) + `移除` button (all recording single-script `ScriptDeltaOp` steps & `3D-09` overrides).
- `Scripting/Managed/Assets/AssetTypeCapabilities.cs`:
  - Adds built-in creator `builtin.entity-behavior` ("实体行为脚本 (C#)", `.cs`, `TargetRoot: SourceFiles`, `IdentityStorage: None`) generating a ready-to-attach `EntityBehavior` subclass under `CAResources/Game/` (and updates builtin creator list assertions in `Test/GameInputTests/AssetCapabilitiesTests.cs` & `Tools/check_editor_launcher.py`).
