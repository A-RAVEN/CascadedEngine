using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

internal static class EntityBehaviorTests
{
    public enum SpinAxisMode
    {
        LocalY = 0,
        WorldY = 1,
        Free = 2,
    }

    private static readonly List<string> s_events = new();

    [EntityScript("test.spinner", DisplayName = "Spinner")]
    public sealed class SpinnerBehavior : EntityBehavior
    {
        [Inspectable(DisplayName = "Degrees Per Sec")]
        public float DegreesPerSecond = 90.0f;

        public int Steps = 3;
        public bool Active = true;
        public string Label = "spin";
        public Vector3 Axis = new(0f, 1f, 0f);
        public SpinAxisMode Mode = SpinAxisMode.WorldY;

        [Inspectable]
        public float SpeedScale { get; set; } = 2.0f;

        [NonSerialized]
        public int TransientField = 77;

        [JsonIgnore]
        public int IgnoredProp { get; set; } = 88;

        public int StartCalls;
        public int UpdateCalls;
        public int FixedCalls;
        public double TotalFixedDt;

        public override void OnStart()
        {
            ++StartCalls;
            s_events.Add($"start:{EntityId}:spinner:{Label}:{DegreesPerSecond}:{Steps}:{Active}:{Mode}:{SpeedScale}");
            var peer = GetBehavior<PeerBehavior>();
            if (peer != null)
                s_events.Add($"peer:{EntityId}:{peer.Tag}");
        }

        public override void OnFixedUpdate(double fixedDeltaSeconds)
        {
            ++FixedCalls;
            TotalFixedDt += fixedDeltaSeconds;
            s_events.Add($"fixed:{EntityId}:{FixedCalls}");
        }

        public override void OnUpdate(GameUpdateContext update)
        {
            ++UpdateCalls;
            var pos = Transform.Position;
            Transform.Position = SceneValues.Vec(pos.x + DegreesPerSecond * (float)update.DeltaSeconds, pos.y, pos.z);
            s_events.Add($"update:{EntityId}:{UpdateCalls}");
        }

        public override void OnDestroy()
        {
            s_events.Add($"destroy:{EntityId}:spinner");
        }
    }

    [EntityScript("test.peer")]
    public sealed class PeerBehavior : EntityBehavior
    {
        public string Tag = "hello";
        public override void OnStart() => s_events.Add($"start:{EntityId}:peer");
        public override void OnDestroy() => s_events.Add($"destroy:{EntityId}:peer");
    }

    [EntityScript("test.broken")]
    public sealed class BrokenBehavior : EntityBehavior
    {
        public override void OnStart() => throw new InvalidOperationException("boom-start");
        public override void OnFixedUpdate(double fixedDeltaSeconds) => throw new InvalidOperationException("boom-fixed");
        public override void OnUpdate(GameUpdateContext update) => throw new InvalidOperationException("boom-update");
        public override void OnDestroy() => throw new InvalidOperationException("boom-destroy");
    }

    private static void Require(bool cond, string msg)
    {
        if (!cond) throw new InvalidOperationException("EntityBehaviorTests: " + msg);
    }

    internal static void Run()
    {
        VerifyDiscoveryAndValidation();
        VerifySceneCodecRoundTripAndCompat();
        VerifySubSceneInstancingScriptOverrides();
        VerifyRuntimeLifecyclePauseStepAndIsolation();
        VerifyScriptDeltaUndoRedoAndCreator();
        VerifyCollectibleAlcUnload();
    }

