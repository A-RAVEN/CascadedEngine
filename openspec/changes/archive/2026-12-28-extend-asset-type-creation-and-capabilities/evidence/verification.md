# ED-05 (`extend-asset-type-creation-and-capabilities`) Verification Evidence

## Build Verification
- `python build.py --config RelWithDebInfo --render-fixtures`: **BUILD SUCCESSFUL** (codegen 0 mismatches, C++ + C# + `EditorWeb` `tsc --noEmit && vite build` 0 errors).
- `python build.py --config Debug --render-fixtures`: **BUILD SUCCESSFUL** (0 errors).
- `python Samples/PhysicsSandbox3D/build.py`: **BUILD SUCCESSFUL** (`GameScripts.dll` + `CascadedJoltNative.dll`, 0 errors).

## Unit, Audit & Encapsulation Gates
- `out\build\x64-relWithDebugInfo\bin\CoreTests.exe`: **PASS** (exit 0).
- `out\build\x64-debug\bin\CoreTests.exe`: **PASS** (exit 0).
- `dotnet run --project Test\GameInputTests\GameInputTests.csproj --no-launch-profile`: **PASS** (exit 0), including `PASS: AssetCapabilitiesTests (builtin/custom creators, rename, delete, reveal, junction & path guards)` covering:
  - 4 builtin creators (`builtin.folder`, `builtin.csharp-script`, `builtin.scene`, `builtin.shader`);
  - Custom `IAssetCreator` registration / duplicate & invalid descriptor rejection / `Unregister`;
  - C# identifier validation (`123Invalid`, keywords, hyphens, dots rejected without leaving files);
  - `SceneCodec.Load` round-trip on newly created `.scene`;
  - `RenameEntry` / `DeleteEntry` / `ResolveRevealPath` valid flows + traversal/reserved/backslash/collision/nested-junction guards.
- `python Tools\check_interface_encapsulation.py --build-dir out\build\x64-relWithDebugInfo`: **PASS** (0 violations).
- `python Tools\check_interface_encapsulation.py --build-dir out\build\x64-debug`: **PASS** (0 violations).

## GPU, Headless Editor & Quiet Launcher Gates
- `python Tools\run_gpu_regression.py`: **PASS** (`quiet/vulkan: pass (16 tests), 0 visible windows`; `quiet/d3d12: pass (16 tests), 0 visible windows`).
- `GPUBackendTester.exe --headless 1` (12/12 PASS across Vulkan & D3D12):
  - `TestImGuiDockingSceneView`, `TestEditorImGuiShell`, `TestCefWebPanel`, `TestEditorAssetBrowser`, `TestEditorAgentControl` (including `CreateMenuAsset.inc`), `TestPhysicsSandbox3D`.
- `python Tools\check_editor_launcher.py --exe out\build\x64-relWithDebugInfo\bin\CascadedEditor.exe`: **PASS** (0 visible windows, 0 lingering processes, 0 temp leaks).
- `python Tools\check_editor_launcher.py --exe out\build\x64-debug\bin\CascadedEditor.exe`: **PASS** (0 visible windows, 0 lingering processes, 0 temp leaks).
- Live WebSocket headless protocol probe against `CascadedEditor.exe --headless 4000` on isolated `Samples/Empty` copy:
  - Verified `asset-authoring: catalog` exposes 4 `builtin` items with `source`/`defaultName`/`isDirectory`;
  - Verified `create` (folder / C# script / scene / shader) + invalid C# identifier rejection;
  - Verified `list-assets` returns additive `directories` containing empty folder while preserving `AssetEntry` (`path` + `kind` only);
  - Verified `reveal` returns `ok: true, revealed: false` with **0 visible windows** (`EnumWindows`);
  - Verified `rename`, `delete`, and restricted/traversal path rejections (`../escape`, `obj/Bad.cs`, `Shaders.shLib/Foo`).

## Post-Review Remediation
- Staged per-owner custom `IAssetCreator` registration (`AssetTypeCapabilities.Stage` / `ActivateStage`) integrated into `GameAssembly.ReloadCore` so multi-generation hot-reloads with the same `TypeId` succeed atomically and failed reloads roll back cleanly without disturbing the active version (`GameInputTests` `AssetCapabilitiesTests` extended and passing).
- Pre-checked `EnsureNoReparsePointInSubtree` on mirrored product directories before mutating content directories, aligned `GameResourceReload.Entries` release on rename/delete, refined `obj`/`bin` name check to directory operations, and synced `PROTOCOL.md` §2.4 summary table.

