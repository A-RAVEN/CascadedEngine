using System;
using System.Runtime.InteropServices;

namespace Cascaded.Audio;

public enum AudioDeviceMode
{
    Real = 0,
    Null = 1,
    Offline = 2
}

public enum AudioBus
{
    Master = 0,
    Bgm = 1,
    Sfx = 2,
    Ui = 3,
    Voice = 4,
    ReverbReturn = 5
}

public enum AudioFilterType
{
    None = 0,
    LowPass = 1,
    HighPass = 2
}

public enum AudioAttenuation
{
    Inverse = 0,
    Logarithmic = 1,
    Linear = 2
}

public enum AudioLoadMode
{
    Auto = -1,
    Preload = 0,
    Stream = 1
}

public enum AudioEncoding : byte
{
    PcmFloat32 = 1,
    PcmInt16 = 2,
    Wav = 3,
    Ogg = 4,
    Mp3 = 5,
    Flac = 6
}

[StructLayout(LayoutKind.Sequential)]
internal struct NativeAudioConfig
{
    public uint SampleRate;
    public uint MaxVoices;
    public uint MaxVirtualVoices;
    public int DeviceMode;
    public float RampMs;
}

[StructLayout(LayoutKind.Sequential)]
internal struct NativePlayParams
{
    public uint ClipId;
    public int Bus;
    public float Gain;
    public float Pitch;
    public int Priority;
    public int Loop;
    public int Spatial;
    public int AllowVirtualize;
    public float PosX;
    public float PosY;
    public float PosZ;
    public float MinDistance;
    public float MaxDistance;
    public int Attenuation;
    public float Occlusion;
    public float ReverbSend;
}

[StructLayout(LayoutKind.Sequential)]
internal struct NativeListener
{
    public float PosX, PosY, PosZ;
    public float FwdX, FwdY, FwdZ;
    public float UpX, UpY, UpZ;
}

[StructLayout(LayoutKind.Sequential)]
public struct CaauHeader
{
    public uint FormatVersion;
    public uint SampleRate;
    public ushort Channels;
    public byte LoadMode;
    public byte Encoding;
    public ulong TotalFrames;
    public ulong LoopStartFrame;
    public ulong LoopEndFrame;
    public uint PayloadOffset;
    public ulong PayloadBytes;
    public ulong SourceHash64;
}

[StructLayout(LayoutKind.Sequential)]
public struct AudioEngineStats
{
    public uint ActiveVoices;
    public uint VirtualVoices;
    public ulong DroppedCommands;
    public ulong StreamUnderruns;
    public ulong RenderedFrames;
    public int ActualDeviceMode;
    public float VoiceBusRms;
    public float BgmDuckGain;
}

internal static unsafe class AudioNative
{
    private const string Lib = "CascadedAudioNative";

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern nint ca_audio_engine_create(in NativeAudioConfig config);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_engine_destroy(nint engine);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_audio_import_to_caau(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string srcPath,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string dstPath,
        int loadMode,
        int forceMono,
        uint targetSampleRate,
        ulong loopStartFrame,
        ulong loopEndFrame,
        byte* errBuf,
        int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_audio_read_caau_header(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string caauPath,
        out CaauHeader outHeader,
        byte* errBuf,
        int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_audio_load_clip_caau(
        nint engine,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string caauPath,
        out uint outClipId,
        byte* errBuf,
        int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_audio_load_clip_pcm(
        nint engine,
        float* interleavedPcm,
        ulong frameCount,
        uint sampleRate,
        ushort channels,
        ulong loopStartFrame,
        ulong loopEndFrame,
        out uint outClipId);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_unload_clip(nint engine, uint clipId);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern uint ca_audio_play(nint engine, in NativePlayParams playParams);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_stop_voice(nint engine, uint voiceHandle);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_stop_all(nint engine);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_set_paused(nint engine, int paused);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_set_voice_transform(
        nint engine, uint voiceHandle, float posX, float posY, float posZ, float occlusion);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_set_voice_gain_pitch(
        nint engine, uint voiceHandle, float gain, float pitch);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_set_listener(nint engine, in NativeListener listener);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_set_bus_params(
        nint engine, int bus, float gain, int mute, int solo, int filterType, float filterCutoffHz, float reverbSend);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_set_ducking(
        nint engine, int enabled, float threshold, float duckGain, float attackMs, float releaseMs);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_pump_streams(nint engine);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_audio_render_offline(nint engine, float* outInterleavedStereo, uint frameCount);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_audio_get_stats(nint engine, out AudioEngineStats outStats);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_audio_get_voice_cursor(
        nint engine, uint voiceHandle, out double outCursorFrames, out int outIsVirtual);

    internal static string ReadErrorString(ReadOnlySpan<byte> buf)
    {
        int len = buf.IndexOf((byte)0);
        if (len < 0) len = buf.Length;
        return System.Text.Encoding.UTF8.GetString(buf[..len]);
    }
}
