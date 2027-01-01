# ANIM-02 Verification Evidence

- **Build**: `python build.py --config RelWithDebInfo` & `python build.py --config Debug` (**BUILD SUCCESSFUL**, 0 errors, 0 `CA_BIND()` lock changes).
- **Interface Encapsulation**: `python -B Tools/check_interface_encapsulation.py` on both `x64-relWithDebugInfo` & `x64-debug` (**PASS, 0 violations**).
- **PKG-03 Optional Package Purity**: `Cascaded.Animation` is 100% pure-managed optional SDK package; clean 2D export verified to contain 0 `Cascaded.Animation.dll` leaks.

## 1. Real Managed Unit & Integration Suites (`GameInputTests`, Release & Debug)

Command:
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release --nologo` → **PASS (rc=0)**
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Debug --nologo` → **PASS (rc=0)**

Verified all 8 `SkeletalAnimationTests` suites:
1. `StepInterpolation_LeftClosedRightOpenBoundary_AndLastClamp`: exact `[times[c], times[c+1])` boundary at `t == 1.0` & end clamp.
2. `LinearQuaternion_ShortestArcAcrossOppositeHemisphere`: negated opposite-hemisphere quaternion takes shortest `+45°` arc.
3. `CubicSplineHermite_ExactAnalyticalGroundTruthWithNonUnitDeltaT`: analytical match `< 1e-5` with non-unit `dt = 2.5`.
4. `Crossfade_UncoveredJointBindPoseFallback_AndLoopWrapEvents`: uncovered joint falls back to bind pose (no stale residual), loop-wrap event ordering, `Scrub` fires 0 gameplay events.
5. `AdversarialLoopWrapExactDurationBoundary_ZeroAlloc_AndScrubNaN`: exact `t == Duration` boundary events fire `1×` on 1-wrap and `2×` on 2-wraps, steady + loop-wrap `Update` allocates strictly **0 B** (in-place insertion sort in `SortSlice`), `Scrub(NaN/-5/+Inf)` safely clamps to finite `[0, Duration]`.
6. `AsymmetricTwoBoneFk_BoneSocket_AndGpuTransposeEquivalence`: non-symmetric 2-bone FK matches `SceneTransformMath` row-vector convention, `TryGetBoneWorldMatrix` bone socket matches, single `Transpose` GPU packing matches HLSL `mul(skinM, float4(pos, 1))`.
7. `ScriptTaskScopeParallelFor_And_AnimationSystem_BitForBitIdentical`: direct `ScriptTaskScope.ParallelFor` edge counts (`0, 1, 2, 7, 129`), exception propagation, cancellation, and bit-for-bit equality between serial, `ScriptTaskScope.ParallelFor`, and fallback parallel across 16 characters × 5 steps.
8. `SkinnedComponents_SourceGeneratorRoundTrip_DualWriteAssetRefs_AndNonDestructivePreview`: `SkinnedMeshRenderer`/`Animator` source-gen v5 scene round-trip + end-to-end non-destructive Inspector `SliderFloat` preview → `EditorSceneDocument.GetAnimationPreviewOverride()` → `ViewportFrame.AnimationPreview` → `AnimationSystem.ApplyPreviewOverride()` updating pose in `ViewportPurpose.Preview` with `Dirty == false`, `.scene` bytes unchanged, and `ViewportPurpose.Game` ignoring preview overrides.

## 2. Dual-Config & Dual-Backend GPU Skinning Oracle (`Tools/check_skeletal_animation.py`)

Verified on **BOTH `RelWithDebInfo` AND `Debug`** (`--config RelWithDebInfo` & `--config Debug`):
- SDK staging with `Animation` package + `SkinnedLit.slang` compiled to Vulkan SPIR-V & D3D12 DXIL with **0 warnings**.
- `--prune-assets` per-clip pruning (`Idle.anim` kept, `UnusedClip.anim` pruned, 0 `.glb` leaked) & `PKG-03` 2D export purity (0 `Cascaded.Animation.dll`).
- Live native `ScriptTaskScope.ParallelFor` (`SceneRuntime.Active.Tasks`, `taskScopeUsed=1`, `parallelExact=1`) across 140 crowd instances + 4 oracle instances.
- Live 2× `StructuredBuffer` palette expansion (`Frame 1: 256 -> Frame 2: 512`, `cap=512`) with deferred old-buffer retirement and steady `extraSubmits=0`, `structAllocs=0`, 0 Vulkan/D3D12 Debug Validation Layer errors.
- Pixel-for-pixel identical GPU skinning oracle on **Vulkan & D3D12** in **both `--headless 6` AND `--background-input` + `player.screenshot` (0 OS focus theft)**:
  - `bind` (RED): `RGB(163, 17, 18)`
  - `rot` (+90° Z, GREEN): `RGB(16, 168, 18)`
  - `fade` (crossfade midpoint `alpha=0.5`, YELLOW): `RGB(163, 168, 18)`
  - `unbound` (empty `CpuSkinMatrices` bind-pose fallback, CYAN): `RGB(16, 168, 177)`
  - `old` (undeformed tip, sky): `RGB(13, 20, 64)`