    private static void VerifyDiscoveryAndValidation()
    {
        var registry = new EntityBehaviorRegistry();
        registry.RegisterType(typeof(SpinnerBehavior));
        registry.RegisterType(typeof(PeerBehavior));
        registry.RegisterType(typeof(BrokenBehavior));
        registry.Seal();

        var spinner = registry.Find("test.spinner");
        Require(spinner != null, "SpinnerBehavior not discovered");
        Require(spinner.DisplayName == "Spinner", "DisplayName mismatch");
        var fieldKeys = spinner.Fields.Select(f => f.Key).ToList();
        foreach (string expected in new[] { "DegreesPerSecond", "Steps", "Active", "Label", "Axis", "Mode", "SpeedScale" })
            Require(fieldKeys.Contains(expected), $"Missing inspectable field '{expected}'");
        Require(!fieldKeys.Contains("TransientField"), "[NonSerialized] field must not be exposed");
        Require(!fieldKeys.Contains("IgnoredProp"), "[JsonIgnore] property must not be exposed");
        Require(!fieldKeys.Contains("Enabled"), "Base EntityBehavior.Enabled must not be exposed as custom field");

        var defData = spinner.CreateDefaultData();
        Require(defData.Id == "test.spinner" && defData.Enabled, "Default data header mismatch");
        Require(MathF.Abs(defData.Fields.GetProperty("DegreesPerSecond").GetSingle() - 90f) < 1e-4f, "Default float mismatch");
        Require(defData.Fields.GetProperty("Steps").GetInt32() == 3, "Default int mismatch");
        Require(defData.Fields.GetProperty("Active").GetBoolean(), "Default bool mismatch");
        Require(defData.Fields.GetProperty("Label").GetString() == "spin", "Default string mismatch");
        Require(defData.Fields.GetProperty("Mode").GetString() == "WorldY", "Default enum mismatch");
        Require(defData.Fields.GetProperty("Axis").GetArrayLength() == 3, "Default Vector3 mismatch");
        Require(MathF.Abs(defData.Fields.GetProperty("SpeedScale").GetSingle() - 2f) < 1e-4f, "Default property mismatch");

        var attrCtor = typeof(EntityScriptAttribute).GetConstructor(new[] { typeof(string) });

        // Duplicate ID rejection via real assembly Discover()
        var dupAsm = AssemblyBuilder.DefineDynamicAssembly(new AssemblyName("DupBehTest_" + Guid.NewGuid().ToString("N")), AssemblyBuilderAccess.RunAndCollect);
        var dupMod = dupAsm.DefineDynamicModule("Main");
        foreach (string name in new[] { "DupA", "DupB" })
        {
            var tb = dupMod.DefineType(name, TypeAttributes.Public | TypeAttributes.Sealed | TypeAttributes.Class, typeof(EntityBehavior));
            tb.SetCustomAttribute(new CustomAttributeBuilder(attrCtor, new object[] { "test.dup" }));
            tb.DefineDefaultConstructor(MethodAttributes.Public);
            _ = tb.CreateType();
        }
        var dupReg = new EntityBehaviorRegistry();
        bool dupThrew = false;
        try { dupReg.Discover(dupAsm); }
        catch (InvalidOperationException ex) when (ex.Message.Contains("test.dup", StringComparison.Ordinal)) { dupThrew = true; }
        Require(dupThrew, "Duplicate [EntityScript] ID must throw InvalidOperationException naming conflict ID");

        // Missing public parameterless constructor rejection via real assembly Discover()
        var noCtorAsm = AssemblyBuilder.DefineDynamicAssembly(new AssemblyName("NoCtorBehTest_" + Guid.NewGuid().ToString("N")), AssemblyBuilderAccess.RunAndCollect);
        var noCtorMod = noCtorAsm.DefineDynamicModule("Main");
        var noCtorTb = noCtorMod.DefineType("NoDefaultCtorBehavior", TypeAttributes.Public | TypeAttributes.Sealed | TypeAttributes.Class, typeof(EntityBehavior));
        noCtorTb.SetCustomAttribute(new CustomAttributeBuilder(attrCtor, new object[] { "test.noctor" }));
        var parameterizedCtor = noCtorTb.DefineConstructor(MethodAttributes.Public, CallingConventions.Standard, new[] { typeof(int) });
        var il = parameterizedCtor.GetILGenerator();
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Call, typeof(EntityBehavior).GetConstructor(BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public, null, Type.EmptyTypes, null));
        il.Emit(OpCodes.Ret);
        _ = noCtorTb.CreateType();
        var noCtorReg = new EntityBehaviorRegistry();
        bool noCtorThrew = false;
        try { noCtorReg.Discover(noCtorAsm); }
        catch (InvalidOperationException ex) when (ex.Message.Contains("NoDefaultCtorBehavior", StringComparison.Ordinal)) { noCtorThrew = true; }
        Require(noCtorThrew, "EntityBehavior without public parameterless ctor must throw InvalidOperationException");

