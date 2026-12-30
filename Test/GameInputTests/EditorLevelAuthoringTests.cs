using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Text.Json;
using System.Threading.Tasks;
using Scripting.Managed;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

internal static class EditorLevelAuthoringTests
{
    private struct StrictParentComponent
    {
        public string ParentId;
    }

    private static void Require(bool cond, string msg)
    {
        if (!cond) throw new InvalidOperationException("EditorLevelAuthoringTests: " + msg);
    }

    private static SceneComponentRegistry CreateStrictParentRegistry()
    {
        var reg = new SceneComponentRegistry();
        var codec = new SceneComponentCodec<StrictParentComponent>(
            SceneParentLinks.ComponentId,
            1,
            "EditorLevelAuthoringTests",
            () => new StrictParentComponent { ParentId = string.Empty },
            new ComponentField<StrictParentComponent, string>(
                SceneParentLinks.CanonicalField,
                FieldFormats.String,
                p => p.ParentId ?? string.Empty,
                (p, v) => { p.ParentId = v ?? string.Empty; return p; }));
        reg.Register(codec);
        return reg;
    }

    private static SceneComponentData RawComp(string id, string json, int version = 1)
    {
        using var doc = JsonDocument.Parse(json);
        return new SceneComponentData(id, version, doc.RootElement);
    }

    public static void Run()
    {
        TestParentLinksStrictCodecAndAliases();
        TestReparentCompositeTransformShearCycleAndUndo();
        TestDeleteParentWithCanonicalParentId();
        TestSubSceneFullClosureUndoRollbackAndCrossInstanceGuard();
        TestHierarchyTreeSnapshotDeepChainCyclesAndBroken();
        TestInspectorCameraAndMeshRendererValidationUndoAndGuids();
        TestEditorConsoleLogBoundedConcurrencyAndClassification();
        TestViewportSnapSettingsNormalization();
        Console.WriteLine("PASS: EditorLevelAuthoringTests (strict transform.parent aliases & conflict guard, composite TRS & shear rejection, ReparentDeltaOp undo, ParentId delete cleanup, full-closure sub-scene rollback & cross-instance guard, iterative deep/broken/cycle Hierarchy, Camera/MeshRenderer validation/merge/GUIDs, bounded ConsoleLog, ViewportSnapSettings)");
    }

    private static void TestParentLinksStrictCodecAndAliases()
    {
        var reg = CreateStrictParentRegistry();

        // 1. All 3 single-alias schemas pass strict ValidateComponents via migration to canonical "ParentId"
        foreach (string jsonField in new[] { "ParentId", "parentId", "parentEntityId" })
        {
            var scene = SceneModel.Create("AliasLoad");
            var p = scene.AddEntity("Parent");
            var c = scene.AddEntity("Child");
            c.SetRawComponent(SceneParentLinks.ComponentId, RawComp(SceneParentLinks.ComponentId, $"{{\"{jsonField}\":\"{p.Id}\"}}"));

            scene.ValidateComponents(reg);
            Require(SceneParentLinks.ReadParentId(c) == p.Id, $"Failed to read parent for alias '{jsonField}'");
            var comp = c.FindComponent(SceneParentLinks.ComponentId);
            Require(comp != null && comp.Data.TryGetProperty("ParentId", out var prop) && prop.GetString() == p.Id,
                $"Expected migrated canonical ParentId for alias '{jsonField}'");
        }

        // 2. Conflicting multi-alias values MUST throw explicit SceneFormatException (never silently pick one)
        var badScene = SceneModel.Create("ConflictAlias");
        var p1 = badScene.AddEntity("P1");
        var p2 = badScene.AddEntity("P2");
        var badChild = badScene.AddEntity("BadChild");
        badChild.SetRawComponent(SceneParentLinks.ComponentId,
            RawComp(SceneParentLinks.ComponentId, $"{{\"ParentId\":\"{p1.Id}\",\"parentId\":\"{p2.Id}\"}}"));
        bool threwConflict = false;
        try { badScene.ValidateComponents(reg); }
        catch (SceneFormatException) { threwConflict = true; }
        Require(threwConflict, "Conflicting multi-alias transform.parent must throw SceneFormatException");

        // 3. Dedicated routing check on ComponentInspector
        Require(ComponentInspector.IsManagedByDedicatedSection(SceneParentLinks.ComponentId),
            "transform.parent must be routed to dedicated Parent section in ComponentInspector");
        Require(!ComponentInspector.IsManagedByDedicatedSection("example.box"),
            "Ordinary components must remain managed by ComponentInspector");
    }

