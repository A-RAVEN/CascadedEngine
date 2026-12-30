using System;
using System.Collections.Generic;
using System.Numerics;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Cascaded.Audio;

/// <summary>
/// 场景音频世界同步器（镜像 JoltSceneWorld）：
/// 绑定试玩期场景快照，驱动 audio.listener 与 audio.source（含 3D-09 子场景实例），
/// 联动 Play / Pause / Stop 生命周期且绝不回写编辑文档。
/// </summary>
public sealed class AudioSceneWorld : IDisposable
{
    private readonly AudioEngineRuntime runtime;
    private readonly bool ownsRuntime;
    private readonly SceneModel scene;
    private readonly SceneComponentRegistry registry;
    private readonly string contentRoot;
    private readonly string productRoot;
    private AssetIdentityIndex identityIndex;
    private readonly IDisposable hotReloadSub;
    private readonly Dictionary<string, uint> entityVoices = new(StringComparer.Ordinal);
    private readonly Dictionary<string, float> externalOcclusion = new(StringComparer.Ordinal);
    private readonly List<string> startupErrors = new();
    private float? lastAppliedMasterGain;
    private bool lastPaused;
    private bool disposed;

    public AudioEngineRuntime Runtime => runtime;
    public IReadOnlyList<string> StartupErrors => startupErrors;

    public AudioSceneWorld(
        AudioEngineRuntime runtime,
        SceneModel scene,
        SceneComponentRegistry registry,
        string contentRoot,
        string productRoot,
        bool ownsRuntime = false)
    {
        this.runtime = runtime ?? throw new ArgumentNullException(nameof(runtime));
        this.scene = scene ?? throw new ArgumentNullException(nameof(scene));
        this.registry = registry;
        this.contentRoot = contentRoot;
        this.productRoot = productRoot;
        this.ownsRuntime = ownsRuntime;
        identityIndex = !string.IsNullOrWhiteSpace(productRoot) && System.IO.Directory.Exists(productRoot)
            ? AssetIdentityIndex.Build(productRoot)
            : (!string.IsNullOrWhiteSpace(contentRoot) && System.IO.Directory.Exists(contentRoot)
                ? AssetIdentityIndex.Build(contentRoot)
                : null);
        hotReloadSub = AssetHotReloadHub.Subscribe(OnAssetsReloaded);
        StartInitialSources();
    }

    private void OnAssetsReloaded(AssetReloadEvent ev)
    {
        if (disposed || ev == null) return;
        bool touchedAudio = false;
        if (!string.IsNullOrWhiteSpace(productRoot))
        {
            if (runtime.InvalidateClipsUnder(productRoot, ev.ChangedAssetPaths) > 0) touchedAudio = true;
            if (runtime.InvalidateClipsUnder(productRoot, ev.DeletedAssetPaths) > 0) touchedAudio = true;
        }
        foreach (string rel in ev.ChangedAssetPaths)
        {
            if (rel.EndsWith(".cue", StringComparison.OrdinalIgnoreCase) ||
                rel.EndsWith(".aud", StringComparison.OrdinalIgnoreCase))
            {
                touchedAudio = true;
                break;
            }
        }
        if (!touchedAudio)
        {
            foreach (string rel in ev.DeletedAssetPaths)
            {
                if (rel.EndsWith(".cue", StringComparison.OrdinalIgnoreCase) ||
                    rel.EndsWith(".aud", StringComparison.OrdinalIgnoreCase))
                {
                    touchedAudio = true;
                    break;
                }
            }
        }
        if (touchedAudio && !string.IsNullOrWhiteSpace(productRoot) && System.IO.Directory.Exists(productRoot))
        {
            try { identityIndex = AssetIdentityIndex.Build(productRoot); }
            catch (Exception) { }
        }
    }

    private SoundCueAsset LoadCue(string cueKey, string cueGuid = null)
    {
        // Prefer runtime asset root (CAAssets); fall back to contentRoot for legacy tests.
        if (!string.IsNullOrWhiteSpace(productRoot) && System.IO.Directory.Exists(productRoot))
        {
            try
            {
                return AudioEngineRuntime.LoadCueFile(productRoot, cueKey, cueGuid, identityIndex);
            }
            catch (System.IO.FileNotFoundException) when (!string.IsNullOrWhiteSpace(contentRoot) &&
                                                          !string.Equals(productRoot, contentRoot, StringComparison.OrdinalIgnoreCase) &&
                                                          System.IO.Directory.Exists(contentRoot))
            {
                return AudioEngineRuntime.LoadCueFile(contentRoot, cueKey, cueGuid, AssetIdentityIndex.Build(contentRoot));
            }
        }
        return AudioEngineRuntime.LoadCueFile(contentRoot, cueKey, cueGuid, identityIndex);
    }

    public void SetEntityOcclusion(string entityId, float occlusion)
    {
        if (string.IsNullOrWhiteSpace(entityId)) return;
        externalOcclusion[entityId] = Math.Clamp(occlusion, 0f, 1f);
    }

    public uint PlayCueAt(string cueRelativePath, Vector3 position, float volumeScale = 1f, float pitchScale = 1f)
    {
        if (disposed || string.IsNullOrWhiteSpace(productRoot))
            return 0;
        var cue = LoadCue(cueRelativePath);
        return runtime.PlayCue(cueRelativePath, cue, contentRoot, productRoot, position, volumeScale, pitchScale, index: identityIndex);
    }

