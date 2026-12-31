using System;
using System.Collections.Generic;
using System.IO;
using System.Numerics;
using System.Text.Json;
using Scripting.Managed.Assets;

namespace Cascaded.Audio;

public readonly record struct AudioPlayOptions(
    AudioBus Bus = AudioBus.Sfx,
    float Gain = 1.0f,
    float Pitch = 1.0f,
    int Priority = 10,
    bool Loop = false,
    bool Spatial = false,
    bool AllowVirtualize = true,
    Vector3 Position = default,
    float MinDistance = 1.5f,
    float MaxDistance = 35.0f,
    AudioAttenuation Attenuation = AudioAttenuation.Inverse,
    float Occlusion = 0.0f,
    float ReverbSend = 0.0f);

/// <summary>
/// 托管音效引擎运行时：封装 CascadedAudioNative 安全句柄、无声卡/无头静默回退、
/// SoundCue 冷却/变体随机/并发上限策略，以及离线确定性渲染接口。
/// </summary>
public sealed class AudioEngineRuntime : IDisposable
{
    private readonly record struct TrackedVoice(uint Handle, ulong QueuedAtRenderedFrames);

    private sealed class CueTracking
    {
        public double LastPlayTime = double.NegativeInfinity;
        public int LastClipIndex = -1;
        public int InFlightReservations;
        public readonly List<TrackedVoice> RecentVoices = new();
    }

    private struct BusParamsState
    {
        public float Gain;
        public bool Mute;
        public bool Solo;
        public AudioFilterType FilterType;
        public float FilterCutoffHz;
        public float ReverbSend;
    }

    private readonly object gate = new();
    private readonly Dictionary<string, uint> loadedClips = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, CueTracking> cueTrackers = new(StringComparer.OrdinalIgnoreCase);
    private readonly BusParamsState[] busStates = new BusParamsState[6];
    private readonly Random rng;
    private nint handle;
    private double clockSeconds;
    private volatile bool disposed;

    public uint SampleRate { get; }
    public AudioDeviceMode ActualDeviceMode { get; }
    public bool IsDisposed => disposed;

    public static bool ShouldUseSilentMode()
    {
        static bool EnvOn(string name)
        {
            string v = Environment.GetEnvironmentVariable(name);
            return !string.IsNullOrEmpty(v) && v != "0" && !v.Equals("false", StringComparison.OrdinalIgnoreCase);
        }
        return EnvOn("CASCADED_AUDIO_NULL")
            || EnvOn("CASCADED_EDITOR_AGENT")
            || EnvOn("CASCADED_EDITOR_HEADLESS");
    }

    public AudioEngineRuntime(
        AudioDeviceMode requestedMode = AudioDeviceMode.Real,
        uint sampleRate = 48000,
        uint maxVoices = 64,
        uint maxVirtualVoices = 64,
        float rampMs = 8.0f,
        int? randomSeed = null)
    {
        AudioDeviceMode effectiveMode = requestedMode == AudioDeviceMode.Real && ShouldUseSilentMode()
            ? AudioDeviceMode.Null
            : requestedMode;

        var cfg = new NativeAudioConfig
        {
            SampleRate = sampleRate,
            MaxVoices = maxVoices,
            MaxVirtualVoices = maxVirtualVoices,
            DeviceMode = (int)effectiveMode,
            RampMs = rampMs
        };
        handle = AudioNative.ca_audio_engine_create(in cfg);
        if (handle == 0)
            throw new InvalidOperationException("Failed to initialize CascadedAudioNative engine.");

        SampleRate = sampleRate;
        for (int b = 0; b < busStates.Length; ++b)
            busStates[b] = new BusParamsState { Gain = 1.0f, FilterType = AudioFilterType.None, FilterCutoffHz = 20000.0f };
        AudioNative.ca_audio_get_stats(handle, out var st);
        ActualDeviceMode = (AudioDeviceMode)st.ActualDeviceMode;
        rng = randomSeed.HasValue ? new Random(randomSeed.Value) : new Random();
    }

    private void CheckOpen() => ObjectDisposedException.ThrowIf(disposed || handle == 0, this);

    public void AdvanceClock(double deltaSeconds)
    {
        if (deltaSeconds > 0 && double.IsFinite(deltaSeconds))
        {
            lock (gate) clockSeconds += deltaSeconds;
        }
    }

