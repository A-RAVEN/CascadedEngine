# Verification Evidence: `ANIM-01` (`add-gltf-import-and-skeletal-assets`)

## 1. Build & Binding Lock Verification
- `EditorWeb`: `npm run build` (`tsc --noEmit && vite build`) — **PASS (0 errors)**
- `python build.py --config RelWithDebInfo`: **BUILD SUCCESSFUL**
- `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`: **0 diff**
- `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: **PASS (0 violations)**

## 2. Unit & Integration Verification (`GameInputTests`)
- `dotnet test Test/GameInputTests/GameInputTests.csproj -c Release`: **PASS (100%, 0 failures)**
  - `ModelImportPipelineTests.StaticAndSkinnedGlb_DecoupledIR_CamhV2_CaskTopologicalSort_CaanCubicSpline`:
    - Static `.glb` -> CAMH v2 with `HasSkinning=false`, 0 skin bytes, `PositionStream`, `AlphaTest | DoubleSided` submesh flags, `MaterialSlots`.
    - Skinned `.glb` -> topologically sorted `CASK` (`Hips=0 parent=-1`, `Spine=1 parent=0`), remapped joint indices, normalized weights `(0.5, 0.5, 0, 0)`, `CAAN` v1 `Linear` & `CubicSpline` `(inTangent, value, outTangent)` triplets.
    - `ASSET-06` native ban preserved: 0 `.scene`/`.mat` entries in `AssetArtifacts.json`.
    - Full-chain C# `AssetIdentityIndex.BuildForProject` & Python `Tools/check_assets.py --verify-artifact-hashes` passed both with-source and sparse no-source!
  - `ModelImportPipelineTests.ExternalBinDependency_I2DiffCleanup_SkeletonRetargeting_ReadOnlyGuard_And_Extract`:
    - External `.bin` tracked in `externalSourceHashes` and invalidates `importHash` on change.
    - Pure animation `Walk.glb` retargeted to external `Hero.skel` via `targetSkeletonGuid` + `dependencyGuids`.
    - Backend read-only guard blocks direct delete of managed sub-assets even when source exists.
    - `ExecuteExtractSubAsset` writes independent copy outside `.imported/` (not in `AssetArtifacts.json`, survives source reimport/clip removal).
    - Class 2 `I2` diff cleanup removes disappeared `Run.anim` while preserving `Hero.mesh` & `Idle.anim` GUIDs.
  - `ModelImportPipelineTests.AdversarialMalformedGlbAndGltf_FailClosedWithoutCorruptingOldProducts`:
    - Truncated GLB, `../secret.bin` path traversal, node hierarchy cycle, out-of-bounds accessor all rejected with `AssetFormatException`.
  - `ModelImportPipelineTests.ObjPipelineRegression_StillProducesIdenticalCamhV1`:
    - `.obj` routed through `ObjFormatParser -> ImportedSceneIR -> ModelAssetCompiler` produces exact CAMH v1 with `importerId="builtin.obj-to-mesh"` and `subAssetKey=""`.
  - `ModelImportPipelineTests.ExportStandalonePruneAssets_PerClipPruningAndZeroGlbLeak`:
    - `Tools/export_standalone.py` `compute_reachable_assets` keeps referenced `Hero.mesh` / `Skeleton.skel` / `Idle.anim`, prunes unreferenced `Run.anim`, and leaks 0 `.glb` files.

## 3. External Project & Asset Pipeline Gate
- `python -B Tools/check_external_project.py`: **PASS (10/10)** including `[6b/10]` PNG/OBJ auto-reimport, `[7f/10]` ASSET-06 E2E + HTTP DDC + sparse hydration, `[8/10]` all 11 negative tests, `[9/10]` read-only SDK zero-write invariant.

## 4. Pending Final Batch Gate
- Dual-config Debug build + full dual-gate (`--interactive` background + explicit `--input-mode foreground`) will be completed in the final Batch G+H verification pass before archive.
