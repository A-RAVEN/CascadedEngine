# Verification Evidence: `add-forward-multilight-ibl-and-hdr-post` (`RENDER-03`)

Date: 2027-01-02

## 1. Summary of Implemented Scope
- `D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.cpp`: mapped `DepthWriteMask` from `depthStencilStates.depthWriteEnable` (`D3D12_DEPTH_WRITE_MASK_ALL` / `D3D12_DEPTH_WRITE_MASK_ZERO`) to match Vulkan read-only depth-tested sky/overlay behavior without changing any C++/C# binding lockfiles.
- `Packages/Rendering/LightingComponents.cs`: added `[SceneComponent]` `PointLight` (`cascaded.rendering.point_light` v1), `SpotLight` (`cascaded.rendering.spot_light` v1), and `EnvironmentLighting` (`cascaded.rendering.environment_lighting` v1), with finite/NaN-safe sanitization and idempotent `RenderingSceneComponents.Register`.
- `Packages/Rendering/Resources/Shaders/`:
  - `PbrCommon.hslang`: extended `PbrSceneLight` (320 B), added `PbrLocalLight` (64 B), `PbrEvaluateLocalLights` (Cook-Torrance + smooth window attenuation + spot cone), `PbrEvaluateSkyColor`, `PbrFresnelSchlickRoughness`, and `PbrEvaluateEnvironmentIbl`; `PbrShadeSurface` outputs un-tonemapped linear HDR (`alpha = 1.0`).
  - `ForwardPbr.slang` & `ForwardPbrSkinned.slang`: bound `StructuredBuffer<PbrLocalLight> localLights` and write linear HDR radiance to `E_R16G16B16A16_SFLOAT`.
  - Added `SkyAtmosphere.slang` (z=1.0 `eLEqual`, `depthWriteEnable=false`), `BloomFilter.slang` (half-res bright extract + separable 9-tap Gaussian blur), and `PostProcessToneMap.slang` (exposure + Bloom + ACES + Linear→sRGB for `hdr.a > 0.5`; exact `ClearColor` or `discard` preservation for `hdr.a <= 0.5`).
- `Packages/Rendering/ForwardPbrRenderer.cs`: single-`frame.Graph` 4-pass HDR pipeline (Pass 1 Shadow → Pass 2 HDR Forward + Sky → Pass 3 optional half-res Bloom with 0-pass bypass when `BloomIntensity <= 0` → Pass 4 ToneMap), deterministic parent-child solved local lights up to `MaxLocalLights = 32`, steady-state `LastExtraUploadSubmissions == 0` and `LastShaderStructAllocations == 0`.
- `Tools/stage_engine_sdk.py`: added `SkyAtmosphere.slang`, `BloomFilter.slang`, and `PostProcessToneMap.slang` to SDK audit.
- `Samples/ActionVerticalSlice3D/`: synced all 8 rendering shaders byte-identically; updated `build.py` / `Arena.scene` with `EnvironmentLighting` + warm `PointLight` + ramp `SpotLight` and darkened `.pause-backdrop` for HDR readability; updated `Tools/check_action_vertical_slice.py` procedural sky classifier and `scene_entity_count == 11`.

## 2. Executed Commands & Results

| Check | Config / Backend | Result | Key Metrics |
| --- | --- | --- | --- |
| `python -B build.py --config RelWithDebInfo` | RelWithDebInfo | PASS | 0 errors |
| `python -B build.py --config Debug` | Debug | PASS | 0 errors |
| `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` & `x64-debug` | Dual | PASS | 0 violations |
| `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release` & `-c Debug` | Dual | PASS | All tests incl. `MultiLight_EnvironmentLighting_AndHdrLayouts` (`320B/64B`, parent-child world lights, 32-light cap, NaN rejection) |
| `python -B Tools/check_forward_pbr.py --config RelWithDebInfo` | Vulkan & D3D12 | PASS (12/12) | `10/12 MultiLight`: `red=(236,99,72) blue=(76,151,225) darkLuma=0.0`; `11/12 SkyIbl`: `zenith=(178,202,224) horizon=(199,213,227) metalIblLuma=125.4`; `12/12 HdrBloom`: `clearBg=(5,8,20) haloOff=8.2 haloOn=30.1 expLo=151.3 expHi=243.9`; Vulkan/D3D12 MAD `0.00` across all 7 scenes; `extraSubmits=0`, `structAllocs=0` |
| `python -B Tools/check_forward_pbr.py --config Debug` | Vulkan & D3D12 (Validation Layers) | PASS (12/12) | 0 Validation Layer / D3D12 Debug Layer errors; Vulkan/D3D12 MAD `0.00` |
| `python -B Tools/check_skeletal_animation.py` | RelWithDebInfo | PASS (5/5) | Zero regression |
| `python -B Tools/check_action_vertical_slice.py --config RelWithDebInfo` & `--config Debug` | Vulkan & D3D12 | PASS (All 4 stages) | `extraSubmits=0`, `structAllocs=0`, `headlessDiff=0.0`, `idleDiff=0.0`, `pauseDiff=0.229`, Debug Validation 0 errors |
| `git diff Tools/CodeGen/interface-ids.lock Tools/CodeGen/binding-methods.lock Samples/PhysicsSandbox3D` | — | PASS | Empty diff (0 bytes changed) |
