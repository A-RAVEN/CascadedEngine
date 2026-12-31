# Verification Evidence: `split-managed-runtime-editor-and-assembly-pruning` (`PKG-03`)

- **Gate 1 (Clean-Env Quiet Gate)**: `PASS`
- **Gate 2 (Real-Desktop Interactive Gate)**: `PENDING_INTERACTIVE_DESKTOP_VERIFY` (Batch E 统一在桌面确认后执行双后端 `--interactive` + 截图目视核验再归档)

## Build & Binding Lock Verification
- `python build.py --config RelWithDebInfo --render-fixtures`: `BUILD SUCCESSFUL` (`check_bindings.py`: 53 interfaces, 7 reverse, 604 physical slots, 0 issues; `EngineApi.Bindings.cs` pure runtime + `EngineApi.Editor.Bindings.cs` editor bindings).
- `python build.py --config Debug --render-fixtures`: `BUILD SUCCESSFUL` (`check_bindings.py`: 53 interfaces, 604 physical slots, 0 issues).
- `git diff Tools/CodeGen/interface-ids.lock Tools/CodeGen/binding-methods.lock`: 0 changes (ABI v13 & 604 slots 100% preserved).

## Automated Quiet Gate Results
| Suite | Config / Scope | Result |
|---|---|---|
| `CoreTests.exe` | RelWithDebInfo | PASS |
| `GameInputTests` (incl. `EditorPublishSettingsTests` PKG-03 cases) | Release | PASS |
| `AudioPackageTests` | Release | PASS |
| `GameModuleTests` | Release | PASS |
| `NativeModuleTests` (`Test/Jolt/Managed/NativeModuleTests.csproj`) | Release build | PASS (builds cleanly against split `Scripting.Managed.dll`; runtime harness takes 3 native DLL paths) |
| `Tools/test_export_pruning.py` | `-O -B` | PASS |
| `Tools/test_export_assembly_pruning.py` | RelWithDebInfo & Debug (`-O -B`) | PASS (all 5 scenarios: real engine ECMA-335 + deps.json isolation, `*.DebugTools` prune, static `AssemblyRef` & P/Invoke `ModuleRef` fail-closed + cleanup, poisoned `.deps.json` + `resources`/`compile` sections + corrupted `BSJB` fail-closed, profile/glob-class/module rules & positive `development` module export) |
| `Tools/check_interface_encapsulation.py` | RelWithDebInfo & Debug | PASS (0 violations) |
| `Tools/check_project_manager.py` | RelWithDebInfo quiet | PASS (426 unique CJK chars covered, Vulkan & D3D12 headless, 0 CEF) |
| `Tools/check_standalone_player.py` | RelWithDebInfo quiet | PASS (2D/3D/pruned + 3-channel ECMA-335/deps.json purity + missing `Scripting.Editor.dll` fail-closed `rc=3`) |
| `Tools/check_editor_launcher.py` | RelWithDebInfo & Debug quiet | PASS |
| `GPUBackendTester.exe --backend vulkan --headless 10` (`TestReverseRoutes`, `TestImGuiBinding`, `TestEditorImGuiShell`, `TestCefWebPanel`, `TestEditorAssetBrowser`) | RelWithDebInfo | PASS (5/5) |
| `Tools/check_external_project.py` | RelWithDebInfo | PASS (10/10 incl. SDK staging, read-only invariant, hot-reload, ASSET-06, standalone export) |

## Pending Interactive Desktop Gate
Run in an unlocked interactive Windows desktop session before archival:
```powershell
python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive
```
