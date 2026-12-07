using System;
using System.IO;
using System.Linq;
using System.Text.Json.Nodes;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace CascadedGame;

internal static class SceneMeshAcceptance
{
    private const string Shader = "Shaders/Test/TestSimpleTriangle";
    private const string Key = "Models/Diamond.mesh";
    private static string SceneFile => AssetDatabase.Current.Registry.GetResourceFullPath("mesh-scene.json");
    private static void Require(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("Scene mesh acceptance: " + message);
    }

    internal static void Step(string phase)
    {
        switch (phase)
        {
            case "create":
                var scene = Scene.Create("Mesh fixture");
                var red = scene.AddEntity("right");
                red.Transform.Position = SceneValues.Vec(.4f, 0, 0);
                red.Transform.Scale = SceneValues.Vec(.5f, .5f, 1);
                red.MeshRenderer = MeshRenderer.FromMesh(Shader, SceneValues.Vec(1, 0, 0), Key);
                var green = scene.AddEntity("left");
                green.Transform.Position = SceneValues.Vec(-.5f, 0, 0);
                green.Transform.Scale = SceneValues.Vec(.4f, .4f, 1);
                green.MeshRenderer = MeshRenderer.FromMesh(Shader, SceneValues.Vec(0, 1, 0), Key);
                var legacy = scene.AddEntity("legacy");
                legacy.Transform.Position = SceneValues.Vec(3, 0, 0);
                legacy.MeshRenderer = MeshRenderer.Create(Shader, SceneValues.Vec(1, 1, 1));
                CheckCodec(scene);
                SceneRuntime.Register(scene);
                break;
            case "close":
                SceneRuntime.Unregister();
                break;
            case "open":
                SceneRuntime.Register(SceneCodec.Load(SceneFile));
                break;
            case "cached":
                break;
            default:
                SceneRuntime.Active.Entities[0].MeshRenderer.MeshPath = phase;
                break;
        }
    }

    private static void CheckCodec(Scene scene)
    {
        SceneCodec.Save(scene, SceneFile);
        byte[] saved = File.ReadAllBytes(SceneFile);
        var doc = JsonNode.Parse(saved);
        var entities = doc["scene"]["entities"].AsArray();
        var reference = entities[0]["meshRenderer"].AsObject();
        Require((int)doc["formatVersion"] == 2 && (string)reference["meshPath"] == Key &&
                !reference.ContainsKey("vertices") && entities[2]["meshRenderer"]["vertices"].AsArray().Count == 9,
                "mixed file shape");
        var loaded = SceneCodec.Load(SceneFile);
        string scratch = SceneFile + ".check";
        SceneCodec.Save(loaded, scratch);
        Require(saved.SequenceEqual(File.ReadAllBytes(scratch)), "round trip changed fields");
        var renderer = scene.Entities[0].MeshRenderer;
        renderer.Vertices = MeshRenderer.DefaultTriangle();
        try { SceneCodec.Save(scene, SceneFile); throw new Exception("saved conflicting geometry"); }
        catch (ArgumentException) { }
        renderer.Vertices = null;
        Require(saved.SequenceEqual(File.ReadAllBytes(SceneFile)), "invalid save overwrote file");

        void Reject()
        {
            File.WriteAllText(scratch, doc.ToJsonString());
            try { SceneCodec.Load(scratch); throw new Exception("loaded invalid geometry"); }
            catch (SceneFormatException ex) when (ex.Message.Contains("meshRenderer")) { }
        }
        reference["vertices"] = entities[2]["meshRenderer"]["vertices"].DeepClone();
        Reject();
        reference.Remove("vertices");
        reference.Remove("meshPath");
        Reject();
        foreach (string path in new[] { "", "  ", "../outside", "C:/outside" })
        {
            reference["meshPath"] = path;
            Reject();
        }
        reference["meshPath"] = 42;
        Reject();

        entities.RemoveAt(0);
        entities.RemoveAt(0);
        doc["formatVersion"] = 1;
        File.WriteAllText(scratch, doc.ToJsonString());
        var old = SceneCodec.Load(scratch);
        Require(old.Entities.Single().Id == scene.Entities[2].Id && old.Entities[0].MeshRenderer.MeshPath == null,
                "legacy scene identity");
        SceneCodec.Save(old, scratch);
        Require((int)JsonNode.Parse(File.ReadAllBytes(scratch))["formatVersion"] == 1, "legacy save version");
    }
}
