using System;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using System.Text.Json.Nodes;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;

[SceneComponent("example.box", Version = 2)]
public struct TestBox { public Vector3 Size; }

[SceneComponent("example.body")]
public struct TestBody { public int Speed; }

internal static class ComponentPersistenceTests
{
    private const string EntityJson = """
        {"id":"9030a9cf-629e-4712-8d86-a74e4defdd9f","name":"Box",
         "transform":{"position":[1,2,3],"rotation":[0,0,0],"scale":[1,1,1]}}
        """;
    private const string Payload = """{"type":"example.box","version":2,"data":{"Size":[11,12,13]}}""";
    private const string Nested = """{"items":[{"x":123456789012345678901234567890},null,false,["end"]]}""";

    private static void Check(bool condition, string reason)
    {
        if (!condition) throw new Exception(reason);
    }

    private static void Reject<T>(Action action, string diagnostic) where T : Exception
    {
        try { action(); }
        catch (T e) when (e.Message.Contains(diagnostic, StringComparison.OrdinalIgnoreCase)) { return; }
        throw new Exception("Expected error for " + diagnostic);
    }

    internal static void Run()
    {
        var root = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "v4-" + Guid.NewGuid().ToString("N")));
        string path = Path.Combine(root.FullName, "Level.scene");
        void Write(int version, string components)
        {
            var entity = JsonNode.Parse(EntityJson);
            if (version > 1) entity["meshRenderer"] = JsonNode.Parse("""
                {"shaderPath":"Shaders/Test/TestSceneColor","meshPath":"Models/A.mesh","color":[1,0,0]}
                """);
            if (version >= 3) entity["camera"] = JsonNode.Parse("""{"nearClip":0.1,"farClip":200,"verticalFovDegrees":72}""");
            var text = entity.ToJsonString();
            if (components != null) text = text[..^1] + ",\"components\":" + components + "}";
            File.WriteAllText(path, "{\"formatVersion\":" + version + ",\"scene\":{\"name\":\"Fixture\",\"entities\":[" + text + "]}}");
        }
        int Version() => (int)JsonNode.Parse(File.ReadAllBytes(path))["formatVersion"];
        var registry = new SceneComponentRegistry();
        Cascaded.Generated.GameInputTests.SceneComponents.Register(registry);
        var empty = new SceneComponentRegistry();
        for (int i = 1; i <= 3; i++)
        {
            Write(i, null);
            var legacy = SceneCodec.Load(path);
            SceneCodec.Save(legacy, path);
            Check(Version() == i && !File.ReadAllText(path).Contains("components"), "legacy version");
            Write(i, "[]");
            Reject<SceneFormatException>(() => SceneCodec.Load(path), "entities[0]");
        }
        foreach (string bad in new[] { null, "{}", "[null]", "[" + Payload + "," + Payload + "]",
            "[{}]", """[{"type":" ","version":1,"data":{}}]""", """[{"type":"x","version":0,"data":{}}]""",
            """[{"type":"x","version":1,"data":null}]""", """[{"type":"x","type":"y","version":1,"data":{}}]""",
            """[{"type":"x","version":1,"data":{},"extra":false}]""", "[],\"components\":[]" })
        {
            Write(4, bad);
            Reject<SceneFormatException>(() => SceneCodec.Load(path), "entities[0]");
            Reject<SceneFormatException>(() => SceneCodec.Load(path), "components");
        }
        Write(4, "[" + Payload + "]");
        var scene = SceneCodec.Load(path);
        var box = scene.Entities.Single();
        Check(box.GetComponent<TestBox>(registry).Size.X == 11 && box.Camera.FarClip == 200 &&
            box.MeshRenderer.MeshPath == "Models/A.mesh", "read independent v4");
        var other = scene.AddEntity("Box");
        other.AddComponent(new TestBox { Size = new(77, 78, 79) }, registry);
        scene.AddEntity("Empty");
        box.AddComponent(new TestBody { Speed = 29 }, registry);
        SceneCodec.Save(scene, path);
        var saved = File.ReadAllBytes(path);
        var entries = JsonNode.Parse(saved)["scene"]["entities"];
        Check(Version() == 4 && entries[2]["components"].AsArray().Count == 0 &&
            (string)entries[0]["components"][0]["type"] == "example.body" && box.Id != other.Id, "shape and order");
        var originalId = other.Id;
        foreach (var duplicateId in new[] { box.Id, box.Id.ToUpperInvariant(), Guid.Parse(box.Id).ToString("N") })
        {
            var duplicate = JsonNode.Parse(saved);
            duplicate["scene"]["entities"][1]["id"] = duplicateId;
            File.WriteAllText(path, duplicate.ToJsonString());
            Reject<SceneFormatException>(() => SceneCodec.Load(path), "entities[1].id");
            File.WriteAllBytes(path, saved);
            other.Id = duplicateId;
            Reject<ArgumentException>(() => SceneCodec.Save(scene, path), "duplicate entity id");
            Check(File.ReadAllBytes(path).SequenceEqual(saved), "duplicate id overwrote scene");
        }
        other.Id = originalId.ToUpperInvariant();
        SceneCodec.Save(scene, path);
        Check(SceneCodec.Load(path).Entities[1].Id == other.Id, "UUID spelling changed");
        other.Id = originalId;
        File.WriteAllBytes(path, saved);
        var asset = new SceneAsset(scene);
        var instance = asset.Instantiate();
        var another = asset.Instantiate();
        var current = instance.Entities[0];
        var edit = current.GetComponent<TestBox>(registry);
        edit.Size.X = 22;
        Check(current.GetComponent<TestBox>(registry).Size.X == 11, "borrowed reference");
        var snapshot = instance.Snapshot();
        current.SetComponent(edit, registry);
        var before = SceneCodec.Encode(instance);
        Reject<InvalidOperationException>(() => current.AddComponent(edit, registry), "example.box");
        Reject<InvalidDataException>(() => current.SetComponent(new TestBox { Size = new(float.NaN,0,1) }, registry), "Size");
        Check(before.SequenceEqual(SceneCodec.Encode(instance)), "partial update");
        var play = new EditorScenePlay();
        play.Request(instance, path);
        Check(play.Advance(null,null,true) != null, play.Error);
        var live = SceneRuntime.Active.Entities[0];
        Check(live.Id == current.Id && live.GetComponent<TestBox>(registry).Size.X == 22, "missing edit");
        live.SetComponent(new TestBox { Size = new(33,0,0) }, registry);
        Check(live.GetComponent<TestBox>(registry).Size.X == 33, "play update");
        play.RequestStop();
        play.Advance(null,null,true);
        Check(!play.Busy && current.GetComponent<TestBox>(registry).Size.X == 22 &&
            instance.Entities[1].GetComponent<TestBox>(registry).Size.X == 77 &&
            another.Entities[0].GetComponent<TestBox>(registry).Size.X == 11 &&
            snapshot.Entities[0].GetComponent<TestBox>(registry).Size.X == 11 &&
            asset.Serialize().SequenceEqual(saved) && File.ReadAllBytes(path).SequenceEqual(saved), "alias");
        foreach (var e in scene.Entities) { e.RemoveComponent<TestBox>(registry); e.RemoveComponent<TestBody>(registry); }
        SceneCodec.Save(scene, path);
        Check(Version() == 3 && SceneCodec.Load(path).Entities[0].Camera.FarClip == 200 &&
            SceneCodec.Load(path).Entities[0].MeshRenderer.MeshPath == "Models/A.mesh", "downgrade");
        SceneCodec.Load(path).ValidateComponents(empty, registry);
        box.AddComponent(edit, registry);
        Reject<SceneFormatException>(() => scene.ValidateComponents(empty, registry), "example.box");

        Write(4, "[" + Payload + ",{\"type\":\"unknown\",\"version\":5,\"data\":" + Nested + "}]");
        scene = SceneCodec.Load(path);
        scene.ValidateComponents(empty);
        scene.Entities[0].Name = "Edited";
        SceneCodec.Save(scene,path);
        scene = SceneCodec.Load(path);
        scene.ValidateComponents(registry, empty);
        Check(scene.Entities[0].GetComponent<TestBox>(registry).Size.Y == 12 &&
            scene.Entities[0].Components.Last().Data.GetRawText() == Nested, "opaque data lost");
        Write(4, "[" + Payload.Replace("\":2,", "\":7,") + "]");
        var mismatch = SceneCodec.Load(path);
        mismatch.ValidateComponents(registry);
        Check(!mismatch.Entities[0].TryGetComponent<TestBox>(out _,registry) &&
            !mismatch.Entities[0].RemoveComponent<TestBox>(registry), "wrong version");
        mismatch.Entities[0].Name = "Mismatch";
        SceneCodec.Save(mismatch,path);
        Check(SceneCodec.Load(path).Entities[0].Components.Single().Version == 7, "version rewritten");
        var oldSchema = new SceneComponentRegistry();
        oldSchema.Register(new SceneComponentCodec<TestBody>("example.box", 1, "Legacy", () => new TestBody(),
            new ComponentField<TestBody, int>("Speed", FieldFormats.Int32, v => v.Speed, (v,n) => { v.Speed=n; return v; })));
        Write(4, "[" + Payload + "]");
        var opaque = SceneCodec.Load(path);
        opaque.ValidateComponents(oldSchema);
        Check(!opaque.Entities[0].TryGetComponent<TestBody>(out _, oldSchema), "version mismatch exposed");
        Reject<SceneFormatException>(() => opaque.ValidateComponents(oldSchema, registry), "example.box");
        opaque.Entities[0].Name = "Kept";
        SceneCodec.Save(opaque, path);
        var restored = SceneCodec.Load(path);
        restored.ValidateComponents(registry, oldSchema);
        Check(restored.Entities[0].Name == "Kept" && restored.Entities[0].GetComponent<TestBox>(registry).Size.Z == 13,
            "recovered generated read");
        Write(4, "[" + Payload.Replace("Size","Other") + "]");
        Reject<SceneFormatException>(() => SceneCodec.Load(path).ValidateComponents(registry), "Other");
        Reject<SceneFormatException>(() => SceneCodec.Load(path).ValidateComponents(registry, empty), "Other");
        TestInspector(registry, empty, path);
        var weak = LoadAndExit(asset, out var loadedAsset, out var loadedScene);
        for (int i = 0; weak.IsAlive && i < 12; ++i) { GC.Collect(); GC.WaitForPendingFinalizers(); GC.Collect(); }
        Check(!weak.IsAlive, "script retained");
        GC.KeepAlive(asset);
        GC.KeepAlive(instance);
        Check(loadedAsset.Instantiate().Entities[0].GetComponent<TestBox>(registry).Size.X == 11 &&
            loadedScene.Entities[0].GetComponent<TestBox>(registry).Size.X == 11, "retained data after script shutdown");
        Console.WriteLine("PASS v1-v4, invalid records, component snapshots 11/22/33, downgrade, missing package, Shutdown GC");
    }

    private static void TestInspector(SceneComponentRegistry registry, SceneComponentRegistry missing, string path)
    {
        const string boxId = "example.box", bodyId = "example.body";
        const string value = """{ "Size" : [ 11.000, 12e0, 13 ] }""";
        string entity = EntityJson[..^1] + ",\"components\":[" +
            Payload.Replace("""{"Size":[11,12,13]}""", value) + "]}";
        File.WriteAllText(path, "{\"formatVersion\":4,\"scene\":{\"name\":\"Test\",\"entities\":[" + entity + "]}}");
        var box = SceneCodec.Load(path).Entities.Single();
        var initial = box.Components.Single();
        Check(ComponentInspector.Unavailable(initial, missing).Contains("缺少类型"), "missing component");
        var wrong = new SceneComponentRegistry();
        wrong.Register(new SceneComponentCodec<TestBody>(boxId, 1, "v1", () => new TestBody()));
        Check(ComponentInspector.Unavailable(initial, wrong).Contains("版本不符"), "version mismatch");
        foreach (var dirty in new[] { false, true })
        {
            if (dirty) box.AddDefaultComponent(bodyId, registry);
            var before = box.Components;
            Check(!box.SetComponentField(boxId, "Size", InspectorFields.JsonDocumentValue("[11,12,13]"), registry),
                "equivalent vector marked dirty");
            Reject<InvalidOperationException>(() => box.AddDefaultComponent(boxId, registry), "duplicate");
            Reject<InvalidOperationException>(() => box.AddDefaultComponent(boxId, wrong), "duplicate");
            Reject<InvalidOperationException>(() => box.SetComponentField(boxId, "Speed", default, wrong), "incompatible");
            Reject<InvalidDataException>(() => box.SetComponentField(boxId, "Size",
                InspectorFields.JsonDocumentValue("[22,1e100,99]"), registry), "Size");
            Check(!box.RemoveComponent(boxId, wrong) && before == box.Components && initial.Data.GetRawText() == value,
                "invalid edit changed document");
        }
        Check(box.SetComponentField(boxId, "Size", InspectorFields.JsonDocumentValue("[0,0,0]"), registry) &&
              !box.SetComponentField(boxId, "Size", InspectorFields.JsonDocumentValue("[-0,0.0,0e0]"), registry),
              "negative zero marked dirty");
        Check(box.SetComponentField(bodyId, "Speed", InspectorFields.ParseNumber("16777217", true), registry)
            && box.GetComponent<TestBody>(registry).Speed == 16777217 && box.RemoveComponent(bodyId, registry), "int precision");
        foreach (string text in new[] { "-", "1.5", "2147483648" })
            Reject<FormatException>(() => InspectorFields.ParseNumber(text, true), "整数");
        foreach (string text in new[] { "NaN", "1e100", "-Infinity" })
            Reject<FormatException>(() => InspectorFields.ParseNumber(text, false), "有限");
        Console.WriteLine("PASS inspector values: equivalent JSON, duplicate, mismatch, invalid vector, exact int");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference LoadAndExit(SceneAsset retained, out SceneAsset loadedAsset, out Scene loadedScene)
    {
        string previous = Environment.GetEnvironmentVariable("CASCADED_GAME_ASSEMBLY");
        string editor = Environment.GetEnvironmentVariable("CASCADED_EDITOR");
        var assembly = typeof(RecordingScript).Assembly;
        try
        {
            Environment.SetEnvironmentVariable("CASCADED_EDITOR", "1");
            Environment.SetEnvironmentVariable("CASCADED_GAME_ASSEMBLY", assembly.Location);
            Check(GameAssembly.Load(out string reason), reason);
            Check(SceneComponentRegistry.Current.Items.Count == 2, "missing generated codecs");
            loadedAsset = new SceneAsset(retained.Instantiate());
            loadedScene = loadedAsset.Instantiate();
            loadedScene.ValidateComponents(SceneComponentRegistry.Current);
            return new WeakReference(AssemblyLoadContext.All.Single(c => c.IsCollectible &&
                c.Assemblies.Any(a => a.GetName().Name == assembly.GetName().Name)), true);
        }
        finally
        {
            GameAssembly.Shutdown();
            Environment.SetEnvironmentVariable("CASCADED_GAME_ASSEMBLY", previous);
            Environment.SetEnvironmentVariable("CASCADED_EDITOR", editor);
        }
    }
}
