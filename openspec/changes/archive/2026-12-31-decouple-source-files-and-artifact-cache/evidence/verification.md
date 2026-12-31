# ASSET-06 (`decouple-source-files-and-artifact-cache`) Verification Evidence

- **Date**: 2026-12-31
- **Status**: **PASS (Dual-Gate Complete + Dual Independent Review PASS)** — All automated builds, unit tests, static/encapsulation checks, 20/20 GPU suites, dual-config external project HTTP DDC + sparse auto-hydration E2E, quiet launcher/PM/player gates, AND real desktop dual-backend `--interactive` gate (with visual screenshot inspection) **PASS**.

## 1. Dual-Config Build & Binding Lock Verification
- `python build.py --config RelWithDebInfo`: **PASS** (`BUILD SUCCESSFUL`, `check_bindings.py`: 53 interfaces, 7 reverse, 603 physical slots, 0 issues; `EditorWeb` `tsc --noEmit && vite build` PASS).
- `python build.py --config Debug`: **PASS** (`BUILD SUCCESSFUL`, `check_bindings.py`: 53 interfaces, 7 reverse, 603 physical slots, 0 issues; `EditorWeb` PASS).
- Lockfiles & `IMGUIContext/` diff: `git diff -- Tools/CodeGen/binding-methods.lock Tools/CodeGen/interface-ids.lock IMGUIContext/` → **empty (0 bytes changed)**.

## 2. Unit Tests & Static Gates
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false`: **PASS** (`EXIT=0`), including `AssetArtifactCacheTests` (all 8 sections: manifest UTF-8 ordinal / `importHash` / ownership / GUID conflict, `ArtifactCacheConfig` `E_INSECURE_CACHE_CONFIG` / SDK guard, `FileSystemArtifactCache`, `CompositeArtifactCache` L1 quarantine → L2 fallback, real `HttpArtifactCache` + `Tools/artifact_cache_server.py` 401/409/403/413/302-refusal/offline, `AssetIdentityIndex.BuildForProject` & `SceneCodec.ResolveAssetReferences` & `EnsureIdentity` GUID reuse, `EditorAssetReimporter` startup hydration / hand-edit guard / read-through / version invalidation / non-deterministic / I2 live delete manifest prune anti-resurrection / Play abort / `fullRescan` sparse safety / `CancelGenerationAndWait`, backend `AssetAuthoring` read-only artifact & ancestor directory guards + protocol `reimport-artifact`/`sync-artifact` + `ArtifactDisplayProvider` + `ProjectManagerStore.IsValidProjectDirectory`).
- `dotnet run --project Test/Audio/AudioPackageTests/AudioPackageTests.csproj -p:NuGetAudit=false`: **PASS** (`EXIT=0`).
- `python -O -B Tools/test_check_assets.py`: **PASS** (`EXIT=0`).
- `python -O -B Tools/test_artifact_cache_tools.py`: **PASS** (`EXIT=0`).
- `python -O -B Tools/test_export_freeze.py`: **PASS** (`EXIT=0`).
- `out/build/x64-relWithDebugInfo/bin/CoreTests.exe`: **PASS** (`EXIT=0`).
- `out/build/x64-debug/bin/CoreTests.exe`: **PASS** (`EXIT=0`).
- `python Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (`EXIT=0`, 0 violations).
- `python Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug`: **PASS** (`EXIT=0`, 0 violations).

## 3. Dual-Config Dual-Backend GPU Regression (20 / 20 PASS)
All 5 tests (`TestEditorAssetBrowser`, `TestCodeSourceDisplay`, `TestUnifiedContentModel`, `TestCefWebPanel`, `TestEditorAgentControl`) × 2 configs (`x64-relWithDebugInfo`, `x64-debug`) × 2 backends (`vulkan`, `d3d12`) with `--headless 1`: **20/20 EXIT=0**.