    private static void TestReparentCompositeTransformShearCycleAndUndo()
    {
        var scene = SceneModel.Create("ReparentTest");
        var parent = scene.AddEntity("Parent");
        parent.Transform.Position = SceneValues.Vec(4f, 2f, -3f);
        parent.Transform.Rotation = SceneValues.Vec(0f, MathF.PI * 0.5f, 0f);
        parent.Transform.Scale = SceneValues.Vec(2f, 2f, 2f); // Uniform scale + rotation: exact TRS representable

        var child = scene.AddEntity("Child");
        child.Transform.Position = SceneValues.Vec(6f, 5f, -1f);
        child.Transform.Rotation = SceneValues.Vec(0.2f, 0.3f, 0.1f);
        child.Transform.Scale = SceneValues.Vec(1.5f, 1.5f, 1.5f);

        var shearParent = scene.AddEntity("ShearParent");
        shearParent.Transform.Rotation = SceneValues.Vec(0f, 0f, MathF.PI * 0.25f);
        shearParent.Transform.Scale = SceneValues.Vec(2f, 1f, 1f); // Non-uniform scale + rotation induces shear

        var doc = new EditorSceneDocument(scene);
        doc.MarkSavedBaselineForTesting();

        var worldBefore = SceneTransformMath.SolveWorldMatrices(scene)[child.Id];

        // 1. Reparent under rotated + uniformly scaled parent with keepWorldTransform=true -> exact world pose preserved
        Require(doc.ReparentEntity(child.Id, parent.Id, keepWorldTransform: true), "Reparent under valid parent failed");
        var worldAfter = SceneTransformMath.SolveWorldMatrices(scene)[child.Id];
        float err = SceneTransformMath.MaxMatrixResidual(worldBefore, worldAfter);
        Require(err < 1e-3f, $"World matrix drifted after keepWorldTransform reparent: residual={err}");
        Require(doc.Dirty && doc.UndoCount == 1, "Reparent must record 1 atomic ReparentDeltaOp and mark dirty");

        // 2. Cycle & self-parent MUST be rejected with zero mutation
        int undoBeforeBad = doc.UndoCount;
        Require(!doc.ReparentEntity(parent.Id, child.Id, keepWorldTransform: true), "Cycle parent->child must be rejected");
        Require(!doc.ReparentEntity(child.Id, child.Id, keepWorldTransform: true), "Self-parent must be rejected");
        Require(doc.UndoCount == undoBeforeBad && SceneParentLinks.ReadParentId(parent) == string.Empty,
            "Rejected cycle/self-parent must not mutate scene or history");

        // 3. Single Undo restores BOTH parent link AND original local transform AND clears Dirty at saved baseline!
        Require(doc.Undo(), "Undo Reparent failed");
        Require(SceneParentLinks.ReadParentId(child) == string.Empty, "Undo must remove transform.parent");
        Require(MathF.Abs(child.Transform.Position.x - 6f) < 1e-5f && MathF.Abs(child.Transform.Position.y - 5f) < 1e-5f,
            "Undo must restore original local position");
        Require(!doc.Dirty, "Undo back to saved baseline must clear Dirty");

        // 4. Redo re-applies parent & local transform atomically
        Require(doc.Redo(), "Redo Reparent failed");
        Require(SceneParentLinks.ReadParentId(child) == parent.Id && doc.Dirty, "Redo must restore parent link");
        Require(doc.Undo() && !doc.Dirty, "Second Undo must return to clean baseline");

        // 5. Unrepresentable shear parent (non-uniform scale + rotation) MUST be rejected when keepWorldTransform=true,
        //    leaving entity, UndoHistory, and Dirty untouched; succeeds when keepWorldTransform=false!
        var shearChild = scene.AddEntity("ShearChild");
        shearChild.Transform.Rotation = SceneValues.Vec(0f, 0f, 0f);
        doc.MarkSavedBaselineForTesting();
        int undoPreShear = doc.UndoCount;
        Require(!doc.ReparentEntity(shearChild.Id, shearParent.Id, keepWorldTransform: true),
            "Shear-inducing parent reparent with keepWorldTransform=true must be rejected");
        Require(SceneParentLinks.ReadParentId(shearChild) == string.Empty && !doc.Dirty && doc.UndoCount == undoPreShear,
            "Rejected shear reparent must leave entity, dirty, and history untouched");
        Require(doc.ReparentEntity(shearChild.Id, shearParent.Id, keepWorldTransform: false),
            "Reparent with keepWorldTransform=false under non-uniform parent must succeed in local space");
        Require(SceneParentLinks.ReadParentId(shearChild) == shearParent.Id, "Local-space reparent parent mismatch");
    }

