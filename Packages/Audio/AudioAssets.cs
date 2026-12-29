using System;
using Scripting.Managed.Assets;

namespace Cascaded.Audio;

/// <summary>
/// 音频事件资产（.cue）：封装变体随机（防机枪效应）、音高/音量抖动、冷却时间、
/// 最大并发实例数、目标总线与 3D 空间化参数。自动由 AssetGenerator 继承 ResourceBase。
/// </summary>
[AssetType("audio.sound-cue", Version = 1, Extension = ".cue")]
[CreateAssetMenu("Audio/Sound Cue", Icon = "audio")]
public sealed partial class SoundCueAsset
{
    public string[] Clips = Array.Empty<string>();
    public AudioBus Bus = AudioBus.Sfx;
    [Range(0.0, 4.0)] public float Volume = 1.0f;
    [Range(0.0, 1.0)] public float VolumeJitter = 0.0f;
    [Range(0.1, 4.0)] public float Pitch = 1.0f;
    [Range(0.0, 1.0)] public float PitchJitter = 0.0f;
    public bool Loop = false;
    public bool Spatial = true;
    public bool AllowVirtualize = true;
    [Range(0.05, 500.0)] public float MinDistance = 1.5f;
    [Range(0.1, 2000.0)] public float MaxDistance = 35.0f;
    public AudioAttenuation Attenuation = AudioAttenuation.Inverse;
    public int Priority = 10;
    [Range(0.0, 60.0)] public float CooldownSeconds = 0.0f;
    [Range(1, 64)] public int MaxInstances = 8;
    [Range(0.0, 1.0)] public float ReverbSend = 0.0f;

    public SoundCueAsset() { }
}

/// <summary>混音台总线快照资产（.mix）：用于暂停菜单、水下/室内滤波与全局音量配置。</summary>
[AssetType("audio.mixer-snapshot", Version = 1, Extension = ".mix")]
[CreateAssetMenu("Audio/Mixer Snapshot", Icon = "audio")]
public sealed partial class AudioMixerSnapshotAsset
{
    [Range(0.0, 2.0)] public float MasterGain = 1.0f;
    [Range(0.0, 2.0)] public float BgmGain = 1.0f;
    [Range(0.0, 2.0)] public float SfxGain = 1.0f;
    [Range(0.0, 2.0)] public float UiGain = 1.0f;
    [Range(0.0, 2.0)] public float VoiceGain = 1.0f;
    [Range(100.0, 20000.0)] public float MasterLowPassHz = 20000.0f;
    public bool DuckingEnabled = true;

    public AudioMixerSnapshotAsset() { }
}
