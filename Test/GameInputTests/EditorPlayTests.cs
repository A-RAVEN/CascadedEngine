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
        play.DockedMode = false;
        play.Request(document, "Level.scene");
        play.Advance(null, null, offscreen: false);
        Check(!play.Busy && play.Error != null && SceneRuntime.Active == null, "window failure leaked activation");

        play.DockedMode = true;
        play.Request(document, "Level.scene");
        var dockedSession = play.Advance(null, null, offscreen: false);
        Check(dockedSession != null && play.Busy && play.ActiveDocked && !dockedSession.HasWindow,
            "docked play mode must start without creating a popup OS window");
        play.Finish();
        Check(!play.Busy && !play.ActiveDocked && SceneRuntime.Active == null, "docked play finish leaked state");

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
        gameFrame.RequestTransformEdit(entity.Id, Scripting.Managed.TransformEditPhase.Commit,
            SceneValues.Vec(9, 9, 9), SceneValues.Vec(0, 0, 0), SceneValues.Vec(1, 1, 1));
        Check(!gameFrame.TransformEditRequested, "Game viewport must ignore RequestTransformEdit");
        gameFrame.Revoke();
        Scripting.Managed.RenderViewport.ActiveFrame = null;

        // 3D-07: ViewportFrame.RequestTransformEdit lifecycle, finite check, and EditorSceneDocument Preview/Cancel/Commit.
        var editFrame = new Scripting.Managed.ViewportFrame(previewViewport, null, 320, 240, null, 1, default, entity.Id);
        Scripting.Managed.RenderViewport.ActiveFrame = editFrame;
        editFrame.RequestTransformEdit(entity.Id, Scripting.Managed.TransformEditPhase.Preview,
            SceneValues.Vec(float.NaN, 0, 0), SceneValues.Vec(0, 0, 0), SceneValues.Vec(1, 1, 1));
        Check(!editFrame.TransformEditRequested, "non-finite RequestTransformEdit must be ignored");
        editFrame.RequestTransformEdit(entity.Id, Scripting.Managed.TransformEditPhase.Preview,
            SceneValues.Vec(10, 2, 3), SceneValues.Vec(0.1f, 0.2f, 0.3f), SceneValues.Vec(2, 2, 2));
        Check(editFrame.TransformEditRequested && editFrame.RequestedTransformPhase == Scripting.Managed.TransformEditPhase.Preview &&
              editFrame.RequestedTransformEntityId == entity.Id && editFrame.RequestedTransformPosition.x == 10f,
              "preview RequestTransformEdit did not record payload");
        editFrame.Revoke();
        Scripting.Managed.RenderViewport.ActiveFrame = null;
        bool threwExpiredEdit = false;
        try
        {
            editFrame.RequestTransformEdit(entity.Id, Scripting.Managed.TransformEditPhase.Commit,
                SceneValues.Vec(1, 2, 3), SceneValues.Vec(0, 0, 0), SceneValues.Vec(1, 1, 1));
        }
        catch (InvalidOperationException) { threwExpiredEdit = true; }
        Check(threwExpiredEdit, "expired ViewportFrame.RequestTransformEdit did not throw");

        // Document-level Preview -> Cancel restores exact transform & Dirty=false; Preview -> Commit sets Dirty=true.
        var doc = new EditorSceneDocument(document);
        Check(!doc.Dirty && entity.Transform.Position.x == 5f, "initial doc clean");
        Check(doc.ApplyPreviewTransformEdit(entity.Id, Scripting.Managed.TransformEditPhase.Preview,
            SceneValues.Vec(12, 3, 4), SceneValues.Vec(0.5f, 0, 0), SceneValues.Vec(1.5f, 1.5f, 1.5f)),
            "preview edit failed");
        Check(!doc.Dirty && entity.Transform.Position.x == 12f && entity.Transform.Scale.x == 1.5f,
            "preview edit must update live transform without dirtying");
        Check(doc.ApplyPreviewTransformEdit(entity.Id, Scripting.Managed.TransformEditPhase.Cancel,
            default, default, default), "cancel edit failed");
        Check(!doc.Dirty && entity.Transform.Position.x == 5f && entity.Transform.Rotation.x == 0f && entity.Transform.Scale.x == 1f,
            "cancel must restore original transform and clean dirty state");
        Check(doc.ApplyPreviewTransformEdit(entity.Id, Scripting.Managed.TransformEditPhase.Preview,
            SceneValues.Vec(7, 1, -2), SceneValues.Vec(0, 0.5f, 0), SceneValues.Vec(2, 1, 1)),
            "second preview edit failed");
        Check(doc.ApplyPreviewTransformEdit(entity.Id, Scripting.Managed.TransformEditPhase.Commit,
            SceneValues.Vec(7, 1, -2), SceneValues.Vec(0, 0.5f, 0), SceneValues.Vec(2, 1, 1)),
            "commit edit failed");
        Check(doc.Dirty && entity.Transform.Position.x == 7f && entity.Transform.Rotation.y == 0.5f && entity.Transform.Scale.x == 2f,
            "commit must apply transform and mark dirty");

        // Stale Preview edit followed by selection change must roll back uncommitted preview cleanly.
        var cleanDoc = Scene.Create("Rollback");
        var boxA = cleanDoc.AddEntity("BoxA");
        var boxB = cleanDoc.AddEntity("BoxB");
        boxA.Transform.Position = SceneValues.Vec(1f, 2f, 3f);
        var edRollback = new EditorSceneDocument(cleanDoc);
        Check(edRollback.ApplyPreviewTransformEdit(boxA.Id, Scripting.Managed.TransformEditPhase.Preview,
            SceneValues.Vec(99f, 2f, 3f), SceneValues.Vec(0, 0, 0), SceneValues.Vec(1, 1, 1)),
            "stale preview failed");
        Check(!edRollback.Dirty && boxA.Transform.Position.x == 99f, "stale preview applied");
        Check(edRollback.SelectFromPreview(boxB.Id, null), "select boxB failed");
        Check(!edRollback.Dirty && boxA.Transform.Position.x == 1f,
            "selection switch must roll back uncommitted preview edit");

        Console.WriteLine("PASS: play snapshot, rollback, retry, activation ownership, RequestSelection and RequestTransformEdit guards");
    }
}