    private static void TestDeleteParentWithCanonicalParentId()
    {
        var scene = SceneModel.Create("DeleteCanonicalParent");
        var parent = scene.AddEntity("PillarBase");
        var child = scene.AddEntity("PillarCap");
        child.SetRawComponent(SceneParentLinks.ComponentId,
            SceneParentLinks.CreateOrUpdateParentComponent(child, parent.Id));

        var doc = new EditorSceneDocument(scene);
        doc.MarkSavedBaselineForTesting();
        Require(doc.SelectFromPreview(parent.Id, null), "Select PillarBase failed");
        Require(doc.DeleteSelectedEntity(), "Delete PillarBase failed");

        Require(scene.FindEntity(parent.Id) == null, "PillarBase must be removed");
        Require(scene.FindEntity(child.Id)?.FindComponent(SceneParentLinks.ComponentId) == null,
            "Deleting PillarBase MUST clear PillarCap's canonical ParentId transform.parent");

        Require(doc.Undo(), "Undo Delete PillarBase failed");
        Require(scene.FindEntity(parent.Id) != null, "Undo Delete must restore PillarBase");
        Require(SceneParentLinks.ReadParentId(scene.FindEntity(child.Id)) == parent.Id,
            "Undo Delete must restore PillarCap's canonical ParentId link");
        Require(!doc.Dirty, "Undo back to baseline must clear Dirty");
    }

