using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

internal static class SceneInstancingTests
{
    private static void Check(bool ok, string message)
    {
        if (!ok) throw new InvalidOperationException("SceneInstancingTests: " + message);
    }

    private static string TempRoot()
    {
        string dir = Path.Combine(Path.GetTempPath(), "cascaded-scene-inst-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        return dir;
    }

    private static SceneComponentData RawComponent(string id, string json, int version = 1)
    {
        using var doc = JsonDocument.Parse(json);
        return new SceneComponentData(id, version, doc.RootElement);
    }

    private static Entity MakeMeshEntity(string name, float r, float g, float b, float x = 0, float y = 0, float z = 0)
    {
        var e = Entity.Create(name);
        e.Transform.Position = SceneValues.Vec(x, y, z);
        e.MeshRenderer = new MeshRenderer
        {
            ShaderPath = "Shaders/Basic",
            Color = SceneValues.Vec(r, g, b),
            Vertices = new[] { 0f, 0f, 0f, 1f, 0f, 0f, 0f, 1f, 0f }
        };
        return e;
    }

    internal static void Run()
    {
        TestMultiEntityInstantiationAndInternalRemapping();
        TestThreeLevelRecursiveNestingAndCycleRejection();
        TestThreeLevelApplyToSourceAndDiamondDag();
        TestOverridesMoveTrackingApplyRevertAndUnpack();
        TestExtractSubSceneAndMissingSourceGracefulPreservation();
        TestSceneCodecV5AndBackwardCompatibility();
        Console.WriteLine("PASS: SceneInstancingTests (unified .scene instancing, remapping, 3-level nesting, cycle guards, overrides, move tracking, apply/revert/unpack, missing source, v1-v5 compat)");
    }

    private static void TestMultiEntityInstantiationAndInternalRemapping()
    {
        string root = TempRoot();
        try
        {
            // Build multi-entity Prefabs/Crate.scene with CrateRoot + CrateLid (generic parent ref + external ref)
            string externalEntityId = Guid.NewGuid().ToString("D");
            var crate = SceneModel.Create("Crate");
            crate.AssetGuid = AssetMeta.NewGuid();
            var crateRoot = MakeMeshEntity("CrateRoot", 0.8f, 0.4f, 0.1f, 0, 0, 0);
            var crateLid = MakeMeshEntity("CrateLid", 0.9f, 0.6f, 0.2f, 0, 1, 0);
            crateLid.InitializeComponents(new[]
            {
                RawComponent("transform.parent", $"{{\"parentId\":\"{crateRoot.Id}\",\"externalTarget\":\"{externalEntityId}\"}}")
            });
            crate.Entities.Add(crateRoot);
            crate.Entities.Add(crateLid);

            Directory.CreateDirectory(Path.Combine(root, "Prefabs"));
            SceneCodec.Save(crate, Path.Combine(root, "Prefabs", "Crate.scene"));

            var level = SceneModel.Create("Level");
            level.AssetGuid = AssetMeta.NewGuid();

            var instA = SceneInstancing.Instantiate(level, crate, "Prefabs/Crate.scene", SceneValues.Vec(0, 0, 0), root, null, "Scenes/Level.scene");
            var instB = SceneInstancing.Instantiate(level, crate, "Prefabs/Crate.scene", SceneValues.Vec(5, 0, 0), root, null, "Scenes/Level.scene");

            Check(instA.Count == 2 && instB.Count == 2 && level.Entities.Count == 4, "Expected 2+2 instantiated entities");
            var allIds = new HashSet<string>(level.Entities.Select(e => e.Id), StringComparer.Ordinal);
            Check(allIds.Count == 4, "All instantiated entities must have distinct runtime IDs");
            Check(!allIds.Contains(crateRoot.Id) && !allIds.Contains(crateLid.Id), "Runtime IDs must not reuse source IDs");

            var rootA = instA[0];
            var lidA = instA[1];
            var rootB = instB[0];
            var lidB = instB[1];

            Check(rootA.SceneInstance != null && lidA.SceneInstance != null, "Instance A must carry SceneInstanceLink");
            Check(rootA.SceneInstance.InstanceId == lidA.SceneInstance.InstanceId, "Members of instance A must share InstanceId");
            Check(rootB.SceneInstance.InstanceId == lidB.SceneInstance.InstanceId, "Members of instance B must share InstanceId");
            Check(rootA.SceneInstance.InstanceId != rootB.SceneInstance.InstanceId, "Instance A and B must have distinct InstanceIds");

            // Check generic JSON internal reference remapping + external ref preservation
            var parentA = lidA.FindComponent("transform.parent").Data.GetProperty("parentId").GetString();
            var extA = lidA.FindComponent("transform.parent").Data.GetProperty("externalTarget").GetString();
            var parentB = lidB.FindComponent("transform.parent").Data.GetProperty("parentId").GetString();
            var extB = lidB.FindComponent("transform.parent").Data.GetProperty("externalTarget").GetString();
            Check(parentA == rootA.Id, $"Instance A lid parentId expected {rootA.Id}, got {parentA}");
            Check(parentB == rootB.Id, $"Instance B lid parentId expected {rootB.Id}, got {parentB}");
            Check(extA == externalEntityId && extB == externalEntityId, "External entity references must remain untouched");

            // Check default transform.position override on top-level roots only
            Check(rootA.SceneInstance.HasOverride(SceneInstanceOverrides.TransformPosition), "Root A must default-override transform.position");
            Check(!lidA.SceneInstance.HasOverride(SceneInstanceOverrides.TransformPosition), "Child lid A must not default-override transform.position");
            Check(rootA.Transform.Position.x == 0f && rootB.Transform.Position.x == 5f, "Root offsets must be applied independently");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestThreeLevelRecursiveNestingAndCycleRejection()
    {
        string root = TempRoot();
        try
        {
            Directory.CreateDirectory(Path.Combine(root, "Prefabs"));
            Directory.CreateDirectory(Path.Combine(root, "Scenes"));

            // Level 1: Crate.scene
            var crate = SceneModel.Create("Crate");
            crate.AssetGuid = AssetMeta.NewGuid();
            var crateBody = MakeMeshEntity("CrateBody", 1f, 0f, 0f);
            crate.Entities.Add(crateBody);
            string crateFile = Path.Combine(root, "Prefabs", "Crate.scene");
            SceneCodec.Save(crate, crateFile);

            // Level 2: Room.scene instantiates Crate.scene
            var room = SceneModel.Create("Room");
            room.AssetGuid = AssetMeta.NewGuid();
            var roomCrate = SceneInstancing.Instantiate(room, crate, "Prefabs/Crate.scene", SceneValues.Vec(2, 0, 0), root, null, "Prefabs/Room.scene");
            Check(roomCrate.Count == 1, "Room should instantiate 1 crate");
            string roomFile = Path.Combine(root, "Prefabs", "Room.scene");
            SceneCodec.Save(room, roomFile);

            // Level 3: Level.scene instantiates Room.scene
            var level = SceneModel.Create("Level");
            level.AssetGuid = AssetMeta.NewGuid();
            var levelRoom = SceneInstancing.Instantiate(level, room, "Prefabs/Room.scene", SceneValues.Vec(10, 0, 0), root, null, "Scenes/Level.scene");
            Check(levelRoom.Count == 1, "Level should instantiate 1 room entity");
            Check(levelRoom[0].MeshRenderer.Color.x == 1f && levelRoom[0].MeshRenderer.Color.z == 0f, "Initial 3-level color mismatch");

            // Modify Crate.scene color (red -> blue) without editing Room.scene on disk, then sync Level.scene!
            crateBody.MeshRenderer.Color = SceneValues.Vec(0f, 0f, 1f);
            SceneCodec.Save(crate, crateFile);

            var sync = SceneInstancing.SyncScene(level, root, null, "Scenes/Level.scene");
            Check(!sync.HasErrors && sync.UpdatedEntities == 1, $"3-level sync failed: errors={sync.HasErrors}, updated={sync.UpdatedEntities}");
            Check(levelRoom[0].MeshRenderer.Color.x == 0f && levelRoom[0].MeshRenderer.Color.z == 1f,
                "3-level recursive sync must propagate Crate.scene change through Room.scene to Level.scene");

            // Idempotency check: second sync updates 0 entities
            var sync2 = SceneInstancing.SyncScene(level, root, null, "Scenes/Level.scene");
            Check(sync2.UpdatedEntities == 0 && sync2.UpdatedFields == 0, "SyncScene must be idempotent");

            // Direct self-nesting rejection (A -> A)
            bool directBlocked = false;
            try
            {
                SceneInstancing.Instantiate(crate, crate, "Prefabs/Crate.scene", null, root, null, "Prefabs/Crate.scene");
            }
            catch (InvalidOperationException ex) when (ex.Message.Contains("循环"))
            {
                directBlocked = true;
            }
            Check(directBlocked, "Direct self-nesting A -> A must be rejected");

            // Indirect cycle rejection (CycleA -> CycleB -> CycleA)
            var cycleA = SceneModel.Create("CycleA");
            cycleA.AssetGuid = AssetMeta.NewGuid();
            cycleA.Entities.Add(MakeMeshEntity("AEntity", 1, 1, 1));
            string cycleAFile = Path.Combine(root, "Prefabs", "CycleA.scene");
            SceneCodec.Save(cycleA, cycleAFile);

            var cycleB = SceneModel.Create("CycleB");
            cycleB.AssetGuid = AssetMeta.NewGuid();
            SceneInstancing.Instantiate(cycleB, cycleA, "Prefabs/CycleA.scene", null, root, null, "Prefabs/CycleB.scene");
            string cycleBFile = Path.Combine(root, "Prefabs", "CycleB.scene");
            SceneCodec.Save(cycleB, cycleBFile);

            int countBefore = cycleA.Entities.Count;
            bool indirectBlocked = false;
            try
            {
                SceneInstancing.Instantiate(cycleA, cycleB, "Prefabs/CycleB.scene", null, root, null, "Prefabs/CycleA.scene");
            }
            catch (InvalidOperationException ex) when (ex.Message.Contains("循环"))
            {
                indirectBlocked = true;
            }
            Check(indirectBlocked && cycleA.Entities.Count == countBefore,
                "Indirect cycle CycleA -> CycleB -> CycleA must be rejected without mutating CycleA");

            // SyncScene on a hand-crafted cyclic file must report CycleDetected and preserve entities without hanging
            var forcedCycle = SceneModel.Create("CycleA");
            forcedCycle.AssetGuid = cycleA.AssetGuid;
            var cyclicEnt = MakeMeshEntity("SelfRef", 0.5f, 0.5f, 0.5f);
            cyclicEnt.SceneInstance = new SceneInstanceLink
            {
                SourceSceneGuid = cycleB.AssetGuid,
                SourceScenePath = "Prefabs/CycleB.scene",
                InstanceId = AssetMeta.NewGuid(),
                SourceEntityId = cycleB.Entities[0].Id
            };
            forcedCycle.Entities.Add(cyclicEnt);
            var cycleSync = SceneInstancing.SyncScene(forcedCycle, root, null, "Prefabs/CycleA.scene");
            Check(cycleSync.Diagnostics.Exists(d => d.Kind == SceneSyncDiagnosticKind.CycleDetected),
                "SyncScene must emit CycleDetected diagnostic on cyclic graph");
            Check(forcedCycle.Entities.Count == 1, "Cyclic SyncScene must preserve existing entities");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestThreeLevelApplyToSourceAndDiamondDag()
    {
        string root = TempRoot();
        try
        {
            Directory.CreateDirectory(Path.Combine(root, "Prefabs"));
            Directory.CreateDirectory(Path.Combine(root, "Scenes"));

            var crate = SceneModel.Create("Crate");
            crate.AssetGuid = AssetMeta.NewGuid();
            var crateBody = MakeMeshEntity("CrateBody", 1f, 0f, 0f);
            crate.Entities.Add(crateBody);
            string crateFile = Path.Combine(root, "Prefabs", "Crate.scene");
            SceneCodec.Save(crate, crateFile);

            // RoomA & RoomB both instantiate Crate (Diamond DAG)
            var roomA = SceneModel.Create("RoomA");
            roomA.AssetGuid = AssetMeta.NewGuid();
            SceneInstancing.Instantiate(roomA, crate, "Prefabs/Crate.scene", SceneValues.Vec(1, 0, 0), root, null, "Prefabs/RoomA.scene");
            string roomAFile = Path.Combine(root, "Prefabs", "RoomA.scene");
            SceneCodec.Save(roomA, roomAFile);

            var roomB = SceneModel.Create("RoomB");
            roomB.AssetGuid = AssetMeta.NewGuid();
            SceneInstancing.Instantiate(roomB, crate, "Prefabs/Crate.scene", SceneValues.Vec(2, 0, 0), root, null, "Prefabs/RoomB.scene");
            string roomBFile = Path.Combine(root, "Prefabs", "RoomB.scene");
            SceneCodec.Save(roomB, roomBFile);

            var level = SceneModel.Create("DiamondLevel");
            level.AssetGuid = AssetMeta.NewGuid();
            var instA = SceneInstancing.Instantiate(level, roomA, "Prefabs/RoomA.scene", SceneValues.Vec(0, 0, 0), root, null, "Scenes/DiamondLevel.scene")[0];
            var instB = SceneInstancing.Instantiate(level, roomB, "Prefabs/RoomB.scene", SceneValues.Vec(5, 0, 0), root, null, "Scenes/DiamondLevel.scene")[0];

            // Mutate Crate.scene -> Diamond DAG sync must succeed with 0 cycle errors and update both branches
            crateBody.MeshRenderer.Color = SceneValues.Vec(0f, 1f, 0f);
            SceneCodec.Save(crate, crateFile);
            var diamondSync = SceneInstancing.SyncScene(level, root, null, "Scenes/DiamondLevel.scene");
            Check(!diamondSync.HasErrors && instA.MeshRenderer.Color.y == 1f && instB.MeshRenderer.Color.y == 1f,
                "Diamond DAG must not false-positive as cycle and must sync both branches");

            // Regression (3-level ApplyToSourceScene): Override Scale=3 on Level -> Apply back to RoomA ->
            // RoomA must mark transform.scale override so trailing SyncScene does NOT reset Level back to Scale=1!
            instA.Transform.Scale = SceneValues.Vec(3f, 3f, 3f);
            SceneInstancing.MarkOverride(instA, SceneInstanceOverrides.TransformScale);
            var applyRes = SceneInstancing.ApplyToSourceScene(level, instA.SceneInstance.InstanceId, root, applyRootPosition: false, currentScenePath: "Scenes/DiamondLevel.scene");
            Check(!applyRes.HasErrors, "3-level ApplyToSourceScene must succeed");
            var reloadedRoomA = SceneCodec.Load(roomAFile);
            Check(reloadedRoomA.Entities[0].SceneInstance.HasOverride(SceneInstanceOverrides.TransformScale),
                "Intermediate RoomA entity must record transform.scale override after ApplyToSourceScene");
            Check(reloadedRoomA.Entities[0].Transform.Scale.x == 3f, "RoomA on disk must hold Scale=3");
            Check(instA.Transform.Scale.x == 3f, "Level instance Scale must stay 3 after 3-level ApplyToSourceScene + SyncScene");
            Check(instB.Transform.Scale.x == 1f, "Unrelated RoomB branch Scale must stay 1");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestOverridesMoveTrackingApplyRevertAndUnpack()
    {
        string root = TempRoot();
        try
        {
            Directory.CreateDirectory(Path.Combine(root, "Prefabs"));
            Directory.CreateDirectory(Path.Combine(root, "Templates"));

            var crate = SceneModel.Create("Crate");
            crate.AssetGuid = AssetMeta.NewGuid();
            var crateRoot = MakeMeshEntity("Crate", 0.2f, 0.2f, 0.2f);
            crateRoot.InitializeComponents(new[] { RawComponent("game.tag", "{\"tag\":\"wood\"}") });
            crate.Entities.Add(crateRoot);
            SceneCodec.Save(crate, Path.Combine(root, "Prefabs", "Crate.scene"));

            var level = SceneModel.Create("Level");
            level.AssetGuid = AssetMeta.NewGuid();
            var instA = SceneInstancing.Instantiate(level, crate, "Prefabs/Crate.scene", SceneValues.Vec(1, 0, 0), root)[0];
            var instB = SceneInstancing.Instantiate(level, crate, "Prefabs/Crate.scene", SceneValues.Vec(8, 0, 0), root)[0];

            // Override Scale on A
            instA.Transform.Scale = SceneValues.Vec(2, 2, 2);
            SceneInstancing.MarkOverride(instA, SceneInstanceOverrides.TransformScale);

            // Move & rename Prefabs/Crate.scene -> Templates/Box.scene via 3D-08 MoveEntry & RenameEntry
            string moved = AssetDatabase.MoveEntry(root, "Prefabs/Crate.scene", "Templates", null);
            string renamed = AssetDatabase.RenameEntry(root, moved, "Box.scene", null);
            Check(renamed == "Templates/Box.scene", $"Expected Templates/Box.scene, got {renamed}");

            // Modify source template color at new location
            string boxFullPath = Path.Combine(root, "Templates", "Box.scene");
            var loadedBox = SceneCodec.Load(boxFullPath);
            loadedBox.Entities[0].MeshRenderer.Color = SceneValues.Vec(0.1f, 0.9f, 0.3f);
            SceneCodec.Save(loadedBox, boxFullPath);

            // Sync level: GUID tracking must resolve Templates/Box.scene, update Color on A & B, preserve A.Scale & A/B positions
            var sync = SceneInstancing.SyncScene(level, root);
            Check(!sync.HasErrors && sync.ResolvedSources == 2, $"Move-tracked sync failed: resolved={sync.ResolvedSources}");
            Check(instA.SceneInstance.SourceScenePath == "Templates/Box.scene", "Instance A source path should refresh to Templates/Box.scene");
            Check(instA.MeshRenderer.Color.y == 0.9f && instB.MeshRenderer.Color.y == 0.9f, "Color update must propagate to both A and B");
            Check(instA.Transform.Scale.x == 2f && instB.Transform.Scale.x == 1f, "Instance A scale override must be preserved");
            Check(instA.Transform.Position.x == 1f && instB.Transform.Position.x == 8f, "Instance A & B positions must remain independent");

            // Apply A's Scale override back to source Templates/Box.scene -> B must receive Scale=2 while keeping B.Position=8
            var applyRes = SceneInstancing.ApplyToSourceScene(level, instA.SceneInstance.InstanceId, root, applyRootPosition: false);
            Check(!applyRes.HasErrors, "ApplyToSourceScene must succeed");
            Check(!instA.SceneInstance.HasOverride(SceneInstanceOverrides.TransformScale), "Applied scale override should clear on A");
            Check(instA.SceneInstance.HasOverride(SceneInstanceOverrides.TransformPosition), "Root position override should remain on A");
            Check(instB.Transform.Scale.x == 2f && instB.Transform.Position.x == 8f, "Sibling instance B must inherit applied scale without losing position");

            // Override Rotation on A, then RevertAllOverrides -> Rotation returns to 0 while Position stays 1
            instA.Transform.Rotation = SceneValues.Vec(0, 1.5f, 0);
            SceneInstancing.MarkOverride(instA, SceneInstanceOverrides.TransformRotation);
            SceneInstancing.RevertAllOverrides(level, instA.SceneInstance.InstanceId, root, keepRootPosition: true);
            Check(instA.Transform.Rotation.y == 0f && instA.Transform.Position.x == 1f,
                "RevertAllOverrides must restore non-position fields while preserving root position");

            // Unpack B -> B becomes plain entity and no longer tracks source edits
            int unpacked = SceneInstancing.UnpackInstance(level, instB.SceneInstance.InstanceId);
            Check(unpacked == 1 && instB.SceneInstance == null, "UnpackInstance must clear SceneInstance");
            var loadedBox2 = SceneCodec.Load(boxFullPath);
            loadedBox2.Entities[0].MeshRenderer.Color = SceneValues.Vec(0.7f, 0.7f, 0.7f);
            SceneCodec.Save(loadedBox2, boxFullPath);
            SceneInstancing.SyncScene(level, root);
            Check(instA.MeshRenderer.Color.x == 0.7f, "Linked instance A must receive new color");
            Check(instB.MeshRenderer.Color.y == 0.9f, "Unpacked entity B must NOT change when template changes");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestExtractSubSceneAndMissingSourceGracefulPreservation()
    {
        string root = TempRoot();
        try
        {
            var scene = SceneModel.Create("Stage");
            scene.AssetGuid = AssetMeta.NewGuid();
            var parent = MakeMeshEntity("Tower", 0.5f, 0.5f, 0.5f, 3, 0, 0);
            var child = MakeMeshEntity("Roof", 0.9f, 0.1f, 0.1f, 0, 2, 0);
            child.InitializeComponents(new[] { RawComponent("transform.parent", $"{{\"parentId\":\"{parent.Id}\"}}") });
            var unrelated = MakeMeshEntity("Ground", 0.2f, 0.8f, 0.2f, 0, -1, 0);
            scene.Entities.Add(parent);
            scene.Entities.Add(child);
            scene.Entities.Add(unrelated);

            // Extract selecting ONLY parent -> transitively includes child via generic component reference, excludes unrelated
            var extracted = SceneInstancing.ExtractSubScene(
                scene,
                new[] { parent.Id },
                sceneName: "Tower",
                linkSourceEntities: true,
                savedRelativePath: "Prefabs/Tower.scene");

            Check(extracted.Entities.Count == 2, $"Expected 2 extracted entities (Tower + Roof), got {extracted.Entities.Count}");
            Check(!string.IsNullOrEmpty(extracted.AssetGuid), "Extracted sub-scene must have valid AssetGuid");
            Check(parent.SceneInstance != null && child.SceneInstance != null && unrelated.SceneInstance == null,
                "Only extracted entities should be linked");
            Check(parent.SceneInstance.InstanceId == child.SceneInstance.InstanceId, "Linked parent+child must share InstanceId");

            Directory.CreateDirectory(Path.Combine(root, "Prefabs"));
            string towerPath = Path.Combine(root, "Prefabs", "Tower.scene");
            SceneCodec.Save(extracted, towerPath);

            // Delete source file -> SyncScene must preserve all entities and report MissingSource diagnostic
            File.Delete(towerPath);
            var sync = SceneInstancing.SyncScene(scene, root);
            Check(sync.HasErrors && sync.Diagnostics.Exists(d => d.Kind == SceneSyncDiagnosticKind.MissingSource),
                "Deleted source sub-scene must produce MissingSource diagnostic");
            Check(scene.Entities.Count == 3 && parent.MeshRenderer != null && child.MeshRenderer != null,
                "Missing source must preserve all existing entities intact");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestSceneCodecV5AndBackwardCompatibility()
    {
        string root = TempRoot();
        try
        {
            // Legacy v1 scene (no v5 fields) must still write formatVersion == 1
            var legacy = SceneModel.Create("Legacy");
            legacy.Entities.Add(MakeMeshEntity("Tri", 1, 0, 0));
            string legacyPath = Path.Combine(root, "Legacy.scene");
            SceneCodec.Save(legacy, legacyPath);
            using (var doc = JsonDocument.Parse(File.ReadAllText(legacyPath)))
            {
                Check(doc.RootElement.GetProperty("formatVersion").GetInt32() == 1,
                    "Legacy scene without v5 fields must still write formatVersion=1");
            }

            // v5 scene with SceneInstance round-trip
            var v5 = SceneModel.Create("V5Level");
            v5.AssetGuid = AssetMeta.NewGuid();
            var e = MakeMeshEntity("Inst", 0.3f, 0.4f, 0.5f, 4, 5, 6);
            e.SceneInstance = new SceneInstanceLink
            {
                SourceSceneGuid = AssetMeta.NewGuid(),
                SourceScenePath = "Prefabs/Crate.scene",
                InstanceId = AssetMeta.NewGuid(),
                SourceEntityId = Guid.NewGuid().ToString("D"),
                Overrides = new List<string> { "transform.scale", "transform.position", "transform.position" }
            };
            v5.Entities.Add(e);
            string v5Path = Path.Combine(root, "V5Level.scene");
            SceneCodec.Save(v5, v5Path);
            using (var doc = JsonDocument.Parse(File.ReadAllText(v5Path)))
            {
                Check(doc.RootElement.GetProperty("formatVersion").GetInt32() == 5,
                    "Scene with SceneInstance must write formatVersion=5");
            }
            var loaded = SceneCodec.Load(v5Path);
            Check(loaded.Entities.Count == 1 && loaded.Entities[0].SceneInstance != null, "Loaded v5 entity must restore SceneInstance");
            var link = loaded.Entities[0].SceneInstance;
            Check(link.SourceSceneGuid == e.SceneInstance.SourceSceneGuid &&
                  link.SourceScenePath == "Prefabs/Crate.scene" &&
                  link.InstanceId == e.SceneInstance.InstanceId &&
                  link.SourceEntityId == e.SceneInstance.SourceEntityId,
                  "SceneInstance fields round-trip mismatch");
            Check(link.Overrides.Count == 2 && link.Overrides[0] == "transform.position" && link.Overrides[1] == "transform.scale",
                "SceneInstance overrides must be deduplicated and sorted");

            // Negative: v4 with sceneInstance must throw SceneFormatException
            string badV4 = Path.Combine(root, "BadV4.scene");
            File.WriteAllText(badV4, File.ReadAllText(v5Path).Replace("\"formatVersion\": 5", "\"formatVersion\": 4").Replace($"\"assetGuid\": \"{v5.AssetGuid}\",", ""));
            bool rejectedV4 = false;
            try { SceneCodec.Load(badV4); } catch (SceneFormatException) { rejectedV4 = true; }
            Check(rejectedV4, "v4 scene containing sceneInstance must throw SceneFormatException");

            // Negative: v5 with empty instanceId must throw SceneFormatException
            string badV5 = Path.Combine(root, "BadV5.scene");
            File.WriteAllText(badV5, File.ReadAllText(v5Path).Replace(e.SceneInstance.InstanceId, ""));
            bool rejectedV5 = false;
            try { SceneCodec.Load(badV5); } catch (SceneFormatException) { rejectedV5 = true; }
            Check(rejectedV5, "v5 scene with empty instanceId must throw SceneFormatException");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }
}