## 4. External Project E2E (incl. ASSET-06 `7f`), Project Manager, Standalone Player & Quiet Launcher Gates
- `python -O -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (`EXIT=0`, including `[7f/10]` real C# `--import-artifacts --push-cache` + real `artifact_cache_server.py` HTTP DDC + moved-asset GUID scene & cue + sparse sourceless checkout + CLI `sync-artifacts --pull-only` + `check_assets.py --verify-artifact-hashes` + real `CascadedEditor.exe` startup auto-hydration & dual-backend sparse load + zero-manifest frozen-path `export_standalone.py` & dual-backend `CascadedPlayer.exe` render + `[9/10]` read-only Engine SDK 0 files added/removed/modified).
- `python -O -B Tools/check_external_project.py --build-dir out/build/x64-debug`: **PASS** (`EXIT=0`, all 10 steps incl. `[7f/10]` & `[9/10]`).
- `python -O -B Tools/check_project_manager.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe`: **PASS** (`EXIT=0`, 363 CJK glyphs, dual-backend headless, 0 CEF).
- `python -O -B Tools/check_project_manager.py --exe out/build/x64-debug/bin/CascadedEditor.exe`: **PASS** (`EXIT=0`).
- `python -O -B Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (`EXIT=0`).
- `python -O -B Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe`: **PASS** (`EXIT=0`).
- `python -O -B Tools/check_editor_launcher.py --exe out/build/x64-debug/bin/CascadedEditor.exe`: **PASS** (`EXIT=0`).

## 5. Real Desktop Interactive Gate
- `python -O -B Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive --shots-root ...`: **PASS (`EXIT=0`)** on both `vulkan` and `d3d12`:
  - `1_initial_and_dpi` (`dpi=1.25`, `client=(1280,720)`), `2_maximize_sync` (`2560x1511`), `3_minimize_restore`, `4_custom_resize` (`1102x693`), `5_sendinput_pick_gizmo` (`gizmoPixels=47`), `6_sendinput_camera_and_keys` (`orbitDiff=15.81`, `wheelDiff=3.50`, `frameKeyDiff=12.71`), `6b_file_close_and_empty_reopen`, `7a_docked_game_play_input_pause_step_focus` (`digestChanged=True`, `gamePixelDiff=11.15/11.80`, `popupWindows=0`), `7b_game_edit_preview_presets_and_popup_smoke`, `7c_unity_asset_browser_authoring_and_panel` (`contextMenuDiff=2.52`), `8_clean_exit_and_scene_intact` (`0 graph errors`).
  - Visually inspected key-state PNG screenshots (`01_initial`, `03_picked_gizmo`, `07_game_docked_after`, `10_unity_asset_browser_maximized`, `11_unity_asset_browser_context_menu`) across Vulkan and D3D12 — crisp 3D scene, Gizmo, docked Chinese RuntimeUI HUD, and Unity-style asset browser + context menu with zero visual artifacts.

