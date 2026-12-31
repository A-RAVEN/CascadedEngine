using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

internal static class EditorMultiSelectDropPrefsTests
{
    private const uint CtrlBit = 1u;
    private const uint ShiftBit = 2u;

    private static void Require(bool cond, string msg)
    {
        if (!cond) throw new InvalidOperationException("EditorMultiSelectDropPrefsTests: " + msg);
    }

    private static string Sha256Hex(byte[] bytes) => Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();

    private static byte[] CamhBytes()
    {
        var mesh = new Mesh
        {
            VertexCount = 3,
            IndexCount = 3,
            VertexData = new byte[3 * (int)Mesh.VertexStride],
            IndexData = new byte[3 * 4],
        };
        BinaryPrimitives.WriteUInt32LittleEndian(mesh.IndexData.AsSpan(0), 0);
        BinaryPrimitives.WriteUInt32LittleEndian(mesh.IndexData.AsSpan(4), 1);
        BinaryPrimitives.WriteUInt32LittleEndian(mesh.IndexData.AsSpan(8), 2);
        return mesh.Serialize();
    }

    private static void SetParent(Entity child, Entity parent)
    {
        if (string.IsNullOrEmpty(parent?.Id))
        {
            child.SetRawComponent(SceneParentLinks.ComponentId, null);
            return;
        }
        var comp = SceneParentLinks.CreateOrUpdateParentComponent(child, parent.Id, null);
        child.SetRawComponent(SceneParentLinks.ComponentId, comp);
    }

    private static Entity AddManagedEntity(SceneModel scene, string name, Entity parent = null)
    {
        var e = scene.AddEntity(name);
        if (parent != null) SetParent(e, parent);
        return e;
    }

    private static ReleasedAssetDrop HandshakeDrop(AssetDropSession session, EditorClient client,
        string projectId, string targetId, string ownerRoot, string path, ref long press)
    {
        long p = ++press;
        session.Advance(p, projectId, targetId);
        string gesture = p.ToString(CultureInfo.InvariantCulture);
        string ticket = session.RequestTicket(client, projectId, ownerRoot, path, gesture, null);
        session.RequestTicket(client, projectId, ownerRoot, path, gesture, ticket);
        var drop = session.Advance(-p, projectId, targetId);
        Require(drop != null && drop.Path == path && drop.AssetRoot == ownerRoot,
            $"ticket handshake must release '{path}' with root '{ownerRoot}'");
        return drop;
    }

    private static string WriteUtf8(string path, string text)
    {
        string dir = Path.GetDirectoryName(path);
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        File.WriteAllText(path, text, new UTF8Encoding(false));
        return path;
    }

