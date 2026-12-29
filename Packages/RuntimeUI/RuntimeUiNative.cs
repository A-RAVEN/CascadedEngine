using System;
using System.Runtime.InteropServices;
using System.Text;

namespace Cascaded.RuntimeUI;

public enum RuntimeUiKey : int
{
    Unknown = 0,
    Escape = 1,
    Return = 2,
    Tab = 3,
    Backspace = 4,
    Delete = 5,
    Left = 6,
    Right = 7,
    Up = 8,
    Down = 9,
    Home = 10,
    End = 11,
    Space = 12
}

public enum RuntimeUiEventKind : int
{
    Action = 1,
    VarChanged = 2
}

public enum RuntimeUiVarType : int
{
    Float = 1,
    Int = 2,
    Bool = 3,
    String = 4
}

[StructLayout(LayoutKind.Sequential)]
public struct RuntimeUiStats
{
    public uint LiveGeometries;
    public uint LiveTextures;
    public uint LastDrawCount;
    public uint LastGeomUploadCount;
    public uint LastTexUploadCount;
    public uint LoadedDocuments;
    public uint DiagnosticCount;
    public int PointerOverInteractive;
}

[StructLayout(LayoutKind.Sequential)]
internal struct NativeUiVertex
{
    public float X, Y;
    public float R, G, B, A;
    public float U, V;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeUiDrawCmd
{
    public uint GeometryId;
    public uint TextureId;
    public float TranslateX;
    public float TranslateY;
    public int HasTransform;
    public fixed float Transform[16];
    public int ScissorEnabled;
    public int ScissorX;
    public int ScissorY;
    public int ScissorW;
    public int ScissorH;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeUiGeomUpload
{
    public uint GeometryId;
    public uint VertexCount;
    public uint IndexCount;
    public NativeUiVertex* Vertices;
    public uint* Indices;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeUiTexUpload
{
    public uint TextureId;
    public uint Width;
    public uint Height;
    public byte* Rgba8Premul;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeUiFrameData
{
    public NativeUiDrawCmd* DrawCmds;
    public uint DrawCmdCount;
    public NativeUiGeomUpload* GeomUploads;
    public uint GeomUploadCount;
    public uint* GeomReleases;
    public uint GeomReleaseCount;
    public NativeUiTexUpload* TexUploads;
    public uint TexUploadCount;
    public uint* TexReleases;
    public uint TexReleaseCount;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeUiEvent
{
    public int Kind;
    public int VarType;
    public float FloatValue;
    public int IntValue;
    public int BoolValue;
    public fixed byte ModelName[64];
    public fixed byte Name[64];
    public fixed byte StrValue[256];
}

internal static unsafe class RuntimeUiNative
{
    private const string Lib = "CascadedRuntimeUiNative";

    internal static string ReadUtf8Z(ReadOnlySpan<byte> buf)
    {
        int len = buf.IndexOf((byte)0);
        if (len < 0) len = buf.Length;
        return len == 0 ? string.Empty : Encoding.UTF8.GetString(buf.Slice(0, len));
    }

    internal static string ReadFixedUtf8Z(byte* ptr, int capacity)
    {
        if (ptr == null || capacity <= 0) return string.Empty;
        return ReadUtf8Z(new ReadOnlySpan<byte>(ptr, capacity));
    }

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Ansi)]
    internal static extern nint ca_ui_context_create(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string name,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string contentRoot,
        int width,
        int height,
        float dpRatio,
        byte* errBuf,
        int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_ui_context_destroy(nint ctx);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_ui_set_viewport(nint ctx, int width, int height, float dpRatio);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_load_font_face(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string path,
        int fallbackFace,
        int allowExternalPath,
        byte* errBuf,
        int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern uint ca_ui_load_document(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string relPath,
        int showImmediately,
        byte* errBuf,
        int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern uint ca_ui_load_document_memory(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string rml,
        int showImmediately,
        byte* errBuf,
        int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_reload_document(nint ctx, uint docId, byte* errBuf, int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_ui_set_document_visible(nint ctx, uint docId, int visible);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_ui_unload_document(nint ctx, uint docId);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_begin(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        byte* errBuf,
        int errCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_bind_float(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        float initialValue);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_bind_int(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        int initialValue);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_bind_bool(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        int initialValue);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_bind_string(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string initialValue);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_bind_event(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string eventName);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_seal(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_set_float(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        float value);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_set_int(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        int value);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_set_bool(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        int value);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_set_string(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string value);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_get_float(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        out float outValue);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_get_int(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        out int outValue);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_get_bool(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        out int outValue);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_model_get_string(
        nint ctx,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string modelName,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string varName,
        byte* outBuf,
        int outCap);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_mouse_move(nint ctx, int x, int y, int modifiers);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_mouse_leave(nint ctx);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_mouse_button(nint ctx, int buttonIndex, int down, int modifiers);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_mouse_wheel(nint ctx, float wheelDeltaY, int modifiers);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_key(nint ctx, int key, int down, int modifiers);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_text_input(nint ctx, uint unicodeCodepoint);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_ui_update(nint ctx, double deltaSeconds);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_render(nint ctx, out NativeUiFrameData outFrame);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern uint ca_ui_poll_events(nint ctx, NativeUiEvent* outEvents, uint maxEvents);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ca_ui_is_pointer_over_interactive(nint ctx);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ca_ui_get_stats(nint ctx, out RuntimeUiStats outStats);

    [DllImport(Lib, CallingConvention = CallingConvention.Cdecl)]
    internal static extern uint ca_ui_pop_diagnostic(nint ctx, byte* outBuf, int outCap);
}
