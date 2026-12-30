# SCRIPT-01 Verification Evidence (`add-entity-script-behaviors`)

- Date: 2026-12-30
- Scope: Public `EntityBehavior` + `[EntityScript]`/`[Inspectable]` + version-isolated `EntityBehaviorRegistry` + `.scene` v5 additive `"scripts"` + `SceneInstancing` script overrides + `FixedStepClock.SingleStepRequestCount` + `EntityBehaviorHost` (Editor Play & `CascadedPlayer.exe`) + `ScriptInspector` / `ScriptDeltaOp` + `builtin.entity-behavior` creator.

## Build & Binding Parity
- `python build.py --config RelWithDebInfo`: PASS (0 errors, `CA_BIND` fingerprint unchanged: `53 interfaces, 0 issues`)
- `python build.py --config Debug`: PASS (0 errors, `CA_BIND` fingerprint unchanged)
- `python Samples/PhysicsSandbox3D/build.py`: PASS (0 errors)

## Unit, Encapsulation, Assets & Native Tests
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj`: PASS (`EntityBehaviorTests`: discovery/metadata/defaults, duplicate ID & missing-ctor & non-`EntityBehavior` fail-fast via dynamic assemblies, `.scene` v5 round-trip + no-scripts v1 byte compatibility + unknown script/field preservation + malformed schema rejections, `Entity.Snapshot()` isolation, sub-scene script overrides sync/apply, `OnStart`/`OnUpdate`/`OnFixedUpdate` Pause+Step sync with primary `sim.Advance` consuming `PendingSingleSteps`, reverse `OnDestroy`, `BrokenBehavior` exception isolation, Play copy isolation, `ScriptDeltaOp` Undo/Redo, `builtin.entity-behavior` template, collectible dynamic assembly GC unload after `Retire()`)
- `python Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: PASS (0 violations)
- `python Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug`: PASS (0 violations)
- `python Tools/check_assets.py` (`.`, `Samples/PhysicsSandbox3D`, `Samples/Mesh3D`): PASS (0 errors)
- `out/build/x64-relWithDebugInfo/bin/CoreTests.exe`: PASS
- `out/build/x64-debug/bin/CoreTests.exe`: PASS

## Dual-Gate, External Project & Standalone Player Verification
- `python Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`: PASS (10/10, `[7d/10] SCRIPT-01 external EntityBehavior verified: edit-mode inert + CascadedPlayer.exe live DESTROY:updates=6:fixed=6:x=15`, read-only SDK 0 writes)
- `python Tools/check_external_project.py --build-dir out/build/x64-debug`: PASS (10/10, `[7d/10] DESTROY:updates=6:fixed=6:x=15`, read-only SDK 0 writes)
- `python Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo`: PASS (2D + 3D Vulkan & D3D12)
- `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe`: PASS (clean-env quiet gate)
- `python Tools/check_editor_launcher.py --exe out/build/x64-debug/bin/CascadedEditor.exe`: PASS (clean-env quiet gate)
- `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive`: PASS (Vulkan & D3D12 real desktop `SendInput` + GPU readback, including `builtin.entity-behavior` in live `asset-authoring` catalog; key screenshots `03_picked_gizmo.png` visually verified on both backends with 0 layout regressions or missing glyphs)