    private static void TestSubSceneFullClosureUndoRollbackAndCrossInstanceGuard()
    {
        string tmp = Path.Combine(Path.GetTempPath(), "cascaded-ed09-subscene-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(tmp);
        try
        {
            // 1. Full reference closure (A <- B via transform.parent, C via custom component, D via script field)
            var scene = SceneModel.Create("ClosureHost");
            scene.ContentRoot = tmp;
            var a = scene.AddEntity("A");
            var b = scene.AddEntity("B");
            var c = scene.AddEntity("C");
            var d = scene.AddEntity("D");
            b.SetRawComponent(SceneParentLinks.ComponentId, RawComp(SceneParentLinks.ComponentId, $"{{\"ParentId\":\"{a.Id}\"}}"));
            c.SetRawComponent("custom.constraint", RawComp("custom.constraint", $"{{\"Target\":\"{b.Id}\"}}"));
            d.SetRawScript("custom.follow", EntityScriptData.FromFieldsUtf8("custom.follow", true,
                System.Text.Encoding.UTF8.GetBytes($"{{\"FollowTarget\":\"{c.Id}\"}}")));

            var doc = new EditorSceneDocument(scene);
            doc.MarkSavedBaselineForTesting();

            // Failure rollback: path escaping contentRoot must fail without mutating any entity!
            Require(!doc.TrySaveSubScene(tmp, a.Id, "../escape.scene"), "Escaping sub-scene path must fail");
            Require(a.SceneInstance == null && b.SceneInstance == null && c.SceneInstance == null && d.SceneInstance == null,
                "Failed TrySaveSubScene must NOT link any source entity");

            // Success: extracts A, B, C, D and single Undo reverts ALL 4 links!
            Require(doc.TrySaveSubScene(tmp, a.Id, "Prefabs/Chain.scene"), "TrySaveSubScene failed");
            Require(a.SceneInstance != null && b.SceneInstance != null && c.SceneInstance != null && d.SceneInstance != null,
                "Full reference closure A/B/C/D must all be linked");
            Require(doc.Undo(), "Undo TrySaveSubScene failed");
            Require(scene.FindEntity(a.Id)?.SceneInstance == null &&
                    scene.FindEntity(b.Id)?.SceneInstance == null &&
                    scene.FindEntity(c.Id)?.SceneInstance == null &&
                    scene.FindEntity(d.Id)?.SceneInstance == null,
                "Single Undo of TrySaveSubScene MUST unlink ALL 4 closure entities A/B/C/D");

            // 2. Cross-instance reparenting guard on ApplyToSourceScene (B5)
            var sub = SceneModel.Create("BoxSub");
            var subRoot = sub.AddEntity("Root");
            var subChild = sub.AddEntity("Child");
            string subPath = Path.Combine(tmp, "Prefabs", "BoxSub.scene");
            Directory.CreateDirectory(Path.GetDirectoryName(subPath)!);
            SceneCodec.Save(sub, subPath);

            var level = SceneModel.Create("Level");
            level.ContentRoot = tmp;
            var loadedSub = SceneCodec.Load(subPath);
            var instA = SceneInstancing.Instantiate(level, loadedSub, "Prefabs/BoxSub.scene", null, tmp);
            var instB = SceneInstancing.Instantiate(level, loadedSub, "Prefabs/BoxSub.scene", null, tmp);

            var aChild = instA.First(e => e.Name == "Child");
            var bRoot = instB.First(e => e.Name == "Root");

            var lvlDoc = new EditorSceneDocument(level);
            Require(lvlDoc.ReparentEntity(aChild.Id, bRoot.Id, keepWorldTransform: false),
                "Cross-instance reparent as local override should succeed");
            Require(aChild.SceneInstance.HasOverride(SceneInstanceOverrides.Component(SceneParentLinks.ComponentId)),
                "Cross-instance reparent must mark transform.parent override");

            var applyRes = SceneInstancing.ApplyToSourceScene(level, aChild.SceneInstance.InstanceId, tmp);
            Require(applyRes.Diagnostics.Count > 0,
                "ApplyToSourceScene MUST emit diagnostic warning when skipping external parent runtime UUID");
            var reloadedTemplate = SceneCodec.Load(subPath);
            var templateChild = reloadedTemplate.Entities.First(e => e.Name == "Child");
            Require(templateChild.FindComponent(SceneParentLinks.ComponentId) == null,
                "Source template MUST NOT receive unportable runtime UUID from Instance B!");
            var bChild = instB.First(e => e.Name == "Child");
            Require(bChild.FindComponent(SceneParentLinks.ComponentId) == null,
                "Sibling Instance B MUST NOT be polluted by Instance A's cross-instance parent!");
        }
        finally
        {
            Directory.Delete(tmp, true);
        }
    }

    private static void TestHierarchyTreeSnapshotDeepChainCyclesAndBroken()
    {
        var scene = SceneModel.Create("DeepBrokenCycle");
        // 3000-node deep chain (tests iterative O(N) without stack overflow)
        Entity prev = null;
        for (int i = 0; i < 3000; ++i)
        {
            var e = scene.AddEntity("N" + i);
            if (prev != null)
                e.SetRawComponent(SceneParentLinks.ComponentId, SceneParentLinks.CreateOrUpdateParentComponent(e, prev.Id));
            prev = e;
        }
        // Broken parent entity
        var orphan = scene.AddEntity("Orphan");
        orphan.SetRawComponent(SceneParentLinks.ComponentId, RawComp(SceneParentLinks.ComponentId, "{\"ParentId\":\"00000000-0000-0000-0000-999999999999\"}"));
        // 2-node cycle
        var cycA = scene.AddEntity("CycA");
        var cycB = scene.AddEntity("CycB");
        cycA.SetRawComponent(SceneParentLinks.ComponentId, RawComp(SceneParentLinks.ComponentId, $"{{\"ParentId\":\"{cycB.Id}\"}}"));
        cycB.SetRawComponent(SceneParentLinks.ComponentId, RawComp(SceneParentLinks.ComponentId, $"{{\"ParentId\":\"{cycA.Id}\"}}"));

        var snap = SceneParentLinks.BuildHierarchySnapshot(scene);
        Require(snap.BrokenParentEntityIds.Contains(orphan.Id), "Orphan must be flagged as broken parent");
        Require(snap.CycleEntityIds.Contains(cycA.Id) && snap.CycleEntityIds.Contains(cycB.Id), "Cycle nodes must be flagged");

        // Count every entity visited by iterative traversal -> must equal exact 3003 (zero hidden, zero infinite loop)
        int visited = 0;
        var st = new Stack<Entity>();
        for (int i = snap.Roots.Count - 1; i >= 0; --i) st.Push(snap.Roots[i]);
        while (st.Count > 0)
        {
            var cur = st.Pop();
            ++visited;
            if (snap.ChildrenByParent.TryGetValue(cur.Id, out var kids))
                for (int k = kids.Count - 1; k >= 0; --k) st.Push(kids[k]);
        }
        Require(visited == 3003, $"Expected all 3003 entities visible in iterative tree traversal, got {visited}");
    }

    private static void TestInspectorCameraAndMeshRendererValidationUndoAndGuids()
    {
        var scene = SceneModel.Create("InspectorCore");
        var ent = scene.AddEntity("Actor");
        var doc = new EditorSceneDocument(scene);
        doc.MarkSavedBaselineForTesting();
        Require(doc.SelectFromPreview(ent.Id, null), "Select Actor failed");

        // 1. Camera add, valid edge 0.5° FOV, invalid Far <= Near rejected, continuous merge, remove & full Undo/Redo
        Require(doc.AddCameraToSelected() && ent.Camera != null, "AddCamera failed");
        Require(doc.UpdateSelectedCamera(0.5f, 0.1f, 500f, allowMerge: true), "Valid 0.5° FOV must be accepted");
        Require(doc.UpdateSelectedCamera(45f, 0.2f, 800f, allowMerge: true), "Second camera edit failed");
        Require(doc.UndoCount == 2, $"Expected 2 undo steps (Add + coalesced Edit), got {doc.UndoCount}");

        Require(!doc.UpdateSelectedCamera(60f, 10f, 5f), "Far <= Near must be rejected");
        Require(!doc.UpdateSelectedCamera(180f, 0.1f, 100f), "FOV >= 180 must be rejected");
        Require(ent.Camera.VerticalFovDegrees == 45f && ent.Camera.NearClip == 0.2f && ent.Camera.FarClip == 800f,
            "Invalid camera edits must not mutate entity");

        Require(doc.RemoveSelectedCamera() && ent.Camera == null, "RemoveCamera failed");
        Require(doc.Undo() && ent.Camera != null && ent.Camera.VerticalFovDegrees == 45f, "Undo RemoveCamera failed");
        Require(doc.Undo() && ent.Camera != null && ent.Camera.VerticalFovDegrees == 60f, "Undo merged Camera edit failed");
        Require(doc.Undo() && ent.Camera == null && !doc.Dirty, "Undo AddCamera must return to clean baseline");
        Require(doc.Redo() && doc.Redo() && ent.Camera.VerticalFovDegrees == 45f, "Redo Camera failed");

        // 2. MeshRenderer add (rejects invalid shader), color merge, shader change clears stale ShaderGuid,
        //    mesh path validates readability & clears stale MeshGuid, empty mesh path restores inline triangle
        Require(!doc.AddMeshRendererToSelected("bad shader path??"), "Invalid shader path must be rejected");
        Require(doc.AddMeshRendererToSelected("Shaders/CustomMat") && ent.MeshRenderer != null, "AddMeshRenderer failed");
        Require(ent.MeshRenderer.GeometryError() == null, "Added MeshRenderer must have valid geometry");

        ent.MeshRenderer.ShaderGuid = "11111111-1111-4111-8111-111111111111";
        Require(doc.UpdateSelectedMeshShader("Shaders/LitMat"), "UpdateSelectedMeshShader failed");
        Require(ent.MeshRenderer.ShaderPath == "Shaders/LitMat" && ent.MeshRenderer.ShaderGuid == null,
            "Updating ShaderPath MUST clear stale ShaderGuid");

        int undoBeforeColor = doc.UndoCount;
        Require(doc.UpdateSelectedMeshColor(0.2f, 0.4f, 0.6f, allowMerge: true), "Color edit 1 failed");
        Require(doc.UpdateSelectedMeshColor(0.9f, 0.3f, 0.1f, allowMerge: true), "Color edit 2 failed");
        Require(doc.UndoCount == undoBeforeColor + 1, "Continuous color edits must coalesce into 1 step");

        // MeshPath validation & inline switch
        Require(!doc.UpdateSelectedMeshPath("../evil.mesh", _ => true), "Path traversal mesh must be rejected");
        Require(!doc.UpdateSelectedMeshPath("Models/Missing.mesh", _ => false), "Unreadable mesh must be rejected");
        Require(doc.UpdateSelectedMeshPath("Models/Cube.mesh", p => p == "Models/Cube.mesh"), "Valid mesh switch failed");
        Require(ent.MeshRenderer.MeshPath == "Models/Cube.mesh" && ent.MeshRenderer.Vertices == null && ent.MeshRenderer.MeshGuid == null,
            "Switching to external mesh must clear Vertices and stale MeshGuid");

        // Switch back to inline triangle & encode/decode round-trip
        Require(doc.UpdateSelectedMeshPath(string.Empty), "Switching back to inline triangle failed");
        Require(ent.MeshRenderer.MeshPath == null && ent.MeshRenderer.Vertices?.Length == 9 && ent.MeshRenderer.GeometryError() == null,
            "Switching back to inline must restore valid 9-float Vertices");

        byte[] encoded = SceneCodec.Encode(scene);
        var roundtripped = SceneCodec.Decode(encoded, "roundtrip.scene");
        var rtEnt = roundtripped.FindEntity(ent.Id);
        Require(rtEnt?.Camera?.VerticalFovDegrees == 45f && rtEnt?.MeshRenderer?.ShaderPath == "Shaders/LitMat",
            "SceneCodec round-trip after Inspector edits failed");

        Require(doc.RemoveSelectedMeshRenderer() && ent.MeshRenderer == null, "RemoveMeshRenderer failed");
        Require(doc.Undo() && ent.MeshRenderer?.ShaderPath == "Shaders/LitMat", "Undo RemoveMeshRenderer failed");
    }

    private static void TestEditorConsoleLogBoundedConcurrencyAndClassification()
    {
        var log = new EditorConsoleLog();

        // Classification must NOT flag zero-error messages as Error!
        Require(EditorConsoleLog.ClassifyUnstructured("Build succeeded: 0 errors, 0 warnings") == EditorLogLevel.Info,
            "'0 errors' must not be classified as Error");
        Require(EditorConsoleLog.ClassifyUnstructured("check_assets: errors=0 failed=0") == EditorLogLevel.Info,
            "'errors=0 failed=0' must not be classified as Error");
        Require(EditorConsoleLog.ClassifyUnstructured("已成功生成：0 个错误") == EditorLogLevel.Info,
            "'0 个错误' must not be classified as Error");
        Require(EditorConsoleLog.ClassifyUnstructured("Shader compile failed with error CS0103") == EditorLogLevel.Error,
            "Real compile error must be classified as Error");
        Require(EditorConsoleLog.ClassifyUnstructured("警告：着色器缓存未命中") == EditorLogLevel.Warning,
            "Warning text must be classified as Warning");

        // Concurrent burst > 512 entries + > 2048-char truncation
        var tasks = new Task[4];
        for (int t = 0; t < 4; ++t)
        {
            int tid = t;
            tasks[t] = Task.Run(() =>
            {
                for (int i = 0; i < 200; ++i)
                    log.Record(EditorLogLevel.Info, $"T{tid}", $"msg-{tid}-{i}");
            });
        }
        Task.WaitAll(tasks);
        var counts = log.GetCounts();
        Require(counts.Total == EditorConsoleLog.MaxEntries, $"Expected bounded {EditorConsoleLog.MaxEntries} entries, got {counts.Total}");

        string huge = new string('X', EditorConsoleLog.MaxMessageLength + 500);
        log.Record(EditorLogLevel.Error, "Compiler", huge);
        var errOnly = log.GetDisplaySnapshot(false, false, true, false, string.Empty);
        Require(errOnly.Count == 1 && errOnly[0].Entry.Message.Length <= EditorConsoleLog.MaxMessageLength + 32 &&
                errOnly[0].Entry.Message.Contains("truncated"),
            "Oversized log message must be truncated cleanly");

        // Collapse adjacent duplicates + restore when toggled off + keyword filter + clear
        log.Clear();
        Require(log.GetCounts().Total == 0, "Clear must empty ConsoleLog");
        log.Record(EditorLogLevel.Warning, "Asset", "重复告警");
        log.Record(EditorLogLevel.Warning, "Asset", "重复告警");
        log.Record(EditorLogLevel.Warning, "Asset", "重复告警");
        log.Record(EditorLogLevel.Info, "Scene", "唯一消息");

        var collapsed = log.GetDisplaySnapshot(true, true, true, collapseAdjacent: true, string.Empty);
        Require(collapsed.Count == 2 && collapsed[0].RepeatCount == 3 && collapsed[1].RepeatCount == 1,
            $"Collapsed count mismatch: {collapsed.Count}");
        var expanded = log.GetDisplaySnapshot(true, true, true, collapseAdjacent: false, string.Empty);
        Require(expanded.Count == 4, $"Uncollapsed view must restore all 4 raw entries, got {expanded.Count}");
        var filtered = log.GetDisplaySnapshot(true, true, true, false, "唯一");
        Require(filtered.Count == 1 && filtered[0].Entry.Source == "Scene", "Keyword filter failed");

        // Version cache returns same read-only reference when inputs unchanged
        var cached1 = log.GetDisplaySnapshot(true, true, true, true, string.Empty);
        var cached2 = log.GetDisplaySnapshot(true, true, true, true, string.Empty);
        Require(ReferenceEquals(cached1, cached2), "Display snapshot must be version-cached when unchanged");
    }

    private static void TestViewportSnapSettingsNormalization()
    {
        var defNorm = default(ViewportSnapSettings).Normalize();
        Require(!defNorm.Enabled && defNorm.TranslateStep > 0f && defNorm.RotateDegreesStep > 0f && defNorm.ScaleStep > 0f,
            "default(ViewportSnapSettings).Normalize() must produce valid positive steps");

        var nanNorm = new ViewportSnapSettings(true, float.NaN, -5f, 0f).Normalize();
        Require(nanNorm.Enabled && nanNorm.TranslateStep == 0.5f && nanNorm.RotateDegreesStep == 15f && nanNorm.ScaleStep == 0.1f,
            "Non-finite / non-positive snap steps must normalize to safe defaults");
    }
}
