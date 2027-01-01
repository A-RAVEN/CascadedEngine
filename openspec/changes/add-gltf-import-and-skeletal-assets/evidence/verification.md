# ANIM-01 Verification Evidence

- **Build**: `python build.py --config RelWithDebInfo` & `python build.py --config Debug` (**BUILD SUCCESSFUL**, 0 errors, `EditorWeb` `tsc --noEmit && vite build` 0 errors, 0 `CA_BIND()` lock changes).
- **Interface Encapsulation**: `python -B Tools/check_interface_encapsulation.py` on both `x64-relWithDebugInfo` & `x64-debug` (**PASS, 0 violations**).
- **Architecture Isolation Verified**: `ObjFormatParser` and `GltfFormatParser` only produce `ImportedSceneIR` with zero references to `CAAssets/`, `.meta`, `AssetArtifacts.json`, or `CAMH`/`CASK`/`CAAN` codecs; `ASSET-06` `.scene`/`.mat` manifest ban intact.

## 1. Real Managed Unit & Integration Suites (`GameInputTests`, Release & Debug)

Command:
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release --nologo` → **PASS (rc=0)**
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Debug --nologo` → **PASS (rc=0)**

Verified all 8 `ModelImportPipelineTests` suites:
1. `StaticAndSkinnedGlb_DecoupledIR_CamhV2_CaskTopologicalSort_CaanCubicSpline`: static `.glb` → 0-skin-byte CAMH v2 with `PositionStream`, `AlphaTest|DoubleSided` submesh flags, `MaterialSlots`; skinned `.glb` → topological CASK (`parent[i] < i`), remapped & normalized 24B `SkinStream`, CAAN `CubicSpline` triplets (`3*N`); C# `AssetIdentityIndex` & Python `check_assets.py --verify-artifact-hashes` pass both with-source and sparse no-source.
2. `ExternalBinDependency_I2DiffCleanup_SkeletonRetargeting_ReadOnlyGuard_And_Extract`: external `.gltf` + `.bin` hash tracking & invalidation, pure-animation `Walk.glb` with `targetSkeletonGuid` dependency tracking, backend read-only guard on managed sub-asset (even with source present), `Extract` outside `.imported/`, Class 2 I2 diff cleanup removing dropped `Run.anim` while adding `Jump.anim` and preserving `Mesh`/`Idle` GUIDs & extracted copy.
3. `RenameAndWholeSourceDelete_GuidStabilityAndZeroOrphans`: `Hero.glb -> Knight.glb` moves sidecar `.meta`, migrates all 4 sub-assets with identical GUIDs and 0 old orphans (fixed Class 1 stale-source pre-cleanup in `EditorAssetReimporter.RunUnattendedImport`), and whole-source deletion cleans all sub-products and manifest entries to 0.
4. `AdversarialDuplicateNames_NegSparseOffset_And_DuplicateJointLookup`: duplicate mesh/PNG names generate unique deterministic `SubAssetKey`s (fixed `usedTexKeys`/`usedMeshKeys` in `ModelAssetCompiler`), negative `sparse.indices/values.byteOffset` throws `AssetFormatException` (fixed in `GltfFormatParser`), duplicate joint names in `Skeleton.FindJointIndex` allocate 0 B on repeated lookups (fixed reference-based cache in `Skeleton.cs`).
5. `AdversarialMalformedGlbAndGltf_FailClosedWithoutCorruptingOldProducts`: truncated GLB, `../secret.bin` traversal URI, node cycle, OOB accessor all fail closed with `AssetFormatException`.
6. `ObjPipelineRegression_StillProducesIdenticalCamhV1`: `ObjAutoReimporter` routed via `ObjFormatParser` still outputs exact CAMH v1 with empty `subAssetKey`.
7. `GlbParentDrop_And_AssetDetailsImportSettings`: `asset-details` exposes `importSettings` (`scaleFactor`, flags) for `.glb`/`.gltf`/`.obj`; dropping parent `Hero.glb` card in `EditorSceneDocument.DropAssetFromBrowser` resolves primary `.mesh` and populates `MeshGuid`; `EditorWeb/src/assets.ts` preserves selected sub-asset across `list-assets` refreshes.
8. `ExportStandalonePruneAssets_PerClipPruningAndZeroGlbLeak`: `export_standalone.compute_reachable_assets` keeps referenced `Idle.anim` + `.mesh` + `.skel`, prunes unreferenced `Run.anim`, and leaks 0 `.glb` files.

## 2. External Project & Editor Integration Gates

- `python -B Tools/check_external_project.py`: **10/10 PASS** (including sparse `ASSET-06` hydration, live auto-reimport, standalone export, negative tests, read-only SDK zero-write).
- `python -B Tools/check_editor_launcher.py` (quiet + `--interactive` background + `--interactive --input-mode foreground`): **PASS** on Vulkan & D3D12.
