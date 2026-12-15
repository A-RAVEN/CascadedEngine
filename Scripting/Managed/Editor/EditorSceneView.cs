using System;
using Scripting.Generated.Bindings.Cawindow;

namespace Scripting.Managed.Editor;

internal sealed class EditorSceneView(ScriptRenderBackend backend, IWindow window) : IDisposable
{
    private readonly RenderViewport viewport = new(ViewportPurpose.Preview);
    private ScriptRenderTarget output;
    internal int ViewportWidth { get; private set; }
    internal int ViewportHeight { get; private set; }
    internal int ExecuteFrames { get; private set; }
    internal string LastError { get; private set; } = string.Empty;
    internal bool Ready => output != null;
    internal int WindowTargetWidth => (int)(output?.GetWidth() ?? 0);
    internal int WindowTargetHeight => (int)(output?.GetHeight() ?? 0);
    internal ulong PresentationGraphSelf => viewport.PresentationGraphSelf;
    internal ulong GraphSelf => viewport.LastGraphSelf;
    internal ulong CaptureSelf => viewport.Capture?.CaptureTextureSelf ?? 0;
    internal int PresentCount => Ready ? 1 : 0;
    internal uint PassCount => viewport.LastPassCount;

    internal bool Build(int width, int height)
    {
        viewport.ReleaseOutput();
        backend.WaitIdle();
        output?.Dispose();
        output = backend.GetWindowTarget(window);
        ViewportWidth = width;
        ViewportHeight = height;
        LastError = output == null ? backend.GetLastError() : string.Empty;
        return Ready;
    }

    internal bool Resize(int width, int height) =>
        Ready && width == ViewportWidth && height == ViewportHeight || Build(width, height);

    internal bool RenderFrame()
    {
        if (!Ready) return false;
        bool drawn = viewport.Draw(output, (uint)ViewportWidth, (uint)ViewportHeight, out string error);
        LastError = error;
        viewport.Finish(backend, output, drawn);
        ++ExecuteFrames;
        return true;
    }

    public void Dispose()
    {
        backend.WaitIdle();
        viewport.Dispose();
        output?.Dispose();
        output = null;
    }
}
