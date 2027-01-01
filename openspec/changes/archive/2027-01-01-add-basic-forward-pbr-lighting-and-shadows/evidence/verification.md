# Verification Evidence: `RENDER-01` (`add-basic-forward-pbr-lighting-and-shadows`)

- **Date**: 2027-01-01
- **Commits**: `faaa7752`, `8dae2473` → `d3f51760` (worktree merge), `f9a5ebac` (dual-review fixes)
- **Binding Lock Diff**: `0` changes to `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`

## Automated Verification Results

1. **Dual-Config Builds & Interface Encapsulation**:
   - `python -B build.py --config RelWithDebInfo` & `--config Debug`: **PASS**.
   - `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` & `--build-dir out/build/x64-debug`: **PASS (0 violations)**.
2. **Managed Unit & Regression Suites (`GameInputTests`, Debug & Release)**:
   - `dotnet run --project Test/GameInputTests/GameInputTests.csproj` & `-c Release`: **PASS** — `RENDER-01 ForwardPbrTests (7 suites)` covering `PbrMaterial` (`[AssetType]` `.mat` codec), `DirectionalLight`/`PbrMaterialBinding` components, light ortho projection & shadow UV math, `PKG-02` `.scene → .mat → .tex` pruning closure, dual-root & single-root `AssetDatabase.ResolveReference/Prepare` resolution (including root-fixed single-root `ResolvedByGuid` without self-conflict and strict dual-root `CAResources/CAAssets` duplicate GUID conflict rejection), and `ModelImportPipelineTests` (`w = 0` missing-tangent marker).
3. **Dual-Backend Forward PBR & Shadow GPU Pixel Oracle (`RelWithDebInfo` & `Debug` Validation Layers)**:
   - `python -B Tools/check_forward_pbr.py --config RelWithDebInfo`: **PASS (7/7)**.
   - `python -B Tools/check_forward_pbr.py --config Debug`: **PASS (7/7, Debug Validation Layers 0 errors)**.
   - Vulkan & D3D12 bit-for-bit aligned pixel readings:
     - Checker UV sampling: `checkerTL=(207,19,18)`, `checkerTR=(19,207,18)`
     - Metallic vs Roughness peak highlight: `metalPeak=255`, `roughPeak=165`
     - Main directional shadow vs lit ground: `shadowLuma=45`, `litLuma=198`
     - Dual-root dev-mode `AssetRef` resolution (`.png+guid`, guid-only, stale path+guid, `.tex`, fallback): `alpha=(210,18,18) beta=(18,211,18) gamma=(18,18,212) delta=(210,211,18) fallback=(210,210,212)`
     - Feature coverage (Step 7): `NormalTexture` (`flatN=189` vs `tiltN=60`), `MetallicRoughnessTexture` (`metalTexPeak=255` vs `roughTexPeak=165`), `AlphaCutoff=0.5` forward + 3-stream `ShadowUvStreamLayout` cutout shadow (`cutoutHoleGround=115` vs `cutoutBorderShadow=54`)
     - Steady-state `extraSubmits=0`, `structAllocs=0`; `--background-input` strict `PBR_ORACLE` assertion + `0` focus theft; `PKG-02` prune & `PKG-03` 2D zero `Cascaded.Rendering.dll` leak.
4. **Editor & External Project Regression**:
   - `check_editor_launcher.py` (quiet + `--interactive` Vulkan/D3D12) & `check_external_project.py` (10/10): **PASS**.
5. **Dual Independent Final Reviews**:
   - Execution & Acceptance Reviewer: **`APPROVE`** (on `f9a5ebac`).
   - Implementation & Adversarial Reviewer: **`APPROVE`** (all REVERIFY adversarial checks PASS on `f9a5ebac`).
