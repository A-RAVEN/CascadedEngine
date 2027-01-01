# Verification Evidence: `ANIM-03` (`add-code-first-anim-pipeline-and-readonly-graph`)

- **Date**: 2027-01-01
- **Commits**: `8e4d2a82` → `29901cec` (worktree merge), `f9a5ebac` (dual-review fixes)
- **Binding Lock Diff**: `0` changes to `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`

## Automated Verification Results

1. **Dual-Config Builds & EditorWeb Build**:
   - `python -B build.py --config RelWithDebInfo`: **PASS** (`dist/anim-graph.html` verified by `build.py:1260`, 0 `CA2255` warnings).
   - `python -B build.py --config Debug`: **PASS** (`0` warnings on `Scripting.Managed` / `AnimInspectCommand`).
2. **Interface Encapsulation (Dual-Config)**:
   - `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo`: **PASS (0 violations)**.
   - `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug`: **PASS (0 violations)**.
   - Confirmed zero reverse static references from `Scripting.Managed` / `Scripting.Editor` to `Cascaded.Animation`.
3. **Managed Unit & Regression Suites (`GameInputTests`, Debug & Release)**:
   - `dotnet run --project Test/GameInputTests/GameInputTests.csproj` & `-c Release`: **PASS** — `ANIM-03 AnimPipelineTests (10 suites)` including FSM priority/`[CallerArgumentExpression]`/`ValidateTopology()`/`AnimTrigger`, `BlendSpace1D` SyncMarkers (incl. duplicate marker interval alignment & cross-marker/cross-loop monotonic events), `AvatarMask` Override/Additive, `AnimMontage` (`[AssetType]` `.montage` codec, `RateScale`, section `Clip`, contiguous `NotifyState`, Must-End on interrupt/jump/stop/dispose), `Inertializer` (`-2.5*x/v` overshoot-free quintic decay, 0 B hot-path GC), `TwoBoneIK`/`LookAtSolver`, `AnimDebugRegistry` on-demand + reference-checked unregister, `anim.inspect` JSON/Mermaid (incl. multi-entity unique global state IDs), `EditorProtocol` whitelist, and `PKG-02` `.scene → .montage → .anim → .skel` pruning closure.
4. **Dual-Backend GPU Skinning & Pipeline Oracle (`RelWithDebInfo` & `Debug` Validation Layers)**:
   - `python -B Tools/check_skeletal_animation.py --config RelWithDebInfo`: **PASS** (Vulkan & D3D12 pixel-identical across all 8 states incl. `inert`, `ik`, `montage`; `--background-input` 0 focus theft; `PKG-03` 2D zero `Cascaded.Animation.dll` leak).
   - `python -B Tools/check_skeletal_animation.py --config Debug`: **PASS** (Vulkan & D3D12 Validation Layers 0 errors).
5. **Editor & External Project Dual Gates**:
   - `python -B Tools/check_editor_launcher.py` (clean-env quiet gate): **PASS**.
   - `python -B Tools/check_editor_launcher.py --interactive` (background zero-focus-theft, Vulkan & D3D12 all 13 checks + key screenshots visually inspected): **PASS**.
   - `python -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo`: **PASS (10/10)**.
6. **Dual Independent Final Reviews**:
   - Execution & Acceptance Reviewer: **`APPROVE`** (after verifying `f9a5ebac`).
   - Implementation & Adversarial Reviewer: **`APPROVE`** (all 6 REVERIFY adversarial suites PASS on `f9a5ebac`).
