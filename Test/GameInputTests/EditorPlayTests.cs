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
        Console.WriteLine("PASS: play snapshot, rollback, retry and activation ownership");
    }
}
