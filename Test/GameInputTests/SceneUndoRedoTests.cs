using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

internal static class SceneUndoRedoTests
{
    private sealed class CustomTerrainBrushOp(List<int> target, int before, int after) : IUndoOperation
    {
        public int Before { get; } = before;
        public int After { get; private set; } = after;
        public int EstimatedBytes => 128;
        public void ApplyUndo() => target[0] = Before;
        public void ApplyRedo() => target[0] = After;
        public bool TryMergeWith(IUndoOperation next)
        {
            if (next is not CustomTerrainBrushOp other) return false;
            After = other.After;
            return true;
        }
    }

    private sealed class LargePayloadOp(int estimatedBytes) : IUndoOperation
    {
        public int EstimatedBytes { get; } = estimatedBytes;
        public void ApplyUndo() { }
        public void ApplyRedo() { }
    }

    internal static void Run()
    {
        void Require(bool ok, string msg)
        {
            if (!ok) throw new InvalidOperationException("SceneUndoRedoTests: " + msg);
        }

        // 1. Gizmo drag coalescing (3x Preview + 1x Commit = 1 TransformDeltaOp) + saved baseline clears Dirty + Cancel leaves 0 history
        var scene = SceneModel.Create("UndoDemo");
        var hero = scene.AddEntity("Hero");
        hero.Transform.Position = SceneValues.Vec(1f, 2f, 3f);
        hero.SceneInstance = new SceneInstanceLink
        {
            SourceScenePath = "Prefabs/Hero.scene",
            InstanceId = "inst-1",
            SourceEntityId = "src-1"
        };
        var doc = new EditorSceneDocument(scene);
        doc.SelectFromPreview(hero.Id, null);

        // Cancel must NOT push history or mark dirty
        Require(doc.ApplyPreviewTransformEdit(hero.Id, TransformEditPhase.Preview,
            SceneValues.Vec(5f, 2f, 3f), hero.Transform.Rotation, hero.Transform.Scale), "preview 1");
        Require(doc.ApplyPreviewTransformEdit(hero.Id, TransformEditPhase.Cancel,
            default, default, default), "cancel");
        Require(hero.Transform.Position.x == 1f && !doc.Dirty && doc.UndoCount == 0 && doc.RedoCount == 0,
            "Cancel must restore transform and produce 0 history");

        // 3x Preview + 1x Commit -> exactly 1 TransformDeltaOp, overrides updated & restored on Undo
        doc.ApplyPreviewTransformEdit(hero.Id, TransformEditPhase.Preview,
            SceneValues.Vec(2f, 2f, 3f), hero.Transform.Rotation, hero.Transform.Scale);
        doc.ApplyPreviewTransformEdit(hero.Id, TransformEditPhase.Preview,
            SceneValues.Vec(4f, 2f, 3f), hero.Transform.Rotation, hero.Transform.Scale);
        doc.ApplyPreviewTransformEdit(hero.Id, TransformEditPhase.Preview,
            SceneValues.Vec(8f, 2f, 3f), hero.Transform.Rotation, hero.Transform.Scale);
        Require(doc.UndoCount == 0 && !doc.Dirty, "Preview frames must not push history or flip dirty");
        doc.ApplyPreviewTransformEdit(hero.Id, TransformEditPhase.Commit,
            SceneValues.Vec(10f, 2f, 3f), hero.Transform.Rotation, hero.Transform.Scale);
        Require(doc.UndoCount == 1 && doc.RedoCount == 0 && doc.Dirty, "Commit must record 1 step and mark dirty");
        Require(doc.History.LastUndoStep.Operations.Count == 1 && doc.History.LastUndoStep.Operations[0] is TransformDeltaOp,
            "Commit must record 1 TransformDeltaOp");
        Require(hero.SceneInstance.Overrides.Contains(SceneInstanceOverrides.TransformPosition), "TransformPosition override should be marked");

        // Undo returns to saved baseline -> Dirty auto-clears to false and overrides restored!
        Require(doc.Undo(), "Undo 1 should succeed");
        Require(hero.Transform.Position.x == 1f && !doc.Dirty && doc.UndoCount == 0 && doc.RedoCount == 1,
            "Undo back to saved baseline must restore pos & clear Dirty");
        Require(!hero.SceneInstance.Overrides.Contains(SceneInstanceOverrides.TransformPosition),
            "Undo must restore SceneInstance.Overrides");

        // Redo re-applies transform & dirty
        Require(doc.Redo(), "Redo 1 should succeed");
        Require(hero.Transform.Position.x == 10f && doc.Dirty && doc.UndoCount == 1 && doc.RedoCount == 0,
            "Redo must restore transform & Dirty");

        // 2. Hierarchy Create, Parent link, Rename, Duplicate, Delete (with dangling transform.parent cleanup) & full Undo/Redo
        var parent = doc.CreateEmptyEntity("Parent");
        Require(parent != null && parent.Name == "Parent" && doc.Selection == parent.Id, "CreateEmptyEntity Parent failed");
        var child = doc.CreateEmptyEntity("Child");
        Require(child != null && child.Name == "Child" && doc.Selection == child.Id, "CreateEmptyEntity Child failed");

        // Attach transform.parent pointing Child -> Parent
        using (var parentJson = JsonDocument.Parse($"{{\"parentEntityId\":\"{parent.Id}\"}}"))
        {
            var compRec = new SceneComponentData("transform.parent", 1, parentJson.RootElement);
            string[] bOv = SceneUndoHelpers.SnapshotOverrides(child);
            child.SetRawComponent("transform.parent", compRec);
            doc.RecordTransaction("添加父级", new IUndoOperation[]
            {
                new ComponentDeltaOp(doc.GetScene, doc.OnHistoryMutationApplied, child.Id, "transform.parent", null, bOv, compRec, bOv)
            });
        }
        Require(child.FindComponent("transform.parent") != null, "Child should have transform.parent");

        // Rename Parent -> HeroRoot
        doc.SelectFromPreview(parent.Id, null);
        Require(doc.RenameSelectedEntity("HeroRoot"), "RenameSelectedEntity failed");
        Require(parent.Name == "HeroRoot", "Parent should be renamed to HeroRoot");
        int parentIdxBeforeDelete = scene.FindEntityIndex(parent.Id);

        // Duplicate HeroRoot -> independent UUID, deduplicated Copy name
        var copy = doc.DuplicateSelectedEntity();
        Require(copy != null && copy.Id != parent.Id && copy.Name == "HeroRoot Copy" && copy.SceneInstance == null,
            $"Duplicate failed: id={copy?.Id}, name={copy?.Name}");

        // Select HeroRoot and Delete -> removes HeroRoot AND cleans Child's dangling transform.parent in 1 atomic step!
        doc.SelectFromPreview(parent.Id, null);
        Require(doc.DeleteSelectedEntity(), "DeleteSelectedEntity failed");
        Require(scene.FindEntity(parent.Id) == null, "HeroRoot should be deleted");
        Require(scene.FindEntity(child.Id)?.FindComponent("transform.parent") == null,
            "Deleting HeroRoot must clear Child's dangling transform.parent");

        // Undo Delete -> restores HeroRoot at exact original index AND restores Child's transform.parent!
        Require(doc.Undo(), "Undo Delete failed");
        Require(scene.FindEntityIndex(parent.Id) == parentIdxBeforeDelete,
            $"Undo Delete must restore HeroRoot at original index {parentIdxBeforeDelete}, got {scene.FindEntityIndex(parent.Id)}");
        Require(scene.FindEntity(child.Id)?.FindComponent("transform.parent") != null,
            "Undo Delete must restore Child's transform.parent atomically");

        // Undo Duplicate & Rename
        Require(doc.Undo(), "Undo Duplicate failed");
        Require(scene.FindEntity(copy.Id) == null, "Undo Duplicate must remove cloned entity");
        Require(doc.Undo(), "Undo Rename failed");
        Require(scene.FindEntity(parent.Id)?.Name == "Parent", "Undo Rename must restore original name");

        // Mid-history branch truncation: creating a new entity clears RedoCount
        Require(doc.RedoCount == 3, $"expected RedoCount=3 before branch, got {doc.RedoCount}");
        var branched = doc.CreateEmptyEntity("Branch");
        Require(branched != null && doc.RedoCount == 0, "New edit in middle of history must truncate redo stack");

        // 3. Large-scene O(1) stress test (10,000 entities!)
        var hugeScene = SceneModel.Create("HugeWorld");
        for (int i = 0; i < 10000; ++i)
            hugeScene.AddEntity("Obj_" + i);
        var targetEntity = hugeScene.Entities[5432];
        var untouchedFirst = hugeScene.Entities[0];
        var untouchedLast = hugeScene.Entities[9999];
        var hugeDoc = new EditorSceneDocument(hugeScene);
        hugeDoc.SelectFromPreview(targetEntity.Id, null);

        var sw = Stopwatch.StartNew();
        hugeDoc.ApplyPreviewTransformEdit(targetEntity.Id, TransformEditPhase.Commit,
            SceneValues.Vec(123f, 456f, 789f), targetEntity.Transform.Rotation, targetEntity.Transform.Scale);
        var stepTransform = hugeDoc.History.LastUndoStep;
        Require(stepTransform.Operations.Count == 1 && stepTransform.EstimatedBytes < 2048,
            $"Large-scene Transform step must be O(1) delta (<2048B), got ops={stepTransform.Operations.Count}, bytes={stepTransform.EstimatedBytes}");

        using (var cJson = JsonDocument.Parse("{\"mass\":42.5}"))
        {
            var cRec = new SceneComponentData("physics.body", 1, cJson.RootElement);
            targetEntity.SetRawComponent("physics.body", cRec);
            hugeDoc.RecordTransaction("添加组件", new IUndoOperation[]
            {
                new ComponentDeltaOp(hugeDoc.GetScene, hugeDoc.OnHistoryMutationApplied, targetEntity.Id, "physics.body", null, Array.Empty<string>(), cRec, Array.Empty<string>())
            });
        }
        var stepComp = hugeDoc.History.LastUndoStep;
        Require(stepComp.Operations.Count == 1 && stepComp.EstimatedBytes < 2048,
            $"Large-scene Component step must be O(1) delta (<2048B), got bytes={stepComp.EstimatedBytes}");

        Require(hugeDoc.Undo() && hugeDoc.Undo(), "Large-scene Undo x2 failed");
        Require(!hugeDoc.Dirty && targetEntity.Transform.Position.x == 0f && targetEntity.FindComponent("physics.body") == null,
            "Large-scene Undo did not restore baseline cleanly");
        Require(hugeDoc.Redo() && hugeDoc.Redo(), "Large-scene Redo x2 failed");
        sw.Stop();
        Require(ReferenceEquals(hugeScene.Entities[0], untouchedFirst) && ReferenceEquals(hugeScene.Entities[9999], untouchedLast),
            "Large-scene Undo/Redo must NOT rebuild untouched entities");
        Require(targetEntity.Transform.Position.x == 123f && targetEntity.FindComponent("physics.body") != null,
            "Large-scene Redo did not restore target entity");

        // Verify Scene.FindEntityIndex handles direct external List<Entity> mutation safely (M1)
        hugeScene.Entities.RemoveAt(0);
        Require(hugeScene.FindEntityIndex(targetEntity.Id) == 5431,
            $"FindEntityIndex stale after direct Entities.RemoveAt(0): got {hugeScene.FindEntityIndex(targetEntity.Id)}");

        // 4. Custom IUndoOperation + TryMergeWith + Dual-budget eviction + ClearForOwner ALC isolation
        var customState = new List<int> { 10 };
        var customHistory = new UndoHistory(maxSteps: 100, maxEstimatedBytes: 4096);
        customHistory.Reset(atSavedBaseline: true);

        // Built-in engine op (OwnerInstance = 0)
        customHistory.Record("内置操作", new LargePayloadOp(256), ownerInstanceOverride: 0);
        // Two consecutive custom brush strokes with same mergeKey -> merge into 1 step!
        customHistory.Record("地形笔刷", new CustomTerrainBrushOp(customState, 10, 20), mergeKey: "brush:1", ownerInstanceOverride: 301);
        customState[0] = 20;
        customHistory.Record("地形笔刷", new CustomTerrainBrushOp(customState, 20, 35), mergeKey: "brush:1", ownerInstanceOverride: 301);
        customState[0] = 35;
        Require(customHistory.UndoCount == 2, $"expected merged UndoCount=2, got {customHistory.UndoCount}");

        Require(customHistory.TryUndo(out _), "Undo merged brush failed");
        Require(customState[0] == 10, $"Undo merged brush must jump directly back to 10, got {customState[0]}");
        Require(customHistory.TryRedo(out _), "Redo merged brush failed");
        Require(customState[0] == 35, $"Redo merged brush must jump to 35, got {customState[0]}");

        // ClearForOwner(301) evicts custom ALC ops while keeping OwnerInstance==0 built-in op intact!
        int evicted = customHistory.ClearForOwner(301);
        Require(evicted == 1 && customHistory.UndoCount == 1, $"ClearForOwner(301) expected 1 evicted / 1 remaining, got {evicted}/{customHistory.UndoCount}");

        // Regression M1: ClearForOwner must invalidate saved baseline whenever an evicted custom step lies
        // between m_cursor and m_savedCursor (both unsaved-above-saved AND undone-below-saved cases)!
        var dirtyAfterEvict = new UndoHistory();
        dirtyAfterEvict.Reset(atSavedBaseline: true);
        dirtyAfterEvict.Record("builtin", new LargePayloadOp(64), ownerInstanceOverride: 0);
        dirtyAfterEvict.MarkSaved();
        dirtyAfterEvict.Record("custom-unsaved", new CustomTerrainBrushOp(customState, 35, 42), ownerInstanceOverride: 401);
        Require(!dirtyAfterEvict.IsAtSavedBaseline, "Expected dirty before ClearForOwner (unsaved custom op)");
        Require(dirtyAfterEvict.ClearForOwner(401) == 1 && !dirtyAfterEvict.IsAtSavedBaseline,
            "ClearForOwner(401) must NOT flip unsaved doc back to IsAtSavedBaseline=true");

        var undoneEvict = new UndoHistory();
        undoneEvict.Reset(atSavedBaseline: true);
        undoneEvict.Record("custom-saved", new CustomTerrainBrushOp(customState, 42, 50), ownerInstanceOverride: 402);
        undoneEvict.MarkSaved();
        Require(undoneEvict.TryUndo(out _) && !undoneEvict.IsAtSavedBaseline, "Expected dirty after undoing saved custom op");
        Require(undoneEvict.ClearForOwner(402) == 1 && !undoneEvict.IsAtSavedBaseline,
            "ClearForOwner(402) must NOT flip undone-custom doc back to IsAtSavedBaseline=true");

        // Clean baseline MUST remain clean when evicting an already-saved custom step (cursor == savedCursor).
        var cleanEvict = new UndoHistory();
        cleanEvict.Reset(atSavedBaseline: true);
        cleanEvict.Record("custom-clean", new CustomTerrainBrushOp(customState, 0, 1), ownerInstanceOverride: 403);
        cleanEvict.MarkSaved();
        Require(cleanEvict.ClearForOwner(403) == 1 && cleanEvict.IsAtSavedBaseline,
            "ClearForOwner(403) should preserve IsAtSavedBaseline=true when already at saved baseline");

        // Regression M2: ApplyPreviewTransformEdit no-op Commit must NOT clear existing Dirty; switching Preview A->B must revert A!
        var m2Scene = SceneModel.Create("PreviewGuards");
        var entA = m2Scene.AddEntity("EntA");
        var entB = m2Scene.AddEntity("EntB");
        var m2Doc = new EditorSceneDocument(m2Scene);
        m2Doc.MarkSavedBaselineForTesting();
        m2Doc.ApplyPreviewTransformEdit(entA.Id, TransformEditPhase.Commit,
            SceneValues.Vec(5f, 0f, 0f), entA.Transform.Rotation, entA.Transform.Scale);
        Require(m2Doc.Dirty, "Expected m2Doc dirty after commit");
        // No-op Commit without prior Preview on already-dirty doc must preserve Dirty=true!
        m2Doc.ApplyPreviewTransformEdit(entA.Id, TransformEditPhase.Commit,
            entA.Transform.Position, entA.Transform.Rotation, entA.Transform.Scale);
        Require(m2Doc.Dirty, "No-op Commit without Preview wiped Dirty to false");
        // Preview A then switch directly to Preview B then Cancel B -> A MUST be reverted cleanly!
        m2Doc.MarkSavedBaselineForTesting();
        m2Doc.ApplyPreviewTransformEdit(entA.Id, TransformEditPhase.Preview,
            SceneValues.Vec(50f, 0f, 0f), entA.Transform.Rotation, entA.Transform.Scale);
        m2Doc.ApplyPreviewTransformEdit(entB.Id, TransformEditPhase.Preview,
            SceneValues.Vec(99f, 0f, 0f), entB.Transform.Rotation, entB.Transform.Scale);
        m2Doc.ApplyPreviewTransformEdit(entB.Id, TransformEditPhase.Cancel,
            entB.Transform.Position, entB.Transform.Rotation, entB.Transform.Scale);
        Require(MathF.Abs(entA.Transform.Position.x - 5f) < 1e-4f && MathF.Abs(entB.Transform.Position.x) < 1e-4f && !m2Doc.Dirty,
            $"Preview A->B switch leaked stale A preview (A.x={entA.Transform.Position.x}, B.x={entB.Transform.Position.x}, dirty={m2Doc.Dirty})");

        // Modal dialog guard (SaveAsOpen) blocks Undo/Redo and Hierarchy mutations cleanly
        m2Doc.OpenSaveAsDialog("root");
        Require(m2Doc.SaveAsOpen, "Expected SaveAsOpen=true");
        Require(!m2Doc.Undo() && !m2Doc.Redo() && m2Doc.CreateEmptyEntity("NoModal") == null,
            "SaveAs modal must block Undo/Redo and entity creation");

        // Dual-budget eviction: > 100 steps AND memory budget cap
        var bounded = new UndoHistory(maxSteps: 100, maxEstimatedBytes: 2048);
        bounded.Reset(atSavedBaseline: true);
        for (int i = 0; i < 120; ++i)
            bounded.Record("bulk", new LargePayloadOp(512), ownerInstanceOverride: 0);
        Require(bounded.UndoCount <= 4 && bounded.TotalEstimatedBytes <= 2048 && !bounded.IsAtSavedBaseline,
            $"Memory budget eviction failed: count={bounded.UndoCount}, bytes={bounded.TotalEstimatedBytes}");

        // 5. Play-mode guard blocks all editing & undo/redo operations
        doc.StartPlay();
        Require(doc.Play.Busy, "Play should be busy");
        int countDuringPlay = doc.Instance.Entities.Count;
        int undoDuringPlay = doc.UndoCount;
        Require(!doc.Undo() && !doc.Redo() && doc.CreateEmptyEntity("NoPlay") == null &&
                doc.DuplicateSelectedEntity() == null && !doc.DeleteSelectedEntity() && !doc.RenameSelectedEntity("Blocked"),
            "All scene mutations and Undo/Redo must be blocked while Play.Busy == true");
        Require(doc.Instance.Entities.Count == countDuringPlay && doc.UndoCount == undoDuringPlay,
            "Scene mutated during Play");
        doc.Play.Finish();

        Console.WriteLine($"PASS: SceneUndoRedoTests (Gizmo coalesce, saved baseline Dirty, Hierarchy CRUD + dangling parent cleanup, 10k-entity O(1) delta in {sw.ElapsedMilliseconds}ms, IUndoOperation merge/ClearForOwner/budget & Play guard)");
    }
}