    private void StartInitialSources()
    {
        if (registry == null || registry.Find(AudioSourceComponent.ComponentId) == null) return;
        if (string.IsNullOrWhiteSpace(productRoot)) return;

        foreach (var entity in scene.Entities)
        {
            if (entity == null || !entity.TryGetComponent<AudioSourceComponent>(out var src, registry)) continue;
            if (!src.PlayOnStart) continue;
            try
            {
                var pos = ToVec3(entity.Transform.Position);
                uint vh = 0;
                if (!src.Cue.IsEmpty)
                {
                    var cue = LoadCue(src.Cue.Key, src.Cue.Guid);
                    vh = runtime.PlayCue(
                        src.Cue.Key ?? src.Cue.Guid,
                        cue,
                        contentRoot,
                        productRoot,
                        pos,
                        volumeScale: src.Volume,
                        pitchScale: src.Pitch,
                        loopOverride: src.Loop || cue.Loop,
                        spatialOverride: src.Spatial,
                        index: identityIndex);
                }
                else if (!string.IsNullOrWhiteSpace(src.FallbackClipPath))
                {
                    uint clipId = runtime.LoadOrImportClip(contentRoot, productRoot, src.FallbackClipPath, identityIndex);
                    var opts = new AudioPlayOptions(
                        Bus: src.Bus,
                        Gain: src.Volume,
                        Pitch: src.Pitch,
                        Loop: src.Loop,
                        Spatial: src.Spatial,
                        Position: pos,
                        MinDistance: src.MinDistance,
                        MaxDistance: src.MaxDistance,
                        Occlusion: src.Occlusion);
                    vh = runtime.PlayClip(clipId, in opts);
                }
                if (vh != 0) entityVoices[entity.Id] = vh;
            }
            catch (Exception ex)
            {
                startupErrors.Add($"Entity '{entity.Name ?? entity.Id}': {ex.Message}");
            }
        }
    }

    public void Update(double deltaSeconds, bool paused = false, Vector3? listenerOverridePos = null, Vector3? listenerOverrideForward = null)
    {
        if (disposed) return;
        if (paused != lastPaused)
        {
            runtime.SetPaused(paused);
            lastPaused = paused;
        }
        if (paused) return;

        runtime.AdvanceClock(deltaSeconds);

        // 1. Update Listener
        bool listenerUpdated = false;
        if (listenerOverridePos.HasValue)
        {
            Vector3 fwd = listenerOverrideForward.HasValue && listenerOverrideForward.Value.LengthSquared() > 1e-6f
                ? Vector3.Normalize(listenerOverrideForward.Value)
                : -Vector3.UnitZ;
            runtime.SetListener(listenerOverridePos.Value, fwd, Vector3.UnitY);
            listenerUpdated = true;
        }
        if (!listenerUpdated && registry != null && registry.Find(AudioListenerComponent.ComponentId) != null)
        {
            foreach (var entity in scene.Entities)
            {
                if (entity == null || !entity.TryGetComponent<AudioListenerComponent>(out var lis, registry) || !lis.Active)
                    continue;
                var pos = ToVec3(entity.Transform.Position);
                var rot = entity.Transform.Rotation;
                var (fwd, up) = ForwardUpFromEulerXYZ(rot.x, rot.y, rot.z);
                runtime.SetListener(pos, fwd, up);
                float masterGain = Math.Clamp(lis.MasterGain, 0f, 2f);
                if (!lastAppliedMasterGain.HasValue || MathF.Abs(lastAppliedMasterGain.Value - masterGain) > 1e-4f)
                {
                    runtime.SetBusGain(AudioBus.Master, masterGain);
                    lastAppliedMasterGain = masterGain;
                }
                break;
            }
        }

        // 2. Sync active entity-bound audio.source positions & occlusion
        if (entityVoices.Count > 0 && registry != null && registry.Find(AudioSourceComponent.ComponentId) != null)
        {
            foreach (var entity in scene.Entities)
            {
                if (entity == null || !entityVoices.TryGetValue(entity.Id, out uint vh)) continue;
                float occ = externalOcclusion.TryGetValue(entity.Id, out float extOcc) ? extOcc : 0f;
                if (entity.TryGetComponent<AudioSourceComponent>(out var src, registry))
                    occ = Math.Max(occ, src.Occlusion);
                runtime.SetVoiceTransform(vh, ToVec3(entity.Transform.Position), occ);
            }
        }
    }

    private static Vector3 ToVec3(Scripting.Generated.Bindings.GraphicsBackend.float3 v) => new(v.x, v.y, v.z);

    private static (Vector3 Forward, Vector3 Up) ForwardUpFromEulerXYZ(float rx, float ry, float rz)
    {
        var q = Quaternion.CreateFromYawPitchRoll(ry, rx, rz);
        Vector3 fwd = Vector3.Transform(-Vector3.UnitZ, q);
        Vector3 up = Vector3.Transform(Vector3.UnitY, q);
        return (Vector3.Normalize(fwd), Vector3.Normalize(up));
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        hotReloadSub?.Dispose();
        foreach (uint vh in entityVoices.Values)
            runtime.StopVoice(vh);
        entityVoices.Clear();
        runtime.StopAll();
        runtime.SetPaused(false);
        if (ownsRuntime)
            runtime.Dispose();
    }
}
