using System;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed.Editor;

// UI requests are consumed by Host before the next game update.
internal sealed class EditorScenePlay
{
    private SceneModel copy;
    private bool stopRequested;
    internal GameSession Session { get; private set; }
    internal bool Busy => copy != null;
    internal string Error { get; private set; }

    internal void Request(SceneModel document, string key)
    {
        if (Busy) return;
        Error = null;
        try
        {
            copy = SceneCodec.Decode(SceneCodec.Encode(document), key);
            copy.ContentRoot = document.ContentRoot;
            copy.ReferenceRevision = document.ReferenceRevision;
        }
        catch (Exception ex) { Error = ex.Message; }
    }

    internal void RequestStop() => stopRequested = Busy;

    internal GameSession Advance(IWindowSystem windows, IWindow host, bool offscreen)
    {
        if (!Busy) return null;
        try
        {
            if (stopRequested || (Session != null && (Session.WindowClosing || SceneRuntime.Active != copy)))
                Finish();
            else if (Session == null)
            {
                SceneRuntime.RegisterIfIdle(copy);
                Session = new GameSession();
                if (!offscreen && Session.GetPresentationWindow(windows, host) == null)
                    throw new InvalidOperationException("游戏窗口尺寸不可用");
                Session.StartModules(GameAssembly.Modules);
            }
        }
        catch (Exception ex) { Finish(ex.Message); }
        return Session;
    }

    internal void Finish(string error = null)
    {
        if (!Busy) return;
        SceneRuntime.Unregister(copy);
        Session?.Lifetime.Finish();
        Session?.ReleaseSurfaces();
        Session?.CloseWindow();
        Session = null;
        copy = null;
        stopRequested = false;
        Error = error;
    }
}