    public static void Run()
    {
        string scratch = Path.Combine(Path.GetTempPath(), "cascaded-ed10-tests-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(scratch);
        try
        {
            TestDropRouting(scratch);
            TestMultiSelectAndBatch(scratch);
            TestPreferences(scratch);
            TestCameraSpeedPreference();
            Console.WriteLine("PASS: EditorMultiSelectDropPrefsTests (ticket drop routing .scene/obj/mesh/cycle/play/hidden-inspector/field-priority, Ctrl/Shift multi-select, atomic O(k) batch delete/dup/reparent/offset, EditorPreferencesStore debounce/LF/junction/no-prefs, Preview camera speed multiplier)");
        }
        finally
        {
            if (Directory.Exists(scratch)) Directory.Delete(scratch, recursive: true);
        }
    }

    private static void TestDropRouting(string scratch)
    {
        string project = Path.Combine(scratch, "DropProject");
        string assets = Path.Combine(project, "CAAssets");
        string resources = Path.Combine(project, "CAResources");
        Directory.CreateDirectory(Path.Combine(assets, "Scenes"));
        Directory.CreateDirectory(Path.Combine(assets, "Models"));
        Directory.CreateDirectory(Path.Combine(resources, "Models"));

        var tri = CamhBytes();
        string boxMeshRel = "Models/RawBox.mesh";
        string sourcelessMeshRel = "Models/Sourceless.mesh";
        File.WriteAllBytes(Path.Combine(assets, "Models", "RawBox.mesh"), tri);
        File.WriteAllBytes(Path.Combine(assets, "Models", "Sourceless.mesh"), tri);
        File.WriteAllText(Path.Combine(resources, "Models", "RawBox.obj"), "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
        string boxGuid = Guid.NewGuid().ToString("D");
        string sourcelessGuid = Guid.NewGuid().ToString("D");
        var boxEntry = AssetArtifactEntry.Create(boxGuid, boxMeshRel, "Models/RawBox.obj", "builtin.obj", 1, "any",
            Sha256Hex(Encoding.UTF8.GetBytes("obj-src")), string.Empty, Sha256Hex(tri), tri.Length);
        var sourcelessEntry = AssetArtifactEntry.Create(sourcelessGuid, sourcelessMeshRel, "Models/Missing.obj", "builtin.obj", 1, "any",
            Sha256Hex(Encoding.UTF8.GetBytes("missing-src")), string.Empty, Sha256Hex(tri), tri.Length);
        new AssetArtifactManifest(new[] { boxEntry, sourcelessEntry }).Save(project);

        string mainGuid = Guid.NewGuid().ToString("D");
        string subGuid = Guid.NewGuid().ToString("D");
        var sub = SceneModel.Create("Sub");
        sub.AssetGuid = subGuid;
        var subRoot = sub.AddEntity("SubRoot");
        var subChild = AddManagedEntity(sub, "SubChild", subRoot);
        string subPath = Path.Combine(assets, "Scenes", "Sub.scene");
        File.WriteAllBytes(subPath, SceneCodec.Encode(sub));

        string prevAsm = Environment.GetEnvironmentVariable("CASCADED_GAME_ASSEMBLY");
        string prevEditor = Environment.GetEnvironmentVariable("CASCADED_EDITOR");
        string prevProject = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT");
        bool loadedHere = false;
        try
        {
            Environment.SetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT", project);
            if (!GameAssembly.Loaded)
            {
                Environment.SetEnvironmentVariable("CASCADED_EDITOR", "1");
                Environment.SetEnvironmentVariable("CASCADED_GAME_ASSEMBLY", typeof(RecordingScript).Assembly.Location);
                Require(GameAssembly.Load(out string loadReason), "GameAssembly.Load failed: " + loadReason);
                loadedHere = true;
            }

            var mainScene = SceneModel.Create("Main");
            mainScene.AssetGuid = mainGuid;
            var parent = mainScene.AddEntity("Parent");
            var doc = new EditorSceneDocument(mainScene);
            doc.MarkSavedBaselineForTesting();

            const string projectId = "project-identity";
            const string targetId = "assembly:gen0";
            var session = new AssetDropSession();
            var client = new EditorClient();
            long press = 0;

            // 1) .scene dropped on Hierarchy parent row: attach + overrides before snapshot; save/reopen SyncScene keeps parent.
            int beforeCount = doc.Instance.Entities.Count;
            int beforeUndo = doc.UndoCount;
            var sceneDrop = HandshakeDrop(session, client, projectId, targetId, assets, "Scenes/Sub.scene", ref press);
            Require(doc.DropAssetFromBrowser(sceneDrop.AssetRoot, sceneDrop.Path, parent.Id),
                "sub-scene drop on parent failed: " + doc.Error);
            Require(doc.Instance.Entities.Count == beforeCount + 2, "sub-scene must instantiate both source entities");
            Require(doc.UndoCount == beforeUndo + 1, "sub-scene drop must be one undo step");
            Entity instRoot = doc.Instance.Entities.Find(e => e?.SceneInstance != null && e.SceneInstance.SourceEntityId == subRoot.Id);
            Entity instChild = doc.Instance.Entities.Find(e => e?.SceneInstance != null && e.SceneInstance.SourceEntityId == subChild.Id);
            Require(instRoot != null && instChild != null, "instanced entities missing");
            Require(SceneParentLinks.ReadParentId(instRoot) == parent.Id, "dropped sub-scene root must attach to hovered parent");
            Require(SceneParentLinks.ReadParentId(instChild) == instRoot.Id, "instanced child parent must remap to instanced root");
            Require(instRoot.SceneInstance.HasOverride(SceneInstanceOverrides.Component(SceneParentLinks.ComponentId)),
                "attached sub-scene root must carry component:transform.parent override");

            string mainPath = Path.Combine(assets, "Scenes", "Main.scene");
            File.WriteAllBytes(mainPath, SceneCodec.Encode(doc.Instance));
            var reopened = SceneCodec.Load(mainPath);
            var sync = SceneInstancing.SyncScene(reopened, assets, currentScenePath: "Scenes/Main.scene");
            Require(!sync.HasErrors, "SyncScene reported errors: " + string.Join(";", sync.Diagnostics.Select(d => d.Message)));
            var reopenedRoot = reopened.FindEntity(instRoot.Id);
            Require(reopenedRoot != null && SceneParentLinks.ReadParentId(reopenedRoot) == parent.Id,
                "saved/reopened SyncScene must preserve attached parent relation");
            Require(reopenedRoot.SceneInstance.HasOverride(SceneInstanceOverrides.Component(SceneParentLinks.ComponentId)),
                "reopened instance must keep parent override marker");

            string rootId = instRoot.Id;
            Require(doc.Undo() && doc.Instance.Entities.Count == beforeCount && doc.Instance.FindEntity(rootId) == null,
                "single Undo must remove all sub-scene entities");
            Require(doc.Redo() && doc.Instance.Entities.Count == beforeCount + 2, "single Redo must restore sub-scene entities");
            var redoneRoot = doc.Instance.FindEntity(rootId);
            Require(redoneRoot != null && SceneParentLinks.ReadParentId(redoneRoot) == parent.Id,
                "Redo must restore attached parent link");

            // 2) Split-root CAResources/*.obj drop onto SceneView (root) via real ticket with actual owning root.
            int meshBefore = doc.Instance.Entities.Count;
            int meshUndo = doc.UndoCount;
            var objDrop = HandshakeDrop(session, client, projectId, targetId, resources, "Models/RawBox.obj", ref press);
            Require(doc.DropAssetFromBrowser(objDrop.AssetRoot, objDrop.Path, null), "split-root .obj drop failed: " + doc.Error);
            Require(doc.UndoCount == meshUndo + 1, "obj drop must be one undo step");
            Entity objEntity = doc.Instance.Entities[^1];
            Require(objEntity.MeshRenderer != null &&
                    objEntity.MeshRenderer.MeshPath == boxMeshRel &&
                    objEntity.MeshRenderer.MeshGuid == boxGuid,
                $"obj drop must fill MeshPath={boxMeshRel} and MeshGuid={boxGuid}, got path={objEntity.MeshRenderer?.MeshPath} guid={objEntity.MeshRenderer?.MeshGuid}");
            Require(doc.Undo() && doc.Instance.Entities.Count == meshBefore, "obj drop Undo must remove entity");
            Require(doc.Redo() && doc.Instance.Entities.Count == meshBefore + 1 &&
                    doc.Instance.Entities[^1].MeshRenderer?.MeshGuid == boxGuid, "obj drop Redo must restore MeshGuid");

            // 3) Sourceless .mesh drop attached to parent: MeshGuid lookup + attach + Undo/Redo.
            int mesh2Before = doc.Instance.Entities.Count;
            var meshDrop = HandshakeDrop(session, client, projectId, targetId, assets, sourcelessMeshRel, ref press);
            Require(doc.DropAssetFromBrowser(meshDrop.AssetRoot, meshDrop.Path, parent.Id), "sourceless .mesh drop failed: " + doc.Error);
            Entity meshEntity = doc.Instance.Entities[^1];
            Require(meshEntity.MeshRenderer != null &&
                    meshEntity.MeshRenderer.MeshPath == sourcelessMeshRel &&
                    meshEntity.MeshRenderer.MeshGuid == sourcelessGuid,
                $"sourceless .mesh must fill MeshGuid={sourcelessGuid}, got {meshEntity.MeshRenderer?.MeshGuid}");
            Require(SceneParentLinks.ReadParentId(meshEntity) == parent.Id, "mesh drop must attach to target parent");
            Require(doc.Undo() && doc.Instance.Entities.Count == mesh2Before && doc.Redo() &&
                    doc.Instance.Entities.Count == mesh2Before + 1, "mesh drop Undo/Redo must be single-step");

            // 4) Negative drops: unsupported suffix, self-scene cycle, play, pending switch, no scene, bad parent.
            var negScene = SceneModel.Create("Neg");
            string selfGuid = Guid.NewGuid().ToString("D");
            negScene.AssetGuid = selfGuid;
            var negDoc = new EditorSceneDocument(negScene);
            negDoc.MarkSavedBaselineForTesting();
            File.WriteAllText(Path.Combine(assets, "Note.txt"), "not droppable\n");
            bool rejectedTxt = negDoc.DropAssetFromBrowser(assets, "Note.txt", null);
            Require(!rejectedTxt && negDoc.Error.Contains("不支持直接拖放实例化该资产类型"),
                "unsupported suffix must report readable diagnostic: " + negDoc.Error);
            Require(negDoc.Instance.Entities.Count == 0 && negDoc.UndoCount == 0 && !negDoc.Dirty,
                "unsupported suffix must not pollute scene/history/dirty");
            var selfScene = SceneModel.Create("Self");
            selfScene.AssetGuid = selfGuid;
            selfScene.AddEntity("SelfEntity");
            File.WriteAllBytes(Path.Combine(assets, "Scenes", "Self.scene"), SceneCodec.Encode(selfScene));
            bool selfRejected = negDoc.DropAssetFromBrowser(assets, "Scenes/Self.scene", null);
            Require(!selfRejected && negDoc.Instance.Entities.Count == 0 && negDoc.UndoCount == 0 && !negDoc.Dirty,
                "self-scene cycle drop must be rejected with zero pollution: " + negDoc.Error);

            negDoc.StartPlay();
            Require(negDoc.Play.Busy, "StartPlay must set Busy in test");
            bool playRejected = negDoc.DropAssetFromBrowser(assets, "Scenes/Sub.scene", null);
            negDoc.Play.Finish();
            Require(!playRejected && negDoc.Instance.Entities.Count == 0 && negDoc.UndoCount == 0 && !negDoc.Dirty,
                "Play drop must be rejected with zero pollution");

            var pendingDoc = new EditorSceneDocument(SceneModel.Create("Pending"));
            pendingDoc.CreateEmptyEntity("Dirty");
            pendingDoc.RequestOpen(assets, "Scenes/Sub.scene");
            int pendingUndo = pendingDoc.UndoCount;
            int pendingCount = pendingDoc.Instance.Entities.Count;
            bool pendingRejected = pendingDoc.DropAssetFromBrowser(assets, "Scenes/Sub.scene", null);
            Require(pendingDoc.PendingConfirm && !pendingRejected &&
                    pendingDoc.Instance.Entities.Count == pendingCount && pendingDoc.UndoCount == pendingUndo,
                "pending scene-switch confirmation must block drop with zero pollution");

            var emptyDoc = new EditorSceneDocument();
            Require(!emptyDoc.DropAssetFromBrowser(assets, "Scenes/Sub.scene", null), "no-scene drop must be rejected");

            bool missingParentRejected = negDoc.DropAssetFromBrowser(assets, "Scenes/Sub.scene", "missing-parent-id");
            Require(!missingParentRejected && negDoc.Instance.Entities.Count == 0 && negDoc.UndoCount == 0 && !negDoc.Dirty,
                "missing target parent drop must be rejected with zero pollution");

            // 5) Inspector hidden must NOT cancel the cross-panel gesture; hovered ReferenceFields has priority consumption.
            var fields = new ReferenceFields();
            var fieldsClient = new EditorClient();
            fields.Session.Advance(1, projectId, targetId);
            string fTicket = fields.Session.RequestTicket(fieldsClient, projectId, resources, "Models/RawBox.obj", "1", null);
            fields.Session.RequestTicket(fieldsClient, projectId, resources, "Models/RawBox.obj", "1", fTicket);
            Require(fields.Session.Drag.Armed, "ticket confirmation must arm gesture");
            fields.Begin(null, null, null); // simulating hidden Inspector frame reset of field-local state only
            var hiddenDrop = fields.Session.Advance(-1, projectId, targetId);
            Require(hiddenDrop != null && hiddenDrop.Path == "Models/RawBox.obj" && hiddenDrop.AssetRoot == resources,
                "hiding Inspector must not cancel in-flight cross-panel drag");
            Require(fields.ConsumeDropWhenHovered(false) == null && fields.Session.HasPending,
                "non-hovered reference field must not consume pending drop");
            Require(fields.ConsumeDropWhenHovered(true) == "Models/RawBox.obj" && !fields.Session.HasPending,
                "hovered reference field must consume pending drop first");
            Require(!ImGuiEditorShell.RouteReleasedAssetDrop(null, parent.Id, false, true),
                "route must see no drop after field priority consumption");
            Require(!ImGuiEditorShell.RouteReleasedAssetDrop(new ReleasedAssetDrop(assets, "Scenes/Sub.scene"), null, false, false),
                "drop with no hierarchy/sceneview hover target must be ignored");
        }
        finally
        {
            if (loadedHere) GameAssembly.Shutdown();
            Environment.SetEnvironmentVariable("CASCADED_GAME_ASSEMBLY", prevAsm);
            Environment.SetEnvironmentVariable("CASCADED_EDITOR", prevEditor);
            Environment.SetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT", prevProject);
        }
    }

    private static void TestMultiSelectAndBatch(string scratch)
    {
        var scene = SceneModel.Create("Multi");
        var a = scene.AddEntity("A");
        var b = AddManagedEntity(scene, "B", a);
        var c = scene.AddEntity("C");
        var d = AddManagedEntity(scene, "D", c);
        var e = scene.AddEntity("E");
        var f = AddManagedEntity(scene, "F", e);
        var doc = new EditorSceneDocument(scene);
        doc.MarkSavedBaselineForTesting();

        // Ctrl/Shift click state machine over visible rows [A,B,C,D,E,F].
        doc.ApplyHierarchyClick(a.Id, 0);
        Require(doc.Selection == a.Id && doc.SelectedIds.Count == 1 && doc.SelectionAnchor == a.Id, "plain click selects single");
        doc.ApplyHierarchyClick(c.Id, CtrlBit);
        Require(doc.SelectedIds.Count == 2 && doc.Selection == c.Id && doc.SelectionAnchor == c.Id, "Ctrl+Click adds and sets primary");
        doc.ApplyHierarchyClick(c.Id, CtrlBit);
        Require(doc.SelectedIds.Count == 1 && doc.Selection == a.Id, "Ctrl+Click toggles selected item off with primary fallback");
        doc.ApplyHierarchyClick(b.Id, CtrlBit);
        Require(doc.SelectedIds.SequenceEqual(new[] { a.Id, b.Id }) && doc.Selection == b.Id, "Ctrl+Click appends and anchors");
        doc.ApplyHierarchyClick(e.Id, ShiftBit);
        Require(doc.SelectedIds.SequenceEqual(new[] { b.Id, c.Id, d.Id, e.Id }) && doc.Selection == e.Id && doc.SelectionAnchor == b.Id,
            "Shift+Click selects visible range and preserves anchor");
        doc.ApplyHierarchyClick(b.Id, CtrlBit);
        Require(doc.SelectedIds.SequenceEqual(new[] { c.Id, d.Id, e.Id }) && doc.Selection == e.Id,
            "Ctrl+Click removal of non-primary keeps primary");
        doc.ApplyHierarchyClick(e.Id, CtrlBit);
        Require(doc.SelectedIds.SequenceEqual(new[] { c.Id, d.Id }) && doc.Selection == d.Id,
            "Ctrl+Click removal of primary falls back to last selected");

        // Collapsed rows are excluded from Shift range; missing anchor degrades to single.
        doc.SetHierarchyCollapsed(a.Id, true);
        doc.ApplyHierarchyClick(a.Id, 0);
        doc.ApplyHierarchyClick(e.Id, ShiftBit);
        Require(doc.SelectedIds.SequenceEqual(new[] { a.Id, c.Id, d.Id, e.Id }) && !doc.IsSelected(b.Id),
            "Shift range must follow visible ComputeHierarchyDisplayRows order");
        doc.SetHierarchyCollapsed(a.Id, false);
        doc.SetHierarchyCollapsed(e.Id, true);
        doc.ApplyHierarchyClick(e.Id, 0);
        doc.ApplyHierarchyClick(c.Id, ShiftBit);
        Require(doc.SelectedIds.SequenceEqual(new[] { c.Id, d.Id, e.Id }) && doc.Selection == c.Id,
            "Shift with anchor on visible row covers visible range only");
        doc.SetHierarchyCollapsed(e.Id, false);

        // Batch duplicate nested parent+child: deduped top-level subtree cloned once with remapped parent links.
        int dupBeforeCount = doc.Instance.Entities.Count;
        int dupBeforeUndo = doc.UndoCount;
        doc.ApplyHierarchyClick(a.Id, 0);
        doc.ApplyHierarchyClick(b.Id, CtrlBit);
        var topRoots = EditorSceneDocument.GetTopLevelSelectedRoots(doc.Instance, doc.SelectedIds);
        Require(topRoots.SequenceEqual(new[] { a.Id }), "GetTopLevelSelectedRoots must drop selected descendants");
        Require(doc.DuplicateSelectedEntities(), "batch duplicate failed");
        Require(doc.Instance.Entities.Count == dupBeforeCount + 2, "duplicate of selected A+B must clone subtree A,B once");
        Require(doc.UndoCount == dupBeforeUndo + 1, "batch duplicate must be single undo transaction");
        Require(UndoOps(doc) == 2, "batch duplicate ops must be O(k)");
        var clones = doc.Instance.Entities.Skip(dupBeforeCount).ToList();
        Require(clones.Count == 2 && clones[0].Name.Contains("Copy"), "cloned roots mismatch");
        Require(SceneParentLinks.ReadParentId(clones[0]) != a.Id && SceneParentLinks.ReadParentId(clones[1]) == clones[0].Id,
            "cloned subtree parent must remap to cloned parent, not original");
        Require(doc.SelectedIds.Count == 2 && doc.IsSelected(clones[0].Id) && doc.IsSelected(clones[1].Id),
            "selection must switch to new clones");
        Require(doc.Undo() && doc.Instance.Entities.Count == dupBeforeCount, "one Undo must remove all clones");
        Require(doc.Redo() && doc.Instance.Entities.Count == dupBeforeCount + 2, "one Redo must restore clones");

        // Batch delete: parent+child deletion, surviving child dangling parent cleanup, single undo restores order/parents.
        var delScene = SceneModel.Create("DeleteBatch");
        var p = delScene.AddEntity("P");
        var q = AddManagedEntity(delScene, "Q", p);
        var r = AddManagedEntity(delScene, "R", p);
        var s = delScene.AddEntity("S");
        var delDoc = new EditorSceneDocument(delScene);
        delDoc.MarkSavedBaselineForTesting();
        var originalOrder = delScene.Entities.Select(x => x.Id).ToList();
        delDoc.ApplyHierarchyClick(p.Id, 0);
        delDoc.ApplyHierarchyClick(q.Id, CtrlBit);
        Require(delDoc.DeleteSelectedEntities(), "batch delete failed");
        Require(delDoc.Instance.FindEntity(p.Id) == null && delDoc.Instance.FindEntity(q.Id) == null,
            "selected parent and child must be deleted");
        Require(delDoc.Instance.FindEntity(r.Id) != null && SceneParentLinks.ReadParentId(delDoc.Instance.FindEntity(r.Id)) == string.Empty,
            "surviving child R must have dangling parent cleaned");
        Require(delDoc.UndoCount == 1 && UndoOps(delDoc) == 3,
            "batch delete must be one transaction with cleanup + 2 lifecycle ops");
        Require(delDoc.Dirty, "delete should mark dirty");
        Require(delDoc.Undo(), "batch delete Undo failed");
        Require(delDoc.Instance.Entities.Select(x => x.Id).SequenceEqual(originalOrder),
            "single Undo must restore original entity order exactly");
        Require(SceneParentLinks.ReadParentId(delDoc.Instance.FindEntity(q.Id)) == p.Id &&
                SceneParentLinks.ReadParentId(delDoc.Instance.FindEntity(r.Id)) == p.Id,
            "single Undo must restore deleted parent links");
        Require(!delDoc.Dirty, "Undo back to saved baseline must clear Dirty");
        Require(delDoc.Redo() && delDoc.Instance.FindEntity(p.Id) == null &&
                SceneParentLinks.ReadParentId(delDoc.Instance.FindEntity(r.Id)) == string.Empty,
            "batch delete Redo must repeat cleanup atomically");
        Require(delDoc.Undo() && delDoc.Instance.FindEntity(p.Id) != null, "second Undo must restore again");

        // PruneSelection removes dangling IDs after direct mutation/undo.
        delDoc.ApplyHierarchyClick(p.Id, 0);
        delDoc.ApplyHierarchyClick(r.Id, CtrlBit);
        Require(delDoc.DeleteSelectedEntity(), "single delete for prune test failed");
        delDoc.PruneSelection();
        Require(delDoc.SelectedIds.All(id => delDoc.Instance.FindEntity(id) != null), "PruneSelection must remove stale IDs");

        // Batch reparent: legal atomic move + nested dedupe + cycle/shear all-or-nothing rollback.
        var repScene = SceneModel.Create("ReparentBatch");
        var target = repScene.AddEntity("Target");
        var ra = repScene.AddEntity("RA");
        var rb = repScene.AddEntity("RB");
        var rc = AddManagedEntity(repScene, "RC", ra);
        var repDoc = new EditorSceneDocument(repScene);
        repDoc.MarkSavedBaselineForTesting();
        Require(repDoc.ReparentEntities(new[] { ra.Id, rb.Id }, target.Id, keepWorldTransform: false),
            "legal batch reparent failed: " + repDoc.Error);
        Require(SceneParentLinks.ReadParentId(ra) == target.Id && SceneParentLinks.ReadParentId(rb) == target.Id,
            "batch reparent must move all top-level selected entities");
        Require(repDoc.UndoCount == 1 && UndoOps(repDoc) == 2,
            "batch reparent must be one transaction with k ops");
        Require(repDoc.Undo() && SceneParentLinks.ReadParentId(ra) == string.Empty &&
                SceneParentLinks.ReadParentId(rb) == string.Empty, "batch reparent single Undo must restore all");
        Require(repDoc.Redo() && SceneParentLinks.ReadParentId(ra) == target.Id, "batch reparent Redo must reapply");
        Require(repDoc.Undo(), "reset before nested dedupe test");
        Require(repDoc.ReparentEntities(new[] { ra.Id, rc.Id }, target.Id, keepWorldTransform: false),
            "nested batch reparent failed: " + repDoc.Error);
        Require(SceneParentLinks.ReadParentId(ra) == target.Id && SceneParentLinks.ReadParentId(rc) == ra.Id,
            "nested selected child must be deduped and stay under reparented parent");
        Require(repDoc.UndoCount == 1, "nested dedupe reparent must be one step");
        Require(repDoc.Undo(), "undo nested reparent failed");

        // Cycle: target is selected entity / descendant; second valid item must remain untouched.
        var cycDoc = new EditorSceneDocument(repScene);
        cycDoc.MarkSavedBaselineForTesting();
        cycDoc.ApplyHierarchyClick(ra.Id, 0);
        cycDoc.ApplyHierarchyClick(rb.Id, CtrlBit);
        int cycleUndo = cycDoc.UndoCount;
        bool cycleRejected = cycDoc.ReparentEntities(new[] { ra.Id, rb.Id }, rc.Id, keepWorldTransform: false);
        Require(!cycleRejected && SceneParentLinks.ReadParentId(ra) == string.Empty &&
                SceneParentLinks.ReadParentId(rb) == string.Empty && cycDoc.UndoCount == cycleUndo && !cycDoc.Dirty,
            "cycle in one item must reject entire batch with zero mutation");

        // Shear: one item hits non-representable shear; whole batch must roll back/unchanged.
        var shearScene = SceneModel.Create("ReparentShear");
        var shearParent = shearScene.AddEntity("ShearParent");
        shearParent.Transform.Rotation = SceneValues.Vec(0f, 0f, MathF.PI * 0.25f);
        shearParent.Transform.Scale = SceneValues.Vec(2f, 1f, 1f);
        var sa = shearScene.AddEntity("SA");
        sa.Transform.Rotation = SceneValues.Vec(0.2f, 0.3f, 0.1f);
        sa.Transform.Position = SceneValues.Vec(3f, 2f, 1f);
        var sb = shearScene.AddEntity("SB");
        var shearDoc = new EditorSceneDocument(shearScene);
        shearDoc.MarkSavedBaselineForTesting();
        int shearUndo = shearDoc.UndoCount;
        var saPosBefore = sa.Transform.Position;
        bool shearRejected = shearDoc.ReparentEntities(new[] { sa.Id, sb.Id }, shearParent.Id, keepWorldTransform: true);
        Require(!shearRejected, "shear-inducing batch reparent must be rejected");
        Require(SceneParentLinks.ReadParentId(sa) == string.Empty && SceneParentLinks.ReadParentId(sb) == string.Empty &&
                sa.Transform.Position.Equals(saPosBefore) && shearDoc.UndoCount == shearUndo && !shearDoc.Dirty,
            "shear failure must leave whole batch/transforms/history/Dirty untouched");

        // Mixed unchanged + changed batch reparent with a sub-scene instance: unchanged instance root MUST NOT
        // receive a spurious component-removed:transform.parent override or redundant undo op.
        var mixedScene = SceneModel.Create("MixedReparent");
        var subRoot = mixedScene.AddEntity("SubRoot");
        subRoot.SceneInstance = new SceneInstanceLink
        {
            SourceScenePath = "Scenes/Sub.scene",
            InstanceId = "sub-1",
            SourceEntityId = "sub-e1",
        };
        var normalParent = mixedScene.AddEntity("NormalParent");
        var normalChild = mixedScene.AddEntity("NormalChild");
        var mixedSetup = new EditorSceneDocument(mixedScene);
        Require(mixedSetup.ReparentEntity(normalChild.Id, normalParent.Id, keepWorldTransform: false), "setup reparent failed");
        var mixedDoc = new EditorSceneDocument(mixedScene);
        mixedDoc.MarkSavedBaselineForTesting();
        Require(mixedDoc.ReparentEntities(new[] { subRoot.Id, normalChild.Id }, string.Empty, keepWorldTransform: false),
            "mixed batch reparent failed");
        Require(SceneParentLinks.ReadParentId(normalChild) == string.Empty, "changed child should move to root");
        Require(subRoot.SceneInstance.Overrides.Count == 0,
            "unchanged sub-scene root must not receive spurious parent override");
        Require(UndoOps(mixedDoc) == 1, $"only changed entity should emit undo op, got {UndoOps(mixedDoc)}");

        // Batch offset: k TransformDeltaOps in one step, single Undo restores all.
        var offDoc = new EditorSceneDocument(repScene);
        offDoc.MarkSavedBaselineForTesting();
        offDoc.ApplyHierarchyClick(ra.Id, 0);
        offDoc.ApplyHierarchyClick(rb.Id, CtrlBit);
        offDoc.ApplyHierarchyClick(target.Id, CtrlBit);
        var posA0 = ra.Transform.Position;
        var posB0 = rb.Transform.Position;
        var posT0 = target.Transform.Position;
        Require(offDoc.ApplyBatchPositionOffset(1.5f, -2f, 3f), "batch offset failed");
        Require(MathF.Abs(ra.Transform.Position.x - (posA0.x + 1.5f)) < 1e-5f &&
                MathF.Abs(rb.Transform.Position.y - (posB0.y - 2f)) < 1e-5f &&
                MathF.Abs(target.Transform.Position.z - (posT0.z + 3f)) < 1e-5f,
            "batch offset must add delta to every selected entity");
        Require(offDoc.UndoCount == 1 && UndoOps(offDoc) == 3,
            "batch offset must be one transaction with k TransformDeltaOps");
        Require(!offDoc.ApplyBatchPositionOffset(float.NaN, 0f, 0f) && offDoc.UndoCount == 1,
            "non-finite batch offset must be rejected without history");
        Require(offDoc.Undo() && ra.Transform.Position.Equals(posA0) && rb.Transform.Position.Equals(posB0) &&
                target.Transform.Position.Equals(posT0), "single Undo must restore all batch offset positions");

        // Float overflow in any entity must reject atomically with zero partial mutation (JSON save stays valid).
        var ovScene = SceneModel.Create("OffsetOverflow");
        var ov1 = ovScene.AddEntity("OV1");
        ov1.Transform.Position = SceneValues.Vec(1f, 0f, 0f);
        var ov2 = ovScene.AddEntity("OV2");
        ov2.Transform.Position = SceneValues.Vec(3e38f, 0f, 0f);
        var ovDoc = new EditorSceneDocument(ovScene);
        ovDoc.MarkSavedBaselineForTesting();
        ovDoc.ApplyHierarchyClick(ov1.Id, 0);
        ovDoc.ApplyHierarchyClick(ov2.Id, CtrlBit);
        Require(!ovDoc.ApplyBatchPositionOffset(3e38f, 0f, 0f), "overflowing batch offset must be rejected");
        Require(MathF.Abs(ov1.Transform.Position.x - 1f) < 1e-5f && float.IsFinite(ov2.Transform.Position.x) &&
                ovDoc.UndoCount == 0 && !ovDoc.Dirty,
            "overflow rejection must leave all selected entities, undo history, and Dirty untouched");
        _ = SceneCodec.Encode(ovScene);
    }

    private static int UndoOps(EditorSceneDocument doc) =>
        doc.History.LastUndoStep?.Operations.Count ?? -1;

    private static void TestPreferences(string scratch)
    {
        string project = Path.Combine(scratch, "PrefsProject");
        Directory.CreateDirectory(project);
        WriteUtf8(Path.Combine(project, "EditorProject.json"), "{\n  \"schemaVersion\": 2,\n  \"name\": \"PrefsGame\"\n}\n");
        string prefsPath = Path.Combine(project, ".cascaded", "editor_prefs.json");

        // 1) Clean open + unchanged update => dirty-only zero write.
        var store = EditorPreferencesStore.Open(project);
        Require(!store.Disabled && !store.Dirty && string.IsNullOrEmpty(store.LastWarning),
            $"clean prefs load unexpected state: disabled={store.Disabled} dirty={store.Dirty} warn={store.LastWarning}");
        Require(!File.Exists(prefsPath), "open must not create prefs file");
        Require(!store.Update(store.Current.Clone(), nowMs: 1000), "unchanged snapshot must not set dirty");
        Require(!store.Tick(2000) && !File.Exists(prefsPath), "unchanged snapshot must never write");
        Require(store.Flush() && !File.Exists(prefsPath), "unchanged flush must not write");

        // 2) Debounced 500ms atomic write with pure LF and full schema roundtrip.
        var changed = store.Current.Clone();
        changed.SnapEnabled = true;
        changed.SnapPresetIndex = 2;
        changed.SceneCameraSpeed = 2.5f;
        changed.ConsoleShowInfo = false;
        changed.ConsoleShowWarn = false;
        changed.ConsoleShowError = true;
        changed.ConsoleCollapse = false;
        changed.ConsoleFilter = "physics 警告";
        changed.KeepWorldOnReparent = false;
        changed.ShowSceneView = false;
        changed.ShowGameView = true;
        changed.ShowHierarchy = true;
        changed.ShowInspector = false;
        changed.ShowAssetBrowser = false;
        changed.ShowConsole = true;
        Require(store.Update(changed, nowMs: 1000) && store.Dirty, "changed snapshot must mark dirty");
        Require(!File.Exists(prefsPath), "dirty-only must not write immediately");
        Require(!store.Tick(1499) && !File.Exists(prefsPath), "debounce must wait at least 500ms");
        Require(store.Tick(1500) && File.Exists(prefsPath), "tick at +500ms must atomically write prefs");
        Require(!store.Dirty, "successful write must clear dirty");
        byte[] rawBytes = File.ReadAllBytes(prefsPath);
        string rawText = Encoding.UTF8.GetString(rawBytes);
        Require(!rawText.Contains('\r') && rawText.EndsWith("\n", StringComparison.Ordinal),
            "prefs file must be pure LF and end with newline");
        Require(!Directory.EnumerateFiles(Path.Combine(project, ".cascaded"), "*.tmp").Any(), "no .tmp residue allowed");
        using (var parsed = JsonDocument.Parse(rawBytes))
        {
            var root = parsed.RootElement;
            Require(root.GetProperty("schemaVersion").GetInt32() == 1, "schemaVersion must be 1");
            Require(root.GetProperty("snapEnabled").GetBoolean() && root.GetProperty("snapPresetIndex").GetInt32() == 2,
                "snap fields round-trip mismatch");
            Require(Math.Abs(root.GetProperty("sceneCameraSpeed").GetDouble() - 2.5) < 1e-6, "camera speed round-trip mismatch");
            Require(!root.GetProperty("consoleShowInfo").GetBoolean() && !root.GetProperty("consoleShowWarn").GetBoolean() &&
                    root.GetProperty("consoleShowError").GetBoolean() && !root.GetProperty("consoleCollapse").GetBoolean(),
                "console flags round-trip mismatch");
            Require(root.GetProperty("consoleFilter").GetString() == "physics 警告", "console filter round-trip mismatch");
            Require(!root.GetProperty("keepWorldOnReparent").GetBoolean(), "keepWorld round-trip mismatch");
            Require(!root.GetProperty("showSceneView").GetBoolean() && !root.GetProperty("showInspector").GetBoolean() &&
                    !root.GetProperty("showAssetBrowser").GetBoolean() && root.GetProperty("showConsole").GetBoolean(),
                "panel visibility round-trip mismatch");
        }
        var reopened = EditorPreferencesStore.Open(project);
        Require(!reopened.Dirty && string.IsNullOrEmpty(reopened.LastWarning), "reopen should be clean: " + reopened.LastWarning);
        Require(reopened.Current.SnapEnabled && reopened.Current.SnapPresetIndex == 2 &&
                Math.Abs(reopened.Current.SceneCameraSpeed - 2.5f) < 1e-5f &&
                reopened.Current.ConsoleFilter == "physics 警告" && !reopened.Current.KeepWorldOnReparent &&
                !reopened.Current.ShowInspector && !reopened.Current.ShowAssetBrowser,
            "reopened preferences must match persisted values");

        // 3) Corrupt JSON / unsupported schemaVersion => safe defaults + single warning, no auto rewrite.
        string corruptProj = Path.Combine(scratch, "PrefsCorrupt");
        string corruptPath = Path.Combine(corruptProj, ".cascaded", "editor_prefs.json");
        WriteUtf8(corruptPath, "{ not valid json");
        byte[] corruptBefore = File.ReadAllBytes(corruptPath);
        var corrupt = EditorPreferencesStore.Open(corruptProj);
        Require(!string.IsNullOrEmpty(corrupt.LastWarning) && corrupt.Current.SnapPresetIndex == 1 &&
                Math.Abs(corrupt.Current.SceneCameraSpeed - 1.0f) < 1e-5f, "corrupt JSON must degrade to defaults with warning");
        Require(File.ReadAllBytes(corruptPath).SequenceEqual(corruptBefore), "corrupt file must not be rewritten on load");

        string v99Proj = Path.Combine(scratch, "PrefsV99");
        WriteUtf8(Path.Combine(v99Proj, ".cascaded", "editor_prefs.json"),
            "{\"schemaVersion\":99,\"snapEnabled\":true,\"sceneCameraSpeed\":5}\n");
        var v99 = EditorPreferencesStore.Open(v99Proj);
        Require(!string.IsNullOrEmpty(v99.LastWarning) && !v99.Current.SnapEnabled &&
                Math.Abs(v99.Current.SceneCameraSpeed - 1.0f) < 1e-5f, "unsupported schemaVersion must fall back to defaults + warning");

        // 4) Out-of-range values are clamped/defaulted with warning; valid fields preserved.
        string clampProj = Path.Combine(scratch, "PrefsClamp");
        WriteUtf8(Path.Combine(clampProj, ".cascaded", "editor_prefs.json"),
            "{\"schemaVersion\":1,\"snapEnabled\":true,\"snapPresetIndex\":-1,\"sceneCameraSpeed\":999," +
            "\"consoleShowWarn\":false,\"consoleFilter\":\"keep\",\"showConsole\":false}\n");
        var clamped = EditorPreferencesStore.Open(clampProj);
        Require(!string.IsNullOrEmpty(clamped.LastWarning), "out-of-range prefs must record warning");
        Require(clamped.Current.SnapPresetIndex == 0 && Math.Abs(clamped.Current.SceneCameraSpeed - 20.0f) < 1e-5f,
            $"out-of-range values must clamp: preset={clamped.Current.SnapPresetIndex} speed={clamped.Current.SceneCameraSpeed}");
        Require(clamped.Current.SnapEnabled && !clamped.Current.ConsoleShowWarn &&
                clamped.Current.ConsoleFilter == "keep" && !clamped.Current.ShowConsole,
            "valid fields must be preserved when another field is out of range");

        // 5) Windows junction targeting .cascaded must be refused without touching target.
        if (OperatingSystem.IsWindows())
        {
            string junctionProj = Path.Combine(scratch, "PrefsJunctionProj");
            string targetDir = Path.Combine(scratch, "PrefsJunctionTarget");
            Directory.CreateDirectory(junctionProj);
            Directory.CreateDirectory(targetDir);
            string junctionPath = Path.Combine(junctionProj, ".cascaded");
            var psi = new System.Diagnostics.ProcessStartInfo("cmd.exe")
            {
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
            };
            psi.ArgumentList.Add("/c");
            psi.ArgumentList.Add("mklink");
            psi.ArgumentList.Add("/J");
            psi.ArgumentList.Add(junctionPath);
            psi.ArgumentList.Add(targetDir);
            using (var proc = System.Diagnostics.Process.Start(psi))
            {
                Require(proc != null && proc.WaitForExit(10000) && proc.ExitCode == 0 && Directory.Exists(junctionPath),
                    "failed to create junction for prefs guard test");
            }
            try
            {
                var junctionStore = EditorPreferencesStore.Open(junctionProj);
                Require(!string.IsNullOrEmpty(junctionStore.LastWarning), "junction prefs path must warn on load");
                var junctionData = junctionStore.Current.Clone();
                junctionData.SnapEnabled = true;
                junctionStore.Update(junctionData, nowMs: 0);
                Require(!junctionStore.Flush(), "junction prefs path must refuse writes");
                Require(!File.Exists(Path.Combine(targetDir, "editor_prefs.json")),
                    "junction target must never receive editor_prefs.json");
                Require(Directory.GetFileSystemEntries(targetDir).Length == 0, "junction target must remain untouched");
            }
            finally
            {
                var rmdir = new System.Diagnostics.ProcessStartInfo("cmd.exe")
                {
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                };
                rmdir.ArgumentList.Add("/c");
                rmdir.ArgumentList.Add("rmdir");
                rmdir.ArgumentList.Add(junctionPath);
                using var proc = System.Diagnostics.Process.Start(rmdir);
                proc?.WaitForExit(10000);
            }
        }

        // 6) CASCADED_EDITOR_NO_PREFS=1 isolates both loading and writing.
        string noPrefsProj = Path.Combine(scratch, "PrefsIsolated");
        Directory.CreateDirectory(noPrefsProj);
        string isolatedPath = Path.Combine(noPrefsProj, ".cascaded", "editor_prefs.json");
        WriteUtf8(isolatedPath, "{\"schemaVersion\":1,\"snapEnabled\":true,\"sceneCameraSpeed\":7}\n");
        byte[] isolatedBefore = File.ReadAllBytes(isolatedPath);
        string prevNoPrefs = Environment.GetEnvironmentVariable(EditorPreferencesStore.NoPrefsVariable);
        try
        {
            Environment.SetEnvironmentVariable(EditorPreferencesStore.NoPrefsVariable, "1");
            var isolated = EditorPreferencesStore.Open(noPrefsProj);
            Require(isolated.Disabled && !isolated.Current.SnapEnabled &&
                    Math.Abs(isolated.Current.SceneCameraSpeed - 1.0f) < 1e-5f, "NO_PREFS must skip loading and use defaults");
            var isolatedData = isolated.Current.Clone();
            isolatedData.ConsoleFilter = "changed";
            Require(!isolated.Update(isolatedData, nowMs: 0), "NO_PREFS update must not dirty");
            Require(!isolated.Tick(10000) && !isolated.Flush(), "NO_PREFS must never write");
            Require(File.ReadAllBytes(isolatedPath).SequenceEqual(isolatedBefore), "NO_PREFS must not modify existing prefs file");
        }
        finally
        {
            Environment.SetEnvironmentVariable(EditorPreferencesStore.NoPrefsVariable, prevNoPrefs);
        }

        // 7) CAResources/CAAssets roots are rejected as preference destinations.
        string assetsRoot = Path.Combine(project, "CAAssets");
        Directory.CreateDirectory(assetsRoot);
        var badRoot = EditorPreferencesStore.Open(assetsRoot);
        Require(!string.IsNullOrEmpty(badRoot.LastWarning), "CAAssets root must be refused for prefs");
        Require(!Directory.Exists(Path.Combine(assetsRoot, ".cascaded")), "CAAssets must never contain .cascaded prefs dir");

        // 8) Ancestor junction above projectRoot must also be refused with zero writes into junction target.
        if (OperatingSystem.IsWindows())
        {
            string ancTarget = Path.Combine(scratch, "PrefAncTarget");
            string ancSub = Path.Combine(ancTarget, "SubProj");
            Directory.CreateDirectory(ancSub);
            string ancJunction = Path.Combine(scratch, "PrefAncJunction");
            var mkAnc = new System.Diagnostics.ProcessStartInfo
            {
                FileName = "cmd.exe",
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
            };
            mkAnc.ArgumentList.Add("/c");
            mkAnc.ArgumentList.Add("mklink");
            mkAnc.ArgumentList.Add("/J");
            mkAnc.ArgumentList.Add(ancJunction);
            mkAnc.ArgumentList.Add(ancTarget);
            using (var proc = System.Diagnostics.Process.Start(mkAnc)) proc?.WaitForExit(10000);
            try
            {
                string viaAnc = Path.Combine(ancJunction, "SubProj");
                var ancStore = EditorPreferencesStore.Open(viaAnc);
                Require(!string.IsNullOrEmpty(ancStore.LastWarning), "ancestor junction project must emit warning");
                var ancEdit = ancStore.Current.Clone();
                ancEdit.SnapEnabled = true;
                ancStore.Update(ancEdit, nowMs: 0);
                Require(!ancStore.Flush(), "ancestor junction project must refuse write");
                Require(!File.Exists(Path.Combine(ancSub, ".cascaded", "editor_prefs.json")),
                    "ancestor junction target must remain untouched");
            }
            finally
            {
                var rmAnc = new System.Diagnostics.ProcessStartInfo
                {
                    FileName = "cmd.exe",
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                };
                rmAnc.ArgumentList.Add("/c");
                rmAnc.ArgumentList.Add("rmdir");
                rmAnc.ArgumentList.Add(ancJunction);
                using var proc = System.Diagnostics.Process.Start(rmAnc);
                proc?.WaitForExit(10000);
            }
        }
    }

    private static void TestCameraSpeedPreference()
    {
        Require(MathF.Abs(ViewportNavigation.NormalizeCameraSpeed(2.5f) - 2.5f) < 1e-5f, "valid speed must pass through");
        Require(MathF.Abs(ViewportNavigation.NormalizeCameraSpeed(0.1f) - 0.25f) < 1e-5f, "speed below range clamps to 0.25");
        Require(MathF.Abs(ViewportNavigation.NormalizeCameraSpeed(999f) - 20.0f) < 1e-5f, "speed above range clamps to 20");
        Require(MathF.Abs(ViewportNavigation.NormalizeCameraSpeed(float.NaN) - 1.0f) < 1e-5f, "NaN speed falls back to 1.0");
        Require(MathF.Abs(ViewportNavigation.CameraSpeedFor(ViewportPurpose.Preview, 2.5f) - 2.5f) < 1e-5f,
            "Preview viewport must honor camera speed preference");
        Require(MathF.Abs(ViewportNavigation.CameraSpeedFor(ViewportPurpose.Game, 2.5f) - 1.0f) < 1e-5f,
            "Game viewport must never inherit editor camera speed");
        var nav = new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, 10f, 10f, ViewportNavFlags.None, 2.5f);
        Require(MathF.Abs(nav.CameraSpeed - 2.5f) < 1e-5f, "ViewportNavigation must carry CameraSpeed field");

        var bounds = new Bounds3D(new Vector3(-1f, -1f, -1f), new Vector3(1f, 1f, 1f));
        var baseline = new SceneViewCamera3D();
        baseline.Frame(bounds, 1f, resetOrientation: true);
        var fast = new SceneViewCamera3D();
        fast.Frame(bounds, 1f, resetOrientation: true);
        var input = new CameraNavigationInput(
            0f, 0f,
            0f, 0f,
            0f, 0f,
            0f,
            0f, 0f, 1f,
            0.1f,
            true, false, false, false,
            1.0f);
        var baselineStart = baseline.Center;
        baseline.Navigate(input, 720);
        float baselineDistance = (baseline.Center - baselineStart).Length();
        Require(baselineDistance > 0.01f, "baseline camera forward navigation must move camera");
        var fastInput = input with { SpeedMultiplier = 2.5f };
        var fastStart = fast.Center;
        fast.Navigate(fastInput, 720);
        float fastDistance = (fast.Center - fastStart).Length();
        float ratio = fastDistance / baselineDistance;
        Require(MathF.Abs(ratio - 2.5f) < 0.05f,
            $"Preview camera speed multiplier must scale final translation speed by 2.5x (ratio={ratio:F4})");
    }
}