    public unsafe uint LoadClipFromCaau(string caauFullPath)
    {
        if (string.IsNullOrWhiteSpace(caauFullPath))
            throw new ArgumentException("CAAU path cannot be empty.", nameof(caauFullPath));
        string canonical = Path.GetFullPath(caauFullPath);
        lock (gate)
        {
            CheckOpen();
            if (loadedClips.TryGetValue(canonical, out uint cached)) return cached;
            Span<byte> err = stackalloc byte[512];
            int rc;
            uint clipId;
            fixed (byte* errPtr = err)
            {
                rc = AudioNative.ca_audio_load_clip_caau(handle, canonical, out clipId, errPtr, err.Length);
            }
            if (rc != 0 || clipId == 0)
                throw new InvalidDataException($"加载 CAAU 音频失败：{canonical}（{AudioNative.ReadErrorString(err)}）");
            loadedClips[canonical] = clipId;
            return clipId;
        }
    }

    public uint LoadOrImportClip(string contentRoot, string productRoot, string sourceKeyOrGuid, AssetIdentityIndex index = null)
    {
        if (string.IsNullOrWhiteSpace(sourceKeyOrGuid))
            throw new ArgumentException("Audio source key cannot be empty.", nameof(sourceKeyOrGuid));

        index ??= BuildProjectAwareIndex(contentRoot, productRoot);
        string resolveRoot = !string.IsNullOrWhiteSpace(productRoot) && Directory.Exists(productRoot)
            ? productRoot
            : contentRoot;
        string resolvedRel = ResolveAssetPath(resolveRoot, sourceKeyOrGuid, null, index);
        if (!string.IsNullOrWhiteSpace(productRoot) &&
            resolvedRel.EndsWith(".aud", StringComparison.OrdinalIgnoreCase))
        {
            string directAud = AudioSourceImporter.SafeContentPath(productRoot, resolvedRel);
            if (File.Exists(directAud))
                return LoadClipFromCaau(directAud);
        }
        string mirrorAud = AudioSourceImporter.EnsureImported(contentRoot, productRoot, resolvedRel);
        string audFull = AudioSourceImporter.SafeContentPath(productRoot, mirrorAud);
        return LoadClipFromCaau(audFull);
    }

