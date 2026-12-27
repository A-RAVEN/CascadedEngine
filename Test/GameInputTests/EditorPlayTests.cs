using System;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;

internal static class EditorPlayTests
{
    internal static void Run()
    {
        static void Check(bool ok, string reason)
        {
            if (!ok) throw new InvalidOperationException(reason);
        }

        var document = Scene.Create("Level");
        var entity = document.AddEntity("Box");
        var play = new EditorScenePlay();
        entity.Transform.Position.x = float.NaN;
        play.Request(document, "Level.scene");
        Check(!play.Busy && play.Error != null, "invalid snapshot accepted");
        entity.Transform.Position.x = 5;
        play.Request(document, "Level.scene");
        play.Advance(null, null, offscreen: false);
        Check(!play.Busy && play.Error != null && SceneRuntime.Active == null, "window failure leaked activation");

        play.Request(document, "Level.scene");
        var session = play.Advance(null, null, offscreen: true);
        var active = SceneRuntime.Active;
        play.Request(document, "Level.scene");
        Check(session != null && play.Advance(null, null, true) == session && active == SceneRuntime.Active,
            "duplicate request started another session");
        Check(active.Entities[0].Id == entity.Id && active.Entities[0].Transform.Position.x == 5,
            "retry lost snapshot identity or data");
        active.Entities[0].Transform.Position.x = 8;
        Check(entity.Transform.Position.x == 5, "shared mutable transform");
        var other = Scene.Create("Other");
        SceneRuntime.Register(other);
        play.RequestStop();
        play.RequestStop();
        play.Advance(null, null, true);
        Check(!play.Busy && SceneRuntime.Active == other, "stop took another owner's scene");
        SceneRuntime.Unregister();

        // 3D-06: ViewportFrame.RequestSelection lifecycle guard & purpose isolation.
        var previewViewport = new Scripting.Managed.RenderViewport(Scripting.Managed.ViewportPurpose.Preview);
        var previewFrame = new Scripting.Managed.ViewportFrame(previewViewport, null, 320, 240, null, 1, default, null);
        Scripting.Managed.RenderViewport.ActiveFrame = previewFrame;
        previewFrame.RequestSelection(entity.Id);
        Check(previewFrame.SelectionRequested && previewFrame.RequestedSelectionId == entity.Id, "preview RequestSelection did not record entity");
        previewFrame.RequestSelection(null);
        Check(previewFrame.SelectionRequested && previewFrame.RequestedSelectionId == null, "preview RequestSelection(null) did not clear");
        previewFrame.Revoke();
        Scripting.Managed.RenderViewport.ActiveFrame = null;
        bool threwExpired = false;
        try { previewFrame.RequestSelection(entity.Id); }
        catch (InvalidOperationException) { threwExpired = true; }
        Check(threwExpired, "expired ViewportFrame.RequestSelection did not throw");

        var gameViewport = new Scripting.Managed.RenderViewport(Scripting.Managed.ViewportPurpose.Game);
        var gameFrame = new Scripting.Managed.ViewportFrame(gameViewport, null, 320, 240, null, 1, default, null);
        Scripting.Managed.RenderViewport.ActiveFrame = gameFrame;
        gameFrame.RequestSelection(entity.Id);
        Check(!gameFrame.SelectionRequested, "Game viewport must ignore RequestSelection");
        gameFrame.Revoke();
        Scripting.Managed.RenderViewport.ActiveFrame = null;

        Console.WriteLine("PASS: play snapshot, rollback, retry, activation ownership and RequestSelection guards");
    }
}
