# Verification Evidence — `AUD-01` (`add-optional-audio-engine-package`)

Date: 2026-12-29

## 1. Implementation Scope

- **Independent Optional Package (`Packages/Audio/`)**:
  - `Packages/Audio/CMakeLists.txt` + `Packages/Audio/Cascaded.Audio.csproj` (zero modifications to root `CMakeLists.txt`, `Scripting.Managed`, `TwoPass2D`, `Empty`, or any C++ core interface/binding).
  - Fetches MIT-0 `miniaudio` `0.11.21` (with bundled `extras/stb_vorbis.c` for OGG) into `out/audio/_deps/miniaudio-src` via CMake `FetchContent` with offline `FETCHCONTENT_SOURCE_DIR_MINIAUDIO` discovery; compiles strictly with `MA_NO_ENGINE`, `MA_NO_NODE_GRAPH`, `MA_NO_GENERATION`, `MA_NO_ENCODING`.
- **Dual-Payload `CAAU` (`.aud`) Binary Format & Importer (`CaauFormat.h`, `AudioSourceImporter.cs`)**:
  - 64-byte little-endian header (`magic="CAAU"`, `formatVersion=1`, `sampleRate`, `channels`, `loadMode`, `encoding`, `totalFrames`, `loopStartFrame`, `loopEndFrame`, `payloadOffset`, `payloadBytes`, `sourceHash64`).
  - Auto/explicit dual payload: `Preload` decodes + resamples to target rate (default 48 kHz) + optional `forceMono` to raw `PCM_F32`; `Stream` validates and wraps compressed source bytes verbatim without PCM expansion.
  - Read-only `.meta` `"import"` section parsing (zero disk writes when `.meta` is absent); explicit diagnostics on corrupt/truncated inputs.
- **Self-Developed C++20 Lock-Free Real-Time Mixer (`AudioNativeApi.h`, `AudioDsp.h`, `AudioMixer.cpp`, `MiniaudioImpl.cpp`)**:
  - Lock-free SPSC command queue (`1024`), atomic double-buffered Listener snapshot, background streaming decode thread + preallocated `StreamSlot` SPSC stereo float ring buffers (`32768` samples each).
  - Preallocated Voice pool (default 64 physical + 64 virtual) with priority stealing, voice virtualization (accurate cursor/loop progression + seamless physical promotion), linear-interpolation Pitch resampling, millisecond parameter smoothing ramps (de-clicking), FTZ/DAZ, and NaN/Inf sanitization.
  - DAG Bus Tree (`Master` ← `BGM`/`SFX`/`UI`/`Voice` + `ReverbReturn`), per-bus gain/mute/solo/Biquad LowPass & HighPass, preallocated stereo Freeverb send reverb, sidechain Ducking (`Voice` → `BGM`), `Master` soft limiter (`|y| <= 1.0`), extensible `ISpatializer` (`StereoPannerSpatializer`, right-handed Y-up, Inverse/Logarithmic/Linear attenuation, equal-power stereo panning, occlusion low-pass/gain hook with zero Jolt dependency), and deterministic `ca_audio_render_offline`.
- **Managed Authoring Layer & `Samples/PhysicsSandbox3D` Integration**:
  - `AudioEngineRuntime` (safe handle, auto-silent in headless/agent/null environments, `SoundCue` cooldown/max-instances/variant randomization), `[AssetType("audio.sound-cue")]` `SoundCueAsset` (`.cue`), `[AssetType("audio.mixer-snapshot")]` `AudioMixerSnapshotAsset` (`.mix`), `[SceneComponent("audio.listener")]` / `[SceneComponent("audio.source")]` (`AssetRef<SoundCueAsset>`), and `AudioSceneWorld` (Play/Pause/Stop isolation).
  - `Samples/PhysicsSandbox3D/generate_audio_fixtures.py` + `Samples/PhysicsSandbox3D/CAResources/Audio/` (4 procedural royalty-free WAVs + 3 `.cue` assets with `3D-08` `assetGuid` headers) integrated via `Samples/PhysicsSandbox3D/build.py` and `SandboxProject.cs`.

## 2. Build & Verification Results

| Check | Command | Result |
| --- | --- | --- |
| RelWithDebInfo default engine build | `python build.py --config RelWithDebInfo --render-fixtures` | **PASS** (0 errors; verified **0** audio DLLs in `out/build/x64-relWithDebugInfo/bin/`) |
| Debug default engine build | `python build.py --config Debug --render-fixtures` | **PASS** (0 errors; verified **0** audio DLLs in `out/build/x64-debug/bin/`) |
| Packages/Audio native build + `PhysicsSandbox3D` | `python Samples/PhysicsSandbox3D/build.py` | **PASS** (`0` warnings, `0` errors; `CascadedAudioNative.dll` + `Cascaded.Audio.dll`) |
| Native offline deterministic mixer tests | `out\audio\Release\AudioMixerTests.exe` | **PASS** (`rtAllocs=0` via thread-local `operator new` probe, `maxDelta=0.0449`, `peak=1.0`, `duckGain=0.250->0.996`, `cur=2048->12288->17408`, `streamRms=0.353`) |
| Managed audio package tests | `dotnet run --project Test\Audio\AudioPackageTests\AudioPackageTests.csproj --no-launch-profile` | **PASS** (CAAU + `.meta`, `SoundCue` cooldown/max-instances, Snapshot low-pass, `3D-08` move tracking, `3D-09` sub-scene audio, Play/Pause/Stop isolation) |
| Static asset validator on `PhysicsSandbox3D` | `python -B Tools/check_assets.py --project Samples/PhysicsSandbox3D` | **PASS** (`files=15, metas=0, indexed_guids=3, errors=0, broken_refs=0`) |
| Native CoreTests (RelWithDebInfo & Debug) | `CoreTests.exe` (both configs) | **PASS** |
| Managed GameInputTests | `dotnet run --project Test\GameInputTests\GameInputTests.csproj --no-launch-profile` | **PASS** |
| Interface encapsulation (RelWithDebInfo & Debug) | `python -B Tools/check_interface_encapsulation.py --build-dir ...` | **PASS** (`0 violations` on both configs) |
| Dual-backend GPU regression | `python -B Tools/run_gpu_regression.py` | **PASS** (Vulkan 16/16, D3D12 16/16, 0 visible windows) |
| Headless `TestPhysicsSandbox3D` (Vulkan & D3D12) | `GPUBackendTester.exe --headless 1 --backend vulkan/d3d12 --test TestPhysicsSandbox3D` | **PASS** (both backends) |
| Quiet launcher gate (RelWithDebInfo & Debug) | `python -O Tools/check_editor_launcher.py --exe out/build/.../CascadedEditor.exe` | **PASS** (both configs, 2D + 3D + 0 lingering + 0 temp leaks) |
| Real-desktop interactive gate (Vulkan & D3D12) | `python -O Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive --backends vulkan d3d12` | **PASS** (all steps `1`–`8` PASS on both Vulkan & D3D12; high-res screenshot visually verified showing `Audio` folder & declared `Audio / Sound Cue` + `Audio / Mixer Snapshot` in Asset Browser context menu) |
