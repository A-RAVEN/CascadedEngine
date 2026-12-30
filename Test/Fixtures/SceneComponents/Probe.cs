using System;
using System.Numerics;
using System.IO;
using System.Linq;
using Scripting.Managed.Assets;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Scene;

public sealed class ComponentProbe : IGameScript, IProjectSceneComponents
{
    public void RegisterSceneComponents(SceneComponentRegistry registry)
    {
        var name = FixtureVersion.Name;
        if (name != "SceneBad") Cascaded.Generated.Fixture.Counter.SceneComponents.Register(registry);
        if (name is not ("SceneA" or "SceneLost")) Cascaded.Generated.Fixture.Sampler.SceneComponents.Register(registry);
        Cascaded.Generated.GameScripts.SceneComponents.Register(registry);
    }
    public void OnEngineReady() { }
    public void OnStart()
    {
        if (!FixtureVersion.Name.StartsWith("Scene")) Check("START");
        Environment.SetEnvironmentVariable("CA_SCENE_VERSION", FixtureVersion.Name);
    }
    public void OnUpdate(GameUpdateContext update)
    {
        if (Environment.GetEnvironmentVariable("CA_SCENE_STORAGE") == "1")
        {
            Environment.SetEnvironmentVariable("CA_SCENE_STORAGE", null);
            Storage();
            Environment.SetEnvironmentVariable("CA_SCENE_STORED", "v4,11,22,77,v3");
        }
        if (update.Play != null && Environment.GetEnvironmentVariable("CA_BODY_PLAY") is string id)
        {
            Environment.SetEnvironmentVariable("CA_BODY_PLAY", null);
            var chosen = SceneRuntime.Active.Entities.Single(e => e.Id == id);
            Body body = chosen.GetComponent<Body>();
            int layer = body.Layer;
            body.Layer = -64;
            chosen.SetComponent(body);
            Environment.SetEnvironmentVariable("CA_BODY_VALUE", FormattableString.Invariant(
                $"{chosen.Id},{layer},{chosen.GetComponent<Body>().Layer},{chosen.GetComponent<B.BoxCollider>().Layer}"));
        }
        if (update.Play != null && Environment.GetEnvironmentVariable("CA_SCENE_PLAY") == "1")
        {
            Environment.SetEnvironmentVariable("CA_SCENE_PLAY", null);
            var entity = SceneRuntime.Active.Entities[0];
            var first = entity.GetComponent<A.BoxCollider>();
            string zone = FixtureVersion.Name == "SceneA" ? "missing" : entity.GetComponent<B.BoxCollider>().Layer.ToString();
            entity.SetComponent(new A.BoxCollider { Extents = new(33,44,55) });
            Environment.SetEnvironmentVariable("CA_SCENE_VALUE", FormattableString.Invariant(
                $"{FixtureVersion.Name},{entity.Transform.Position.x},{first.Extents.X},{entity.GetComponent<A.BoxCollider>().Extents.X},{zone}"));
        }
        if (Environment.GetEnvironmentVariable("CA_COMPONENT_READ") != "1") return;
        Environment.SetEnvironmentVariable("CA_COMPONENT_READ", null);
        Check("CURRENT");
    }

    private static void Storage()
    {
        var db = AssetDatabase.Current;
        var root = Path.Combine(Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT"), "CAResources");
        const string key = "Snapshots.scene";
        var scene = Scene.Create("Snapshots");
        var first = scene.AddEntity("A");
        first.Camera = new Camera { FarClip = 100 };
        first.MeshRenderer = MeshRenderer.FromMesh("Shaders/Test/TestSceneColor", SceneValues.Vec(1,0,0), "Models/A.mesh");
        first.AddComponent(new A.BoxCollider { Extents = new(11,12,13) });
        scene.AddEntity("B").AddComponent(new A.BoxCollider { Extents = new(77,78,79) });
        var snapshot = db.SaveScene(key, scene, root);
        var a = snapshot.Instantiate();
        var b = db.OpenScene(root, key).Instantiate();
        a.Entities[0].SetComponent(new A.BoxCollider { Extents = new(22,23,24) });
        var bytes = snapshot.Serialize();
        using var file = JsonDocument.Parse(bytes);
        if (file.RootElement.GetProperty("formatVersion").GetInt32() != 4 ||
            !bytes.SequenceEqual(File.ReadAllBytes(Path.Combine(root,key))) ||
            !bytes.SequenceEqual(File.ReadAllBytes(db.Registry.GetResourceFullPath(key))) ||
            b.Entities[0].Id != first.Id || b.Entities[0].GetComponent<A.BoxCollider>().Extents.X != 11 ||
            b.Entities[0].Camera.FarClip != 100 || b.Entities[0].MeshRenderer.MeshPath != "Models/A.mesh" ||
            a.Entities[0].GetComponent<A.BoxCollider>().Extents.X != 22 ||
            a.Entities[1].GetComponent<A.BoxCollider>().Extents.X != 77 ||
            snapshot.Instantiate().Entities[0].GetComponent<A.BoxCollider>().Extents.X != 11)
            throw new Exception("Scene asset snapshots");
        foreach (var e in a.Entities) e.RemoveComponent<A.BoxCollider>();
        db.SaveScene(key, a, root);
        var downgraded = (SceneAsset)db.Load(key);
        using var v3 = JsonDocument.Parse(downgraded.Serialize());
        if (v3.RootElement.GetProperty("formatVersion").GetInt32() != 3 ||
            downgraded.Instantiate().Entities[0].Camera.FarClip != 100 ||
            downgraded.MeshPaths.Single() != "Models/A.mesh") throw new Exception("Scene asset downgrade");
        string product = db.Registry.GetResourceFullPath(key);
        File.WriteAllText(product, System.Text.Encoding.UTF8.GetString(bytes).Replace("Extents", "BrokenField"));
        try { db.OpenScene(db.Registry.GetResourceRootPath(), key); throw new Exception("bad same-root scene"); }
        catch (AssetFormatException ex) when (ex.Message.Contains("BrokenField")) { }
        File.WriteAllBytes(product, downgraded.Serialize());
    }

    private static void Check(string marker)
    {
        var table = SceneComponentRegistry.Current;
        var box = table.Get<A.BoxCollider>();
        var other = table.Get<B.BoxCollider>();
        var shape = box.With(box.CreateDefault(), "Extents", new Vector3(11, 13, 17));
        using var data = JsonDocument.Parse(box.Encode(shape));
        var value = other.With(other.CreateDefault(), "Layer", 91);
        if (table.Items.Count != 4 || box.Id != "fixture.box" || other.Id != "fixture.zone" ||
            box.Decode(data.RootElement).Extents != new Vector3(11, 13, 17) || other.Get<int>(value, "Layer") != 91 ||
            table.Get<Body>().CreateDefault().Mode != BodyMode.Dynamic ||
            table.Get<Tag>().CreateDefault().Label != "default")
            throw new Exception("Invalid scene component table");
        Environment.SetEnvironmentVariable("CA_COMPONENT_" + marker,
            FixtureVersion.Name + "," + other.CreateDefault().Layer + ",11,13,17,91");
    }
}
