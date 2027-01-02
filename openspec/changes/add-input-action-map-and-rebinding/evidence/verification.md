# Verification Evidence: `add-input-action-map-and-rebinding` (`INPUT-01a`)

Date: 2027-01-02

## 1. Summary of Implemented Scope
- `Scripting/Managed/Input/`:
  - `InputControl.cs`: `InputDeviceKind` (`Keyboard=1`, `Mouse=2`, `Gamepad=3`), `InputControl`, `InputModifiers` (`Shift`/`Ctrl`/`Alt`), GLFW-aligned `InputKeys`, and `InputMouseButtons`.
  - `IGamepadInputProvider.cs`: reserved hardware gamepad provider abstraction for future `INPUT-01b`.
  - `InputActionMap.cs`: `InputActionKind` (`Button`/`Axis1D`/`Axis2D`), `InputBindingKind` (`Digital`/`Composite1D`/`Composite2D`/`AnalogAxis`), `InputBinding`, `InputActionDefinition`, `InputActionMap` with `Validate`, `TryRebind`, `ReplaceBindings`, `ResetTo`, `Clone`, schema v1 JSON serialization (`ToJson`/`TryFromJson`), atomic `Save` (temp + `File.Move(overwrite: true)`), and corrupt-safe `LoadOrDefault`.
  - `InputActionSnapshot.cs`: `InputActionId`, `InputActionState`, and immutable per-frame `InputActionSnapshot` (`Update`, `Revision`, O(1) ID lookup).
- `Scripting/Managed/GameInput.cs` & `Scripting/Managed/GameSession.cs`:
  - Added pure-additive `GameUpdateContext.Actions` while keeping `PlayerInputSnapshot` and `GameUpdateContext.Input` 100% backward compatible.
  - Added dynamic physical key/mouse channel pool (1 read per physical key per frame), multi-binding OR aggregation, modifier checks, normalized 1D/2D composites preserving same-frame short-tap edges, binding-level `waitForRelease` (including shared already-held physical keys like `J → held W`), clean `Released` emission only when losing the last active held binding, focus-loss release on `RouteTo(null)`, and optional `IGamepadInputProvider` deadzone/disconnect handling.
  - Exposed thread-safe, session-bound `GameInputSystem` (`CurrentActionMap`, `SetActionMap`, `TryRebind`, `SaveActionMap`, `ResetToDefault`, `SetGamepadProvider`) with automatic `PlayLifetime` detach/cleanup.
- `Samples/ActionVerticalSlice3D/CAResources/Game/`:
  - Added `ActionSliceInputMap.cs` (`Move`, `Jump`, `Sprint`, `Attack`, `Dodge`, `Pause`; optional `CASCADED_ACTION_SLICE_INPUT_CONFIG` override, zero disk write by default) and linked it into `Test/GameInputTests/GameInputTests.csproj`.
  - Migrated `ActionPlayerController.cs` and `ActionSliceProject.cs` (`Pause`) to register via `GameInputSystem` and consume `update.Actions` via cached `InputActionId`.

## 2. Executed Commands & Results

| Check | Config / Backend | Result | Key Metrics |
| --- | --- | --- | --- |
| `python -B build.py --config RelWithDebInfo` & `--config Debug` | Dual | PASS | 0 errors |
| `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` & `x64-debug` | Dual | PASS | 0 violations |
| `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release` & `-c Debug` | Dual | PASS | All legacy tests + `InputActionMapTests` + `ActionSliceInputMap_DefaultAndRebindRoundTrip` PASS |
| `python -B Tools/check_action_vertical_slice.py --config RelWithDebInfo` | Vulkan & D3D12 | PASS (All 4 stages) | Full gameplay input (WASD + Shift + J + K + Esc) via `update.Actions`; `headlessDiff=0.0`, `idleDiff=0.0`, `pauseToggles=2`, `extraSubmits=0`, `structAllocs=0` |
| `python -B Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo` | Vulkan & D3D12 | PASS | 2D + 3D + pruned + PKG-03 purity zero regression |
| `python -B Tools/check_editor_launcher.py` (quiet gate) | Vulkan & D3D12 | PASS | Clean-env quiet gate, 2D + 3D + watchdog + reload freshness PASS |
| `git diff Tools/CodeGen/interface-ids.lock Tools/CodeGen/binding-methods.lock Samples/PhysicsSandbox3D` | — | PASS | Empty diff |

Note: Interactive real-foreground desktop gate (`Tools/check_editor_launcher.py --interactive --input-mode foreground`) will be executed after `ED-12` as part of Batch K full closure verification.
