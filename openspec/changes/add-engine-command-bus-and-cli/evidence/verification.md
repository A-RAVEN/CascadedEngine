# Verification Evidence: `add-engine-command-bus-and-cli` (`CLI-01`)

## Summary
- **Bindings & Encapsulation (post-Batch-F dual-review fixes)**:
  - `python -B -O Tools/CodeGen/check_bindable_audit.py`: **PASS** (`20 interfaces`, `239 methods`, `0 issues`).
  - `python -B -O Tools/CodeGen/check_bindings.py --product-dir out/build/x64-debug/codegen/bindings` & `--product-dir out/build/x64-relWithDebugInfo/codegen/bindings`: **PASS** (`55 interfaces`, `644 slots`, `0 issues`; `cs_script::ICommandBus` host ID `20`).
  - `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug` & `--build-dir out/build/x64-relWithDebugInfo`: **PASS** (`0 violations` both configs).
- **Dual-Config Builds**:
  - `python build.py --config RelWithDebInfo`: **BUILD SUCCESSFUL** (0 errors).
  - `python build.py --config Debug`: **BUILD SUCCESSFUL** (0 errors).
- **Native & End-to-End CLI-01 Verification**:
  - `out/build/x64-relWithDebugInfo/bin/CommandBusTests.exe` & `out/build/x64-debug/bin/CommandBusTests.exe`: **PASS** (RAII unregister, schema validation, `ReadOnly` mask blocking `Mutating`, `meta.batch` main-thread reentrancy safety & non-object `args` rejection, timed-out native/managed zero ghost side effects, unpaired UTF-16 surrogate rejection, `ParseExecCommandLine` Windows backslash preservation, Named Pipe RPC & timeout).
  - `python -B Tools/test_command_bus_cli.py --build-dir out/build/x64-relWithDebugInfo`: **ALL 6/6 PASS** (incl. thin CLI `game.slow --timeout-ms 150` returning `rc=5` & `E_CMD_TIMEOUT`, `--timeout-ms 0` returning `rc=2`, unpaired `\uD800` returning clean `rc=2` with zero traceback, `profiler.start` rejecting `maxBytes=-1` and preserving Windows backslash `capfPath`, `release` zero-pipe vs `development` auto-pipe `PlayerManifest.json` gating, read-only SDK `sourceRepoOnly` filtering, and managed hot-reload isolation).
- **Full Quiet Regression Gates (post-fix RelWithDebInfo)**:
  - `python -B -O Tools/check_project_manager.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe`: **PASS** (`495 unique CJK chars covered`, `0 CEF`).
  - `python -B -O Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (2D + 3D Vulkan & D3D12 + pruned + PKG-03 purity).
  - `python -B -O Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (`10/10`, incl. `audit_sdk()` verifying `tools/cascaded.{py,cmd}` & `tools/cli_manifest.json` and read-only SDK zero-write invariant).
  - `python -B -O Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe`: **PASS** (2D + 3D Vulkan & D3D12, slow-frame watchdog, atomic reload freshness, zero lingering processes).
- **Real-Desktop Interactive Gate**:
  - Pre-review-fix Batch F integrated build (`6af5ec02`): `check_editor_launcher.py --interactive` **PASS** on both Vulkan (`12/12`) & D3D12 (`12/12`).
  - Post-review-fix integrated build: **PENDING_INTERACTIVE_DESKTOP_VERIFY** (interrupted mid-run when foreground focus switched to user's active IDE window `Alias - AliasAgent`; re-run single command `python -B -O Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive` when desktop is undisturbed).