## 6. Post-Dual-Review Remediation & Re-Verification (2026-12-31)
All Blocking, Major, and Minor findings raised by both independent reviewers were fixed and re-verified:
- **HTTP DDC concurrent PUT atomicity (`Tools/artifact_cache_server.py`)**: serialized existence/digest-check/commit under `ArtifactCacheHttpServer.write_lock`, eliminating TOCTOU cache poisoning and 500 races; added 20-round × 4-thread barrier regression test in `Tools/test_artifact_cache_tools.py` (1×200, 3×409, 0×500, zero poisoning).
- **ReparsePoint / Windows Junction lexical guards (`Tools/asset_artifact_manifest.py`, `Tools/check_assets.py`, `Tools/cascaded_project.py`, `Scripting/Managed/Assets/ArtifactCache.cs`, `Scripting/Managed/Editor/EditorAssetReimporter.cs`)**: added lexical `has_reparse_point_in_path` BEFORE `.resolve()` for `--project` & `localDir`/`remoteDir`/`--cache-dir`; upgraded `StreamToVerifiedFile` to `AssetArtifactPaths.HasReparsePointInPath(full)` and `TryResolveSafeProductPath` to `AssetArtifactPaths.HasReparsePointBelow(m_assetRoot, normalized)`; hardened `_put_fs_cache`/`_backfill_cache_from_file` with kernel-atomic `os.link` immutable commit.
- **Cross-language parity (`Tools/asset_artifact_manifest.py`, `Scripting/Managed/Assets/AssetArtifactManifest.cs`, `Scripting/Managed/Assets/ArtifactCache.cs`)**: aligned Python `artifactCache` directory blacklist (`localDir` strictly relative inside `<project>/.cascaded/`; project root/ancestors, `CAResources`, `CAAssets`, `CAAssets.shader-manifests`, `obj`, `bin`, `*.shlib`, SDK forbidden); enforced canonical lowercase UUID and `|` / whitespace rejection in `importerId` on C#; normalized `AssetArtifactManifest.Serialize` to pure LF (`\n`) for 100% byte-identical C#/Python serialization; rejected URL query/fragment in `HttpArtifactCache` ctor.
- **Editor & Authoring hardening (`Editor/Main.cpp`, `Scripting/Managed/Assets/AssetAuthoring.cs`, `Scripting/Managed/Editor/AssetDisplay.cs`, `Scripting/Managed/Editor/EditorAssetReimporter.cs`, `EditorWeb/src/assets.ts`)**: upgraded `Editor/Main.cpp` to `ValidateArtifactManifestFile` (`schemaVersion == 1`, array of object `entries`, no unknown/duplicate root keys — verified `BAD_MANIFEST_EDITOR_RC=1`); enforced `EnsureNotProtectedSourcelessArtifact` on `resourceRoot` across `RenameEntry`/`DeleteEntry`/`MoveEntry`/`CreateDeclared`/`CreateWithCreator`/`DuplicateEntry` plus fail-closed on corrupt manifest & `CASCADED_EDITOR_PROJECT_ROOT` fallback; unwrapped `CompositeArtifactCache` in `ArtifactDisplayProvider.ProbeCacheStatus`; fixed `EditorAssetReimporter.UpsertManifestEntriesSafe` so directory/file renames preserving `assetGuid` replace the superseded missing-source entry instead of hitting `E_DUPLICATE_GUID`; added「添加到场景」(`add-mesh`) for `.mesh` / `mesh-artifact` in `EditorWeb/src/assets.ts` context menu.
- **Task 6.1 & Adversarial Test Completion (`Test/GameInputTests/AssetArtifactCacheTests.cs`, `Tools/test_check_assets.py`, `Tools/test_artifact_cache_tools.py`)**: added sourceless `.mesh` `add-mesh` (with `MeshGuid`, Undo/Redo, Save, Reopen, moved GUID rebind), `AssetRef<Texture2D>` sourceless GUID resolution, `Directory.Move` GUID preservation & old-entry pruning, `TargetPlatform` switch invalidation, active in-flight `CancelGenerationAndWait()` stress test, positive `ExecuteSyncArtifact`/`ExecuteReimportArtifact`, partial sparse `resourceRoot` guard, `CompositeArtifactCache` L1 probe, intermediate junction refusal, and Python/C# config-parity + junction + concurrent-PUT suites.
- **Post-Remediation Verification Results**:
  - `python build.py --config RelWithDebInfo` & `python build.py --config Debug`: **PASS** (53 interfaces / 603 slots / 0 issues, `EditorWeb` PASS, lockfiles & `IMGUIContext/` diff empty).
  - `python -O -B Tools/test_check_assets.py`, `Tools/test_artifact_cache_tools.py`, `Tools/test_export_freeze.py`: **ALL PASS**.
  - `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release` & `Test/Audio/AudioPackageTests/AudioPackageTests.csproj -c Release`: **ALL PASS**.
  - `Tools/check_interface_encapsulation.py` (`RelWithDebInfo` & `Debug`): **PASS** (`0 violations`).
  - `Tools/check_editor_launcher.py` (`RelWithDebInfo` & `Debug` quiet): **PASS**.
  - `Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`: **PASS** (10/10 incl. `[7f/10]` & `[9/10]`).
  - `CascadedEditor.exe --project <sparse-invalid-AssetArtifacts.json> --headless 5`: **PASS** (`Error: Malformed AssetArtifacts.json: unknown root key 'notAValidManifest'`, `EXIT=1`).
  - `openspec validate --all` (208/208) & `python Tools/check_roadmap.py` (`errors=0`): **PASS**.