    internal static AssetIdentityIndex BuildProjectAwareIndex(string contentRoot, string productRoot)
    {
        foreach (string candidate in new[] { productRoot, contentRoot })
        {
            if (string.IsNullOrWhiteSpace(candidate) || !Directory.Exists(candidate)) continue;
            string full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(candidate));
            string leaf = Path.GetFileName(full);
            if (string.Equals(leaf, AssetArtifactManifest.AssetRootName, StringComparison.OrdinalIgnoreCase) ||
                string.Equals(leaf, AssetArtifactManifest.ContentRootName, StringComparison.OrdinalIgnoreCase))
            {
                string parent = Path.GetDirectoryName(full);
                if (!string.IsNullOrWhiteSpace(parent) && AssetArtifactManifest.Exists(parent))
                    return AssetIdentityIndex.BuildForProject(parent);
            }
            if (AssetArtifactManifest.Exists(full))
                return AssetIdentityIndex.BuildForProject(full);
        }
        if (!string.IsNullOrWhiteSpace(productRoot) && Directory.Exists(productRoot))
            return AssetIdentityIndex.Build(productRoot);
        if (!string.IsNullOrWhiteSpace(contentRoot) && Directory.Exists(contentRoot))
            return AssetIdentityIndex.Build(contentRoot);
        return null;
    }

    public unsafe uint LoadClipPcm(ReadOnlySpan<float> interleavedPcm, uint sampleRate, ushort channels, ulong loopStart = 0, ulong loopEnd = 0)
    {
        if (interleavedPcm.IsEmpty || (channels != 1 && channels != 2))
            throw new ArgumentException("Invalid PCM buffer or channel count.");
        ulong frames = (ulong)(interleavedPcm.Length / channels);
        lock (gate)
        {
            CheckOpen();
            fixed (float* ptr = interleavedPcm)
            {
                int rc = AudioNative.ca_audio_load_clip_pcm(handle, ptr, frames, sampleRate, channels, loopStart, loopEnd, out uint clipId);
                if (rc != 0 || clipId == 0)
                    throw new InvalidOperationException($"Failed loading PCM clip (rc={rc}).");
                return clipId;
            }
        }
    }

    public bool InvalidateClipByPath(string caauFullPath)
    {
        if (string.IsNullOrWhiteSpace(caauFullPath)) return false;
        string canonical;
        try { canonical = Path.GetFullPath(caauFullPath); }
        catch (Exception) { return false; }
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            if (!loadedClips.TryGetValue(canonical, out uint clipId)) return false;
            loadedClips.Remove(canonical);
            if (clipId != 0)
                AudioNative.ca_audio_unload_clip(handle, clipId);
            return true;
        }
    }

    public int InvalidateClipsUnder(string productRoot, IEnumerable<string> relativePaths)
    {
        if (string.IsNullOrWhiteSpace(productRoot) || relativePaths == null) return 0;
        int invalidated = 0;
        foreach (string rel in relativePaths)
        {
            if (string.IsNullOrWhiteSpace(rel) || !rel.EndsWith(".aud", StringComparison.OrdinalIgnoreCase))
                continue;
            try
            {
                string full = AudioSourceImporter.SafeContentPath(productRoot, rel);
                if (InvalidateClipByPath(full)) ++invalidated;
            }
            catch (ArgumentException) { }
        }
        return invalidated;
    }

    public void UnloadClip(uint clipId)
    {
        if (clipId == 0) return;
        lock (gate)
        {
            if (disposed || handle == 0) return;
            AudioNative.ca_audio_unload_clip(handle, clipId);
            string keyToRemove = null;
            foreach (var kv in loadedClips)
            {
                if (kv.Value == clipId)
                {
                    keyToRemove = kv.Key;
                    break;
                }
            }
            if (keyToRemove != null) loadedClips.Remove(keyToRemove);
        }
    }

    public uint PlayClip(uint clipId, in AudioPlayOptions options)
    {
        lock (gate)
        {
            CheckOpen();
            var p = new NativePlayParams
            {
                ClipId = clipId,
                Bus = (int)options.Bus,
                Gain = options.Gain,
                Pitch = options.Pitch,
                Priority = options.Priority,
                Loop = options.Loop ? 1 : 0,
                Spatial = options.Spatial ? 1 : 0,
                AllowVirtualize = options.AllowVirtualize ? 1 : 0,
                PosX = options.Position.X,
                PosY = options.Position.Y,
                PosZ = options.Position.Z,
                MinDistance = options.MinDistance,
                MaxDistance = options.MaxDistance,
                Attenuation = (int)options.Attenuation,
                Occlusion = options.Occlusion,
                ReverbSend = options.ReverbSend
            };
            return AudioNative.ca_audio_play(handle, in p);
        }
    }

    /// <summary>
    /// 按 SoundCueAsset 规则触发播放：执行冷却拦截、最大并发实例数拦截、变体随机（避免连续重复）与音高/音量抖动。
    /// 被冷却或并发上限拦截时返回 0。
    /// </summary>
    public uint PlayCue(
        string cueKey,
        SoundCueAsset cue,
        string contentRoot,
        string productRoot,
        Vector3 position = default,
        float volumeScale = 1.0f,
        float pitchScale = 1.0f,
        bool? loopOverride = null,
        bool? spatialOverride = null,
        AssetIdentityIndex index = null)
    {
        ArgumentNullException.ThrowIfNull(cue);
        if (cue.Clips == null || cue.Clips.Length == 0) return 0;

        string trackKey = string.IsNullOrWhiteSpace(cueKey) ? cue.Clips[0] : cueKey;
        CueTracking tracker;
        int pick;
        string chosenClipRel;
        float finalGain;
        float finalPitch;

        lock (gate)
        {
            CheckOpen();
            if (!cueTrackers.TryGetValue(trackKey, out tracker))
                cueTrackers[trackKey] = tracker = new CueTracking();

            // Cooldown check
            if (cue.CooldownSeconds > 0f && (clockSeconds - tracker.LastPlayTime) < cue.CooldownSeconds)
                return 0;

            // Prune finished voices ONLY after at least one RT render block has elapsed since they were queued,
            // so voices still sitting in the SPSC queue on the same frame still count toward MaxInstances!
            AudioNative.ca_audio_get_stats(handle, out var stats);
            ulong renderedFrames = stats.RenderedFrames;
            for (int i = tracker.RecentVoices.Count - 1; i >= 0; --i)
            {
                var tv = tracker.RecentVoices[i];
                if (AudioNative.ca_audio_get_voice_cursor(handle, tv.Handle, out _, out _) != 0)
                    continue;
                if (renderedFrames > tv.QueuedAtRenderedFrames)
                    tracker.RecentVoices.RemoveAt(i);
            }
            if (cue.MaxInstances > 0 && (tracker.RecentVoices.Count + tracker.InFlightReservations) >= cue.MaxInstances)
                return 0;

            // Pick variant avoiding immediate repeat when >= 2 clips exist
            if (cue.Clips.Length == 1) pick = 0;
            else
            {
                pick = rng.Next(cue.Clips.Length);
                if (pick == tracker.LastClipIndex) pick = (pick + 1) % cue.Clips.Length;
            }
            chosenClipRel = cue.Clips[pick];

            float volRand = cue.VolumeJitter > 0f ? (float)(rng.NextDouble() * 2.0 - 1.0) * cue.VolumeJitter : 0f;
            float pitchRand = cue.PitchJitter > 0f ? (float)(rng.NextDouble() * 2.0 - 1.0) * cue.PitchJitter : 0f;
            finalGain = Math.Max(0f, (cue.Volume + volRand) * volumeScale);
            finalPitch = Math.Clamp((cue.Pitch + pitchRand) * pitchScale, 0.1f, 4.0f);
            tracker.InFlightReservations++;
        }

        uint vh = 0;
        try
        {
            uint clipId = LoadOrImportClip(contentRoot, productRoot, chosenClipRel, index);
            var opts = new AudioPlayOptions(
                Bus: cue.Bus,
                Gain: finalGain,
                Pitch: finalPitch,
                Priority: cue.Priority,
                Loop: loopOverride ?? cue.Loop,
                Spatial: spatialOverride ?? cue.Spatial,
                AllowVirtualize: cue.AllowVirtualize,
                Position: position,
                MinDistance: cue.MinDistance,
                MaxDistance: cue.MaxDistance,
                Attenuation: cue.Attenuation,
                Occlusion: 0f,
                ReverbSend: cue.ReverbSend);

            lock (gate)
            {
                CheckOpen();
                var p = new NativePlayParams
                {
                    ClipId = clipId,
                    Bus = (int)opts.Bus,
                    Gain = opts.Gain,
                    Pitch = opts.Pitch,
                    Priority = opts.Priority,
                    Loop = opts.Loop ? 1 : 0,
                    Spatial = opts.Spatial ? 1 : 0,
                    AllowVirtualize = opts.AllowVirtualize ? 1 : 0,
                    PosX = opts.Position.X,
                    PosY = opts.Position.Y,
                    PosZ = opts.Position.Z,
                    MinDistance = opts.MinDistance,
                    MaxDistance = opts.MaxDistance,
                    Attenuation = (int)opts.Attenuation,
                    Occlusion = opts.Occlusion,
                    ReverbSend = opts.ReverbSend
                };
                vh = AudioNative.ca_audio_play(handle, in p);
                if (vh != 0)
                {
                    AudioNative.ca_audio_get_stats(handle, out var afterStats);
                    tracker.RecentVoices.Add(new TrackedVoice(vh, afterStats.RenderedFrames));
                    tracker.LastPlayTime = clockSeconds;
                    tracker.LastClipIndex = pick;
                }
            }
            return vh;
        }
        finally
        {
            lock (gate)
            {
                if (tracker.InFlightReservations > 0)
                    tracker.InFlightReservations--;
            }
        }
    }

    public static SoundCueAsset LoadCueFile(string contentRoot, string cuePath, string cueGuid = null, AssetIdentityIndex index = null)
    {
        string resolved = ResolveAssetPath(contentRoot, cuePath, cueGuid, index);
        string full = AudioSourceImporter.SafeContentPath(contentRoot, resolved);
        if (!File.Exists(full))
            throw new FileNotFoundException($"找不到 SoundCue 资产：{resolved}", full);
        byte[] bytes = File.ReadAllBytes(full);
        return (SoundCueAsset)GeneratedAssetCodec.Decode(bytes, full);
    }

    internal static string ResolveAssetPath(string contentRoot, string path, string guid, AssetIdentityIndex index)
    {
        // Support inline dual-write JSON string ("{\"guid\":\"...\",\"path\":\"...\"}") before GUID lookup.
        if (string.IsNullOrWhiteSpace(guid) && !string.IsNullOrWhiteSpace(path) && path.TrimStart().StartsWith('{'))
        {
            using var doc = JsonDocument.Parse(path);
            string g = doc.RootElement.TryGetProperty("guid", out var ge) && ge.ValueKind == JsonValueKind.String ? ge.GetString() : null;
            string p = doc.RootElement.TryGetProperty("path", out var pe) && pe.ValueKind == JsonValueKind.String ? pe.GetString() : null;
            return ResolveAssetPath(contentRoot, p, g, index);
        }
        // Also support bare GUID passed in path position.
        if (string.IsNullOrWhiteSpace(guid) && !string.IsNullOrWhiteSpace(path) && AssetMeta.TryNormalizeGuid(path, out string bareGuid))
        {
            guid = bareGuid;
            path = null;
        }
        if (!string.IsNullOrWhiteSpace(guid) || (index != null && !string.IsNullOrWhiteSpace(path)))
        {
            index ??= BuildProjectAwareIndex(contentRoot, contentRoot);
            if (index != null)
            {
                var res = !string.IsNullOrEmpty(index.AssetRoot)
                    ? index.ResolveRuntimeAsset(guid, path)
                    : index.Resolve(guid, path);
                if (res.Kind == AssetReferenceResolutionKind.Missing && !string.IsNullOrEmpty(index.SourceRoot))
                    res = index.Resolve(guid, path);
                if (res.Kind == AssetReferenceResolutionKind.Conflict)
                    throw new InvalidOperationException(res.Diagnostic);
                if ((res.Kind == AssetReferenceResolutionKind.ResolvedByGuid || res.Kind == AssetReferenceResolutionKind.ResolvedByPathFallback) &&
                    !string.IsNullOrWhiteSpace(res.ResolvedPath))
                    return res.ResolvedPath;
            }
        }
        return path;
    }

    public void StopVoice(uint voiceHandle)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return;
            AudioNative.ca_audio_stop_voice(handle, voiceHandle);
            foreach (var t in cueTrackers.Values)
            {
                for (int i = t.RecentVoices.Count - 1; i >= 0; --i)
                {
                    if (t.RecentVoices[i].Handle == voiceHandle)
                        t.RecentVoices.RemoveAt(i);
                }
            }
        }
    }

    public void StopAll()
    {
        lock (gate)
        {
            if (disposed || handle == 0) return;
            AudioNative.ca_audio_stop_all(handle);
            foreach (var t in cueTrackers.Values) t.RecentVoices.Clear();
        }
    }

    public void SetPaused(bool paused)
    {
        lock (gate) { if (!disposed && handle != 0) AudioNative.ca_audio_set_paused(handle, paused ? 1 : 0); }
    }

    public void SetListener(Vector3 position, Vector3 forward, Vector3 up)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return;
            var l = new NativeListener
            {
                PosX = position.X, PosY = position.Y, PosZ = position.Z,
                FwdX = forward.X, FwdY = forward.Y, FwdZ = forward.Z,
                UpX = up.X, UpY = up.Y, UpZ = up.Z
            };
            AudioNative.ca_audio_set_listener(handle, in l);
        }
    }

    public void SetVoiceTransform(uint voiceHandle, Vector3 position, float occlusion = 0f)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return;
            AudioNative.ca_audio_set_voice_transform(handle, voiceHandle, position.X, position.Y, position.Z, occlusion);
        }
    }

    public void SetVoiceGainPitch(uint voiceHandle, float gain, float pitch)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return;
            AudioNative.ca_audio_set_voice_gain_pitch(handle, voiceHandle, gain, pitch);
        }
    }

    public void SetBusParams(
        AudioBus bus,
        float gain = 1.0f,
        bool mute = false,
        bool solo = false,
        AudioFilterType filterType = AudioFilterType.None,
        float filterCutoffHz = 20000.0f,
        float reverbSend = 0.0f)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return;
            int idx = (int)bus;
            if ((uint)idx < (uint)busStates.Length)
            {
                busStates[idx] = new BusParamsState
                {
                    Gain = gain,
                    Mute = mute,
                    Solo = solo,
                    FilterType = filterType,
                    FilterCutoffHz = filterCutoffHz,
                    ReverbSend = reverbSend
                };
            }
            AudioNative.ca_audio_set_bus_params(handle, idx, gain, mute ? 1 : 0, solo ? 1 : 0, (int)filterType, filterCutoffHz, reverbSend);
        }
    }

    public void SetBusGain(AudioBus bus, float gain)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return;
            int idx = (int)bus;
            if ((uint)idx < (uint)busStates.Length)
            {
                ref var s = ref busStates[idx];
                s.Gain = gain;
                AudioNative.ca_audio_set_bus_params(handle, idx, s.Gain, s.Mute ? 1 : 0, s.Solo ? 1 : 0, (int)s.FilterType, s.FilterCutoffHz, s.ReverbSend);
            }
            else
            {
                AudioNative.ca_audio_set_bus_params(handle, idx, gain, 0, 0, (int)AudioFilterType.None, 20000.0f, 0.0f);
            }
        }
    }

    public void SetDucking(bool enabled, float threshold = 0.05f, float duckGain = 0.35f, float attackMs = 20f, float releaseMs = 250f)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return;
            AudioNative.ca_audio_set_ducking(handle, enabled ? 1 : 0, threshold, duckGain, attackMs, releaseMs);
        }
    }

    public void ApplySnapshot(AudioMixerSnapshotAsset snapshot)
    {
        ArgumentNullException.ThrowIfNull(snapshot);
        var filter = snapshot.MasterLowPassHz < 19500f ? AudioFilterType.LowPass : AudioFilterType.None;
        SetBusParams(AudioBus.Master, snapshot.MasterGain, false, false, filter, snapshot.MasterLowPassHz, 0f);
        SetBusParams(AudioBus.Bgm, snapshot.BgmGain);
        SetBusParams(AudioBus.Sfx, snapshot.SfxGain);
        SetBusParams(AudioBus.Ui, snapshot.UiGain);
        SetBusParams(AudioBus.Voice, snapshot.VoiceGain);
        SetDucking(snapshot.DuckingEnabled);
    }

    public void PumpStreams()
    {
        lock (gate) { if (!disposed && handle != 0) AudioNative.ca_audio_pump_streams(handle); }
    }

    public unsafe void RenderOffline(Span<float> outInterleavedStereo)
    {
        if (outInterleavedStereo.Length < 2 || (outInterleavedStereo.Length & 1) != 0)
            throw new ArgumentException("Output buffer must hold an even number of stereo float samples.");
        uint frames = (uint)(outInterleavedStereo.Length / 2);
        lock (gate)
        {
            CheckOpen();
            fixed (float* ptr = outInterleavedStereo)
            {
                int rc = AudioNative.ca_audio_render_offline(handle, ptr, frames);
                if (rc != 0)
                    throw new InvalidOperationException($"RenderOffline failed (rc={rc}; only allowed in Offline/Null mode).");
            }
            clockSeconds += (double)frames / SampleRate;
        }
    }

    public AudioEngineStats GetStats()
    {
        lock (gate)
        {
            if (disposed || handle == 0) return default;
            AudioNative.ca_audio_get_stats(handle, out var st);
            return st;
        }
    }

    public bool TryGetVoiceCursor(uint voiceHandle, out double cursorFrames, out bool isVirtual)
    {
        cursorFrames = 0;
        isVirtual = false;
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            if (AudioNative.ca_audio_get_voice_cursor(handle, voiceHandle, out cursorFrames, out int virt) != 0)
            {
                isVirtual = virt != 0;
                return true;
            }
            return false;
        }
    }

    public void Dispose()
    {
        disposed = true;
        lock (gate)
        {
            if (handle == 0) return;
            AudioNative.ca_audio_engine_destroy(handle);
            handle = 0;
            loadedClips.Clear();
            cueTrackers.Clear();
        }
    }
}
