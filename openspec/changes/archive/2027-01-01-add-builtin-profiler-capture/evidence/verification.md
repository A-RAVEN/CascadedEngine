# Verification Evidence: `add-builtin-profiler-capture` (`P4` / `PROF-01a`)

- **Gate Status**: `PASS`
  - Unattended Quiet Gate: **PASS** (all builds, native/managed unit tests, CLI/HTML unit + E2E 1–6 incl. drain-timeout nested child trace, cost regression, encapsulation, and dual-config launcher/player/external-project gates passed with zero skips or weakened assertions).
  - Real Desktop Interactive Gate: **PASS** (2027-01-01, Vulkan & D3D12 11/11 checks PASS + key-state screenshots visually verified).
  - Dual Independent Final Review: **PASS** (both Execution & Acceptance Reviewer and Implementation & Adversarial Reviewer signed off on `c01ee881..93e44f60`).

## Build Verification (Dual-Config)
- `python build.py --config RelWithDebInfo`: **BUILD SUCCESSFUL**
  - `check_bindings.py`: 54 interfaces / 7 reverse / 615 physical slots / 0 issues (`IProfilerControl` added as interface ID 19 with +11 physical slots; existing 604 slots unchanged).
  - `Tools/CodeGen/check_bindable_audit.py`: 19 interfaces / 218 methods / 0 issues.
- `python build.py --config Debug`: **BUILD SUCCESSFUL** (0 warnings, 0 errors).

## Quiet Gate Results
1. **`ProfilerTests.exe` (RelWithDebInfo & Debug)**: **PASS**
   - Covers `BuiltinProfilerLifecycleStressAndTimeout`:
     - Repeated `LoadLibraryW` / `Start` / `Stop` / `Drain` / `SealAndWriteFile` / `DestroySession` / `FreeLibrary` confirming `GetModuleHandleW(L"Profiler_Builtin.dll") == nullptr` after unload.
     - Steady-state zero heap allocations (`0` allocs) through real `IRuntime` sync (`ZoneBegin`/`ZoneEnd`) and async (`BeginAsync`/`EndAsync` on lock-free fixed 8192-slot table) hot paths.
     - Multi-thread tight-budget stress without `FrameMark`, verifying all 5 `DropReason` counters, exited-thread record retention, and drain-timeout ownership retention.
2. **`python -O -B Tools/test_profiler_cli.py --e2e-build-dir out/build/x64-relWithDebugInfo`**: **PASS** (zero bare `assert`s)
   - Unit 1: Hand-calculated self-time direct-child union, parallel work vs wall span, separate async stats.
   - Unit 2: Corrupt CAPF, unknown major version, truncated payload, dangling ID refs, `--strict` lossy rejection.
   - Unit 3: Offline HTML zero-CDN / zero-`http://` canvas chart, XSS `</script>` escaping, C++/C# same-name marker separation, lossless `> 2^53` BigInt nanosecond precision.
   - E2E 1/4: `release` export has 0 `Profiler_Builtin.dll` and rejects `--profile-out` fail-closed.
   - E2E 2/4: `development` export with `--include-module Profiler_Builtin` runs `CascadedPlayer.exe --profile-out` → 1121 zones, `drainedCleanly=True`, strict CAPF + offline HTML valid.
   - E2E 3/4: `CascadedEditor.exe` `IProfilerControl` out-of-frame stop inside `OnFrame` → 268 zones, 41 markers (incl. `Editor.OnFrame`), `drainedCleanly=True`, strict CAPF + auto HTML valid.
   - E2E 4/4: `CascadedEditor.exe` starts and exits cleanly when `Profiler_Builtin.dll` is removed.
3. **`Tools/check_profiler_cost.py --bin out/build/x64-relWithDebugInfo/bin`**: **PASS** (36 processes, 6 pairs, `off-clipped` median `4.53 ns/scope`, zero off-path regression).
   - **`Tools/check_managed_profiler.py --build out/build/x64-relWithDebugInfo --no-tracy`**: **PASS** (`PASS 4 managed profiler modes`: `off`, `absent`, `record`, `record-stop`, + `bad-layout`). Local `tmp/tracy/bin/tracy-capture.exe` is not installed in this environment.
4. **`CoreTests.exe`**: **PASS**
5. **`dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release --no-build`**: **PASS**
6. **`Tools/test_export_assembly_pruning.py --build-dir out/build/x64-relWithDebugInfo`**: **PASS**
7. **`Tools/check_interface_encapsulation.py` (RelWithDebInfo & Debug)**: **PASS** (0 violations)
8. **`Tools/check_project_manager.py`**: **PASS** (426 unique CJK chars covered incl. new profiler UI glyphs + dual-backend headless + 0 CEF)
9. **`Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo`**: **PASS**
10. **`Tools/check_editor_launcher.py --exe ...` (RelWithDebInfo & Debug)**: **PASS** (2D + 3D Vulkan & D3D12, watchdog, reload freshness, 0 lingering processes, 0 temp leaks)
11. **`Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`**: **PASS** (10/10, including SDK staging with `bin/Profiler_Builtin.dll` & `tools/profiler_cli.py`)

## Real-Desktop Interactive Gate (`PASS`)
- Command: `python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive`
- **Vulkan & D3D12**: All 11/11 checks **PASS** (`1_initial_and_dpi` through `8_clean_exit_and_scene_intact`, 0 graph errors, `popupWindows=0`).
- **Visual Screenshot Inspection**: Inspected `01_initial.png` and `03_picked_gizmo.png` on both Vulkan and D3D12 — verified 3D scene, gizmos, CJK UI, Inspector, Hierarchy, and CEF Asset Browser rendering intact across both backends.
