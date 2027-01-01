# Verification Evidence: `ANIM-02` (`add-skeletal-animation-and-gpu-skinning`)

## 1. Build & Binding Lock Verification
- `python build.py --config RelWithDebInfo`: **BUILD SUCCESSFUL**
- `Packages/Animation/Cascaded.Animation.csproj`: pure managed `net8.0`, 0 native DLLs, 0 warnings/errors.
- `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`: **0 diff**

## 2. CPU Analytical & Parallel Tests (`GameInputTests`)
- `dotnet test Test/GameInputTests/GameInputTests.csproj -c Release`: **PASS (100%, 0 failures)**
  - `SkeletalAnimationTests.StepInterpolation_LeftClosedRightOpenBoundary_AndLastClamp`: exact `[times[c], times[c+1])` boundary at `t=1.0` & last-keyframe clamp.
  - `SkeletalAnimationTests.LinearQuaternion_ShortestArcAcrossOppositeHemisphere`: negated opposite-hemisphere quaternion takes +45 deg short arc.
  - `SkeletalAnimationTests.CubicSplineHermite_ExactAnalyticalGroundTruthWithNonUnitDeltaT`: exact Khronos glTF 2.0 App. C Hermite ground truth with non-unit `dt = 2.5` (only tangent terms scaled by `dt`).
  - `SkeletalAnimationTests.Crossfade_UncoveredJointBindPoseFallback_AndLoopWrapEvents`: crossfade alpha blend, uncovered joint fallback to `.skel` bind pose, exact loop-wrap event ordering `[prev, Duration)` -> `[0, wrapped)`, zero events on `Scrub()`.
  - `SkeletalAnimationTests.AsymmetricTwoBoneFk_BoneSocket_AndGpuTransposeEquivalence`: non-symmetric 2-bone rotation + translation FK (`worldM = localM * parentWorldM`, `skinM = invBind * worldM`), bone socket world matrix, and single-Transpose GPU `mul(gpuSkinM, pos)` equivalence.
  - `SkeletalAnimationTests.AnimationSystem_ParallelVsSerial_BitForBitIdenticalAcross16Characters`: 16 animators parallel vs serial bit-for-bit identical `SkinMatrices`.
  - `SkeletalAnimationTests.SkinnedComponents_SourceGeneratorRoundTrip_DualWriteAssetRefs_AndNonDestructivePreview`: `SkinnedMeshRenderer` & `Animator` source-generated dual-write `AssetRef<Mesh/Skeleton/AnimationClip>` round-trip + `EditorSceneDocument.AnimationPreviewSession` non-destructive play/pause/scrub (0 `.scene` mutation).

## 3. Dual-Backend GPU Skinning Pixel Regression & Standalone Export (`Tools/check_skeletal_animation.py`)
- `python -B Tools/check_skeletal_animation.py --config RelWithDebInfo`: **PASS**
  - `[ANIM-02] 1/5`: SDK staged with `Animation` package + `SkinnedLit.slang`.
  - `[ANIM-02] 2/5`: `SkinnedLit.slang` compiled cleanly on Vulkan SPIR-V & D3D12 DXIL with 0 warnings; `check_assets.py --verify-artifact-hashes` PASS.
  - `[ANIM-02] 3/5`: Standalone export with `--prune-assets`: `Cascaded.Animation.dll` present, `Arm.mesh`/`Skeleton.skel`/`Idle.anim` kept, `UnusedClip.anim` pruned, 0 `.glb` leak; non-animated 2D project export has 0 `Cascaded.Animation.dll` leak (`PKG-03` purity).
  - `[ANIM-02] 4/5 [vulkan]`: GPU skinning pixel oracle PASS — `bind(488,291)=RGB(163,17,18)`, `rot(695,429)=RGB(16,168,18)`, `old(834,291)=RGB(13,20,64)`, `extraSubmits=0`, steady `structAllocs=0`.
  - `[ANIM-02] 4/5 [d3d12]`: GPU skinning pixel oracle PASS — `bind(488,291)=RGB(163,17,18)`, `rot(695,429)=RGB(16,168,18)`, `old(834,291)=RGB(13,20,64)`, `extraSubmits=0`, steady `structAllocs=0` (pixel-for-pixel identical to Vulkan!).

## 4. Pending Final Batch Gate
- Task 3.3 (Debug build + full dual-gate + dual independent final reviews) will be completed in the final Batch G+H verification pass before archive.
