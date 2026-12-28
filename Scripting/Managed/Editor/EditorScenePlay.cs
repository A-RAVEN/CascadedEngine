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
    private bool paused;
    private int pendingStepsBeforeSession;
    internal GameSession Session { get; private set; }
    internal bool Busy => copy != null;
    internal bool Paused => Session != null ? Session.Simulation.Paused : paused;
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

    internal void TogglePause()
    {
        paused = !Paused;
        if (Session != null) Session.Simulation.Paused = paused;
    }

    internal void RequestStep()
    {
        if (!Busy) return;
        paused = true;
        if (Session != null)
        {
            Session.Simulation.Paused = true;
            Session.Simulation.RequestSingleStep();
        }
        else
        {
            ++pendingStepsBeforeSession;
        }
    }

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
                Session.Simulation.Paused = paused;
                while (pendingStepsBeforeSession > 0)
                {
                    --pendingStepsBeforeSession;
                    Session.Simulation.RequestSingleStep();
                }
                if (!offscreen && Session.GetPresentationWindow(windows, host) == null)
                    throw new InvalidOperationException("游戏窗口尺寸不可用");
                Session.StartModules(GameAssembly.Modules);
            }
            else
            {
                paused = Session.Simulation.Paused;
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
        paused = false;
        pendingStepsBeforeSession = 0;
        Error = error;
    }
}