        // [EntityScript] on non-EntityBehavior rejection via real assembly Discover()
        var badBaseAsm = AssemblyBuilder.DefineDynamicAssembly(new AssemblyName("BadBaseBehTest_" + Guid.NewGuid().ToString("N")), AssemblyBuilderAccess.RunAndCollect);
        var badBaseMod = badBaseAsm.DefineDynamicModule("Main");
        var badBaseTb = badBaseMod.DefineType("NotABehavior", TypeAttributes.Public | TypeAttributes.Sealed | TypeAttributes.Class, typeof(object));
        badBaseTb.SetCustomAttribute(new CustomAttributeBuilder(attrCtor, new object[] { "test.notbehavior" }));
        badBaseTb.DefineDefaultConstructor(MethodAttributes.Public);
        _ = badBaseTb.CreateType();
        var badBaseReg = new EntityBehaviorRegistry();
        bool badBaseThrew = false;
        try { badBaseReg.Discover(badBaseAsm); }
        catch (InvalidOperationException) { badBaseThrew = true; }
        Require(badBaseThrew, "Non-EntityBehavior class must be rejected");
    }

    private static void VerifySceneCodecRoundTripAndCompat()
    {
        // 1. No-script scene emits ZERO "scripts" key and stays v1 (byte-for-byte compatible with legacy fixtures).
        var plain = SceneModel.Create("Plain");
        plain.AddEntity("Box");
        string plainJson = Encoding.UTF8.GetString(SceneCodec.Encode(plain));
        Require(!plainJson.Contains("\"scripts\"", StringComparison.Ordinal), "No-script scene must not emit 'scripts'");
        Require(plainJson.Contains("\"formatVersion\": 1", StringComparison.Ordinal), "No-script scene must preserve v1");

        // 2. Scene with known + unknown scripts + unknown field keys round-trips losslessly as v5.
        var reg = new EntityBehaviorRegistry();
        reg.RegisterType(typeof(SpinnerBehavior));
        var scene = SceneModel.Create("Scripted");
        var e = scene.AddEntity("Wheel");
        var sp = reg.Find("test.spinner").CreateDefaultData(enabled: true);
        using (var customValDoc = JsonDocument.Parse("180.5"))
            sp = sp.WithField("DegreesPerSecond", customValDoc.RootElement);
        using (var extraValDoc = JsonDocument.Parse("\"keep-me\""))
            sp = sp.WithField("UnknownExtraField", extraValDoc.RootElement);
        e.SetRawScript(sp.Id, sp);

        using (var missingDoc = JsonDocument.Parse("{\"mystery\":42,\"nested\":[1,2,3]}"))
            e.SetRawScript("game.missing.script", new EntityScriptData("game.missing.script", false, missingDoc.RootElement));

        // Verify Entity.Snapshot() deep-clones Scripts independently.
        var snap = e.Snapshot();
        Require(snap.Scripts.Count == 2, "Entity.Snapshot() lost scripts");
        snap.RemoveScript("test.spinner");
        Require(e.Scripts.Count == 2 && snap.Scripts.Count == 1, "Entity.Snapshot() did not isolate Scripts");

        byte[] encoded = SceneCodec.Encode(scene);
        string text = Encoding.UTF8.GetString(encoded);
        Require(text.Contains("\"formatVersion\": 5", StringComparison.Ordinal), "Scripted scene must encode as formatVersion 5");
        Require(text.Contains("\"components\": []", StringComparison.Ordinal), "v5 scripted scene must include components array");
        Require(text.Contains("\"scripts\":", StringComparison.Ordinal), "Scripted scene missing scripts array");

        var decoded = SceneCodec.Decode(encoded, "scripted.scene");
        var de = decoded.Entities[0];
        Require(de.Scripts.Count == 2, "Decoded script count mismatch");
        Require(de.Scripts[0].Id == "test.spinner" && de.Scripts[0].Enabled, "Decoded known script header mismatch");
        Require(MathF.Abs(de.Scripts[0].Fields.GetProperty("DegreesPerSecond").GetSingle() - 180.5f) < 1e-4f, "Decoded field mismatch");
        Require(de.Scripts[0].Fields.GetProperty("UnknownExtraField").GetString() == "keep-me", "Unknown field was dropped");
        Require(de.Scripts[1].Id == "game.missing.script" && !de.Scripts[1].Enabled, "Decoded unknown script header mismatch");
        Require(de.Scripts[1].Fields.GetProperty("mystery").GetInt32() == 42, "Unknown script fields were dropped");

        // EncodeEntity / DecodeEntity preserves scripts too
        var entityRt = SceneCodec.DecodeEntity(SceneCodec.EncodeEntity(de), "single");
        Require(entityRt.Scripts.Count == 2 && entityRt.Scripts[1].Id == "game.missing.script", "EncodeEntity/DecodeEntity lost scripts");

        // 3. Invalid schema rejections (duplicate ID, empty ID, non-object fields, v4 scripts)
        foreach (string badJson in new[]
        {
            """{"formatVersion":5,"scene":{"name":"Bad","entities":[{"id":"e1","name":"A","transform":{"position":[0,0,0],"rotation":[0,0,0],"scale":[1,1,1]},"components":[],"scripts":[{"id":"dup","enabled":true,"fields":{}},{"id":"dup","enabled":true,"fields":{}}],"meshRenderer":null}]}}""",
            """{"formatVersion":5,"scene":{"name":"Bad","entities":[{"id":"e1","name":"A","transform":{"position":[0,0,0],"rotation":[0,0,0],"scale":[1,1,1]},"components":[],"scripts":[{"id":"","enabled":true,"fields":{}}],"meshRenderer":null}]}}""",
            """{"formatVersion":5,"scene":{"name":"Bad","entities":[{"id":"e1","name":"A","transform":{"position":[0,0,0],"rotation":[0,0,0],"scale":[1,1,1]},"components":[],"scripts":[{"id":"s1","enabled":true,"fields":[1,2,3]}],"meshRenderer":null}]}}""",
            """{"formatVersion":4,"scene":{"name":"Bad","entities":[{"id":"e1","name":"A","transform":{"position":[0,0,0],"rotation":[0,0,0],"scale":[1,1,1]},"components":[],"scripts":[{"id":"s1","enabled":true,"fields":{}}],"meshRenderer":null}]}}""",
        })
        {
            bool threw = false;
            try { _ = SceneCodec.Decode(Encoding.UTF8.GetBytes(badJson), "bad.scene"); }
            catch (SceneFormatException) { threw = true; }
            Require(threw, "Expected SceneFormatException for malformed scripts JSON: " + badJson);
        }
    }

    private static void VerifySubSceneInstancingScriptOverrides()
    {
        string tempRoot = Path.Combine(Path.GetTempPath(), "cascaded-script-inst-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(Path.Combine(tempRoot, "Prefabs"));
        try
        {
            var src = SceneModel.Create("Turret");
            src.AssetGuid = AssetMeta.NewGuid();
            var turret = src.AddEntity("TurretBase");
            using (var fDoc = JsonDocument.Parse("{\"DegreesPerSecond\":45.0}"))
                turret.SetRawScript("test.spinner", new EntityScriptData("test.spinner", true, fDoc.RootElement));
            using (var pDoc = JsonDocument.Parse("{\"Tag\":\"src-tag\"}"))
                turret.SetRawScript("test.peer", new EntityScriptData("test.peer", true, pDoc.RootElement));
            string prefabRel = "Prefabs/Turret.scene";
            string prefabFull = Path.Combine(tempRoot, "Prefabs", "Turret.scene");
            File.WriteAllBytes(prefabFull, SceneCodec.Encode(src));

            var level = SceneModel.Create("Level");
            var created = SceneInstancing.Instantiate(level, src, prefabRel, contentRoot: tempRoot);
            Require(created.Count == 1 && created[0].Scripts.Count == 2, "Instantiate must copy scripts");
            var inst = created[0];

            // Override test.spinner locally and mark test.peer removed locally
            using (var ovDoc = JsonDocument.Parse("{\"DegreesPerSecond\":120.0}"))
                inst.SetRawScript("test.spinner", new EntityScriptData("test.spinner", true, ovDoc.RootElement));
            SceneInstancing.MarkOverride(inst, SceneInstanceOverrides.Script("test.spinner"));
            inst.RemoveScript("test.peer");
            SceneInstancing.MarkOverride(inst, SceneInstanceOverrides.ScriptRemoved("test.peer"));

            // Update source scene with a third script and modified spinner speed -> SyncScene keeps local overrides & pulls third script!
            using (var srcModDoc = JsonDocument.Parse("{\"DegreesPerSecond\":10.0}"))
                turret.SetRawScript("test.spinner", new EntityScriptData("test.spinner", true, srcModDoc.RootElement));
            using (var newSrcDoc = JsonDocument.Parse("{\"Tag\":\"added-in-source\"}"))
                turret.SetRawScript("test.extra", new EntityScriptData("test.extra", true, newSrcDoc.RootElement));
            File.WriteAllBytes(prefabFull, SceneCodec.Encode(src));

            var sync = SceneInstancing.SyncScene(level, tempRoot);
            Require(!sync.HasErrors, "SyncScene failed");
            Require(MathF.Abs(inst.FindScript("test.spinner").Fields.GetProperty("DegreesPerSecond").GetSingle() - 120.0f) < 1e-4f,
                "Overridden script was overwritten by SyncScene");
            Require(inst.FindScript("test.peer") == null, "Removed script override was resurrected by SyncScene");
            Require(inst.FindScript("test.extra") != null, "New source script was not synced into instance");

            // Apply overrides back to source scene
            SceneInstancing.ApplyToSourceScene(level, inst.SceneInstance.InstanceId, tempRoot);
            var reloadedSrc = SceneCodec.Load(prefabFull);
            var srcEnt = reloadedSrc.Entities[0];
            Require(MathF.Abs(srcEnt.FindScript("test.spinner").Fields.GetProperty("DegreesPerSecond").GetSingle() - 120.0f) < 1e-4f,
                "ApplyToSourceScene did not write overridden script");
            Require(srcEnt.FindScript("test.peer") == null, "ApplyToSourceScene did not remove overridden-deleted script");
        }
        finally
        {
            if (Directory.Exists(tempRoot)) Directory.Delete(tempRoot, recursive: true);
        }
    }

    private static void VerifyRuntimeLifecyclePauseStepAndIsolation()
    {
        s_events.Clear();
        var reg = new EntityBehaviorRegistry();
        reg.RegisterType(typeof(SpinnerBehavior));
        reg.RegisterType(typeof(PeerBehavior));
        reg.RegisterType(typeof(BrokenBehavior));
        reg.Seal();

        // Build edit document (NEVER executed directly)
        var editScene = SceneModel.Create("Gameplay");
        var e1 = editScene.AddEntity("Mover");
        e1.Transform.Position = SceneValues.Vec(1f, 0f, 0f);
        var spinnerData = reg.Find("test.spinner").CreateDefaultData(enabled: true);
        using (var d = JsonDocument.Parse("10.0"))
            spinnerData = spinnerData.WithField("DegreesPerSecond", d.RootElement);
        e1.SetRawScript("test.spinner", spinnerData);
        e1.SetRawScript("test.peer", reg.Find("test.peer").CreateDefaultData(enabled: true));

        var e2 = editScene.AddEntity("Faulty");
        e2.SetRawScript("test.broken", reg.Find("test.broken").CreateDefaultData(enabled: true));

        var e3 = editScene.AddEntity("DisabledEnt");
        e3.SetRawScript("test.peer", reg.Find("test.peer").CreateDefaultData(enabled: false));

        // Play copy via SceneCodec (same isolation path as EditorScenePlay)
        var playCopy = SceneCodec.Decode(SceneCodec.Encode(editScene), "play.scene");
        var host = new EntityBehaviorHost(playCopy, () => reg);
        var sim = new FixedStepClock(fixedDeltaSeconds: 0.02);
        var input = new GameInput(1, forwardControl: 1);

        GameUpdateContext MakeUpdate(double dt)
        {
            var baseUpdate = input.BeginUpdate(dt);
            return baseUpdate with { Simulation = sim };
        }

        // Frame 1 (0.04s -> 2 fixed steps @ 0.02s, 1 update; BrokenBehavior throws in OnStart/OnFixedUpdate/OnUpdate without stopping Mover!)
        var u1 = MakeUpdate(0.04);
        // Simulate GameAssembly.Update already advancing sim BEFORE SceneRuntime.Tick (just like Jolt physics!)
        sim.Advance(0.04);
        host.StepFrame(u1);

        var moverEntity = playCopy.Entities[0];
        Require(MathF.Abs(moverEntity.Transform.Position.x - 1.4f) < 1e-4f,
            $"MoverBehavior did not move playCopy Transform (got {moverEntity.Transform.Position.x})");
        Require(MathF.Abs(editScene.Entities[0].Transform.Position.x - 1.0f) < 1e-4f,
            "Play mutation leaked into editScene!");
        Require(host.ExceptionCount >= 4, $"Expected BrokenBehavior exceptions isolated & counted (got {host.ExceptionCount})");
        Require(s_events.Any(e => e.StartsWith($"peer:{moverEntity.Id}:hello", StringComparison.Ordinal)),
            "GetBehavior<PeerBehavior>() did not resolve sibling behavior");
        Require(!s_events.Any(e => e.Contains(playCopy.Entities[2].Id, StringComparison.Ordinal)),
            "Disabled script must not run OnStart/OnUpdate/OnDestroy");

        // Pause -> 0 fixed steps
        sim.Paused = true;
        int fixedCountBeforePause = s_events.Count(e => e.StartsWith($"fixed:{moverEntity.Id}:", StringComparison.Ordinal));
        Require(fixedCountBeforePause == 2, $"Expected 2 fixed updates before pause, got {fixedCountBeforePause}");

        var uPause = MakeUpdate(0.04);
        sim.Advance(0.04);
        host.StepFrame(uPause);
        int fixedCountDuringPause = s_events.Count(e => e.StartsWith($"fixed:{moverEntity.Id}:", StringComparison.Ordinal));
        Require(fixedCountDuringPause == 2, $"OnFixedUpdate ran while paused ({fixedCountDuringPause})");

        // RequestSingleStep -> even when primary sim.Advance() ALREADY consumes PendingSingleSteps,
        // EntityBehaviorHost observes SingleStepRequestCount delta and fires EXACTLY 1 OnFixedUpdate!
        sim.RequestSingleStep();
        Require(sim.SingleStepRequestCount == 1, "SingleStepRequestCount did not increment");
        var uStep = MakeUpdate(0.04);
        var primaryStepRes = sim.Advance(0.04);
        Require(primaryStepRes.StepsExecuted == 1 && sim.PendingSingleSteps == 0, "Primary sim did not consume PendingSingleSteps");
        host.StepFrame(uStep);
        int fixedCountAfterStep = s_events.Count(e => e.StartsWith($"fixed:{moverEntity.Id}:", StringComparison.Ordinal));
        Require(fixedCountAfterStep == 3, $"Expected exactly 1 OnFixedUpdate on Step, got {fixedCountAfterStep}");

        // Next paused frame without new RequestSingleStep -> still 3
        var uPause2 = MakeUpdate(0.04);
        sim.Advance(0.04);
        host.StepFrame(uPause2);
        Require(s_events.Count(e => e.StartsWith($"fixed:{moverEntity.Id}:", StringComparison.Ordinal)) == 3,
            "Step replayed on subsequent paused frame");

        // Regression m1: FixedStepClock.Reset() followed immediately by RequestSingleStep() between frames MUST fire 1 OnFixedUpdate!
        sim.Reset();
        sim.Paused = true;
        sim.RequestSingleStep();
        var uPostReset = MakeUpdate(0.04);
        sim.Advance(0.04);
        host.StepFrame(uPostReset);
        Require(s_events.Count(e => e.StartsWith($"fixed:{moverEntity.Id}:", StringComparison.Ordinal)) == 4,
            "Reset() + RequestSingleStep() between frames dropped OnFixedUpdate");

        // Regression B1: Removing a live behavior while the scene also contains an unknown script MUST still trigger OnDestroy (no zombies)!
        var unknownEnt = playCopy.AddEntity("HasUnknown");
        using (var unkDoc = JsonDocument.Parse("{}"))
            unknownEnt.SetRawScript("game.unknown.missing", new EntityScriptData("game.unknown.missing", true, unkDoc.RootElement));
        moverEntity.RemoveScript("test.peer");
        host.StepFrame(MakeUpdate(0.016));
        Require(s_events.Contains($"destroy:{moverEntity.Id}:peer"),
            "Removing behavior while scene contains an unknown script failed to trigger OnDestroy (zombie behavior)");

        // Regression m2: Undefined numeric string for enum field MUST be rejected (preserve default instead of invalid enum cast)
        using (var badEnumDoc = JsonDocument.Parse("{\"Mode\":\"99999\"}"))
        {
            var badEnumData = new EntityScriptData("test.spinner", true, badEnumDoc.RootElement);
            var badInst = (SpinnerBehavior)reg.Find("test.spinner").CreateInstance(badEnumData);
            Require(Enum.IsDefined(typeof(SpinAxisMode), badInst.Mode) && badInst.Mode == SpinAxisMode.WorldY,
                $"Undefined numeric enum string '99999' must be rejected, got {badInst.Mode}");
        }

        // Shutdown -> remaining spinner destroyed cleanly (peer was already destroyed when removed above)
        host.Shutdown();
        var destroys = s_events.Where(e => e.StartsWith("destroy:", StringComparison.Ordinal)).ToList();
        Require(destroys.Count == 2 && destroys[0] == $"destroy:{moverEntity.Id}:peer" && destroys[1] == $"destroy:{moverEntity.Id}:spinner",
            "OnDestroy order/count mismatch: " + string.Join(", ", destroys));
    }

    private static void VerifyScriptDeltaUndoRedoAndCreator()
    {
        var reg = new EntityBehaviorRegistry();
        reg.RegisterType(typeof(SpinnerBehavior));
        reg.Seal();

        var scene = SceneModel.Create("UndoScripts");
        var entity = scene.AddEntity("Hero");
        var doc = new EditorSceneDocument(scene);
        doc.MarkSavedBaselineForTesting();

        // Add script via ScriptDeltaOp
        var def = reg.Find("test.spinner").CreateDefaultData(enabled: true);
        var beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        entity.SetRawScript("test.spinner", def);
        var afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        var addOp = new ScriptDeltaOp(doc.GetScene, doc.OnHistoryMutationApplied, entity.Id, "test.spinner", null, beforeOv, def, afterOv);
        Require(addOp.EstimatedBytes < 1024, $"ScriptDeltaOp EstimatedBytes too large: {addOp.EstimatedBytes}");
        doc.RecordTransaction("添加脚本", new IUndoOperation[] { addOp });
        Require(doc.Dirty && entity.FindScript("test.spinner") != null, "Add script did not mark dirty");

        // Modify field & toggle enabled via ScriptDeltaOp
        var beforeMod = entity.FindScript("test.spinner");
        using var numDoc = JsonDocument.Parse("360.0");
        var afterMod = beforeMod.WithField("DegreesPerSecond", numDoc.RootElement).WithEnabled(false);
        entity.SetRawScript("test.spinner", afterMod);
        doc.RecordTransaction("修改脚本参数", new IUndoOperation[]
        {
            new ScriptDeltaOp(doc.GetScene, doc.OnHistoryMutationApplied, entity.Id, "test.spinner", beforeMod, beforeOv, afterMod, afterOv)
        });

        Require(doc.Undo(), "First Undo (modify script) failed");
        var afterUndo1 = entity.FindScript("test.spinner");
        Require(afterUndo1 != null && afterUndo1.Enabled &&
                MathF.Abs(afterUndo1.Fields.GetProperty("DegreesPerSecond").GetSingle() - 90f) < 1e-4f,
            "Undo modify script did not restore defaults");

        Require(doc.Undo(), "Second Undo (add script) failed");
        Require(entity.FindScript("test.spinner") == null && !doc.Dirty, "Undo add script did not remove script or clear dirty");

        Require(doc.Redo() && doc.Redo(), "Redo script edits failed");
        var afterRedo = entity.FindScript("test.spinner");
        Require(afterRedo != null && !afterRedo.Enabled &&
                MathF.Abs(afterRedo.Fields.GetProperty("DegreesPerSecond").GetSingle() - 360f) < 1e-4f,
            "Redo did not restore modified script state");

        // Verify builtin.entity-behavior creator template
        var creator = AssetTypeCapabilities.Find("builtin.entity-behavior", out string src);
        Require(creator != null && src == "builtin", "builtin.entity-behavior creator not registered");
        Require(creator.Descriptor.TargetRoot == AssetTargetRoot.SourceFiles, "builtin.entity-behavior must target SourceFiles (CAResources)");
        Require(creator.Descriptor.IdentityStorage == AssetIdentityStorageMode.None, "builtin.entity-behavior must use IdentityStorage.None");
        string generated = Encoding.UTF8.GetString(creator.CreateContent(new AssetCreationContext("root", "Game", "PlayerSpinner", "Game/PlayerSpinner.cs")));
        Require(generated.Contains("EntityBehavior", StringComparison.Ordinal) &&
                generated.Contains("[EntityScript(\"game.playerspinner\"", StringComparison.Ordinal) &&
                generated.Contains("class PlayerSpinner : EntityBehavior", StringComparison.Ordinal),
            "Generated entity-behavior template content mismatch");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference CreateAndRetireCollectibleBehaviorRegistry()
    {
        var asmName = new AssemblyName("CollectibleBehaviorTest_" + Guid.NewGuid().ToString("N"));
        var asmBuilder = AssemblyBuilder.DefineDynamicAssembly(asmName, AssemblyBuilderAccess.RunAndCollect);
        var modBuilder = asmBuilder.DefineDynamicModule("Main");
        var typeBuilder = modBuilder.DefineType(
            "DynamicBehavior",
            TypeAttributes.Public | TypeAttributes.Sealed | TypeAttributes.Class,
            typeof(EntityBehavior));

        var attrCtor = typeof(EntityScriptAttribute).GetConstructor(new[] { typeof(string) });
        typeBuilder.SetCustomAttribute(new CustomAttributeBuilder(attrCtor, new object[] { "dyn.collectible" }));
        typeBuilder.DefineField("Power", typeof(float), FieldAttributes.Public);
        typeBuilder.DefineDefaultConstructor(MethodAttributes.Public);
        _ = typeBuilder.CreateType();

        var reg = new EntityBehaviorRegistry();
        reg.Discover(asmBuilder);
        reg.Seal();
        var desc = reg.Find("dyn.collectible");
        Require(desc != null && desc.Fields.Count == 1 && desc.Fields[0].Key == "Power", "Dynamic behavior discovery failed");

        // Exercise instantiation & shutdown in EntityBehaviorHost, then Retire()
        var scene = SceneModel.Create("DynScene");
        var e = scene.AddEntity("DynEnt");
        e.SetRawScript("dyn.collectible", desc.CreateDefaultData());
        var host = new EntityBehaviorHost(scene, () => reg);
        var input = new GameInput(1, forwardControl: 1);
        host.StepFrame(input.BeginUpdate(0.016));
        host.Shutdown();
        reg.Retire();
        Require(reg.Find("dyn.collectible") == null && reg.Items.Count == 0, "Retire() did not clear EntityBehaviorRegistry");

        return new WeakReference(asmBuilder, trackResurrection: true);
    }

    private static void VerifyCollectibleAlcUnload()
    {
        var weak = CreateAndRetireCollectibleBehaviorRegistry();
        for (int i = 0; i < 12 && weak.IsAlive; ++i)
        {
            GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, blocking: true, compacting: true);
            GC.WaitForPendingFinalizers();
        }
        Require(!weak.IsAlive, "Collectible behavior assembly was retained after EntityBehaviorRegistry.Retire()");
    }
}
