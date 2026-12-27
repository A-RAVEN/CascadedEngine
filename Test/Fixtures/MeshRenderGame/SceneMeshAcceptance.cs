using System;
using System.IO;
using System.Linq;
using System.Text.Json.Nodes;
using Scripting.Managed;
using Scripting.Generated.Bindings.GraphicsBackend;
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

    private static PlayerInputSnapshot heldInput;
    private static int inputPresses, inputReleases;
    private static ulong transitionUpdate;

    private static void ObserveInput(PlayerInputSnapshot now)
    {
        var scene = SceneRuntime.Active;
        if (now.MoveForward.Pressed) ++inputPresses;
        if (now.MoveForward.Released) ++inputReleases;
        if (now.MoveForward.Pressed && now.MoveForward.Held) heldInput = now;
        Environment.SetEnvironmentVariable("CASCADED_INPUT_OBSERVED", $"{inputPresses},{inputReleases},{(now.MoveForward.Held ? 1 : 0)}");
        if (heldInput != null && now.MoveForward.Released)
        {
            var captured = heldInput;
            heldInput = null;
            _ = scene.Tasks.RunAsync(_ =>
            {
                bool valid = captured.Update < now.Update && captured.MoveForward.Pressed && captured.MoveForward.Held && now.MoveForward.Released && !now.MoveForward.Held;
                Environment.SetEnvironmentVariable("CASCADED_INPUT_WORKER", valid ? "matched" : "different");
                return valid;
            });
        }
    }

    private static void CheckProjectRenderAccess()
    {
        var backend = ScriptRenderBackend.Current;
        using var target = backend.CreateCaptureTarget(32, 32) ?? throw new InvalidOperationException(backend.GetLastError());
        using var graph = backend.CreateGraph() ?? throw new InvalidOperationException(backend.GetLastError());
        float[] vertices = { -1, -1, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 1, -1, 0, 1, 0, 0 };
        var bytes = System.Runtime.InteropServices.MemoryMarshal.AsBytes(vertices.AsSpan()).ToArray();
        Require(graph.AddBuffer("vertices", new GPUBufferDescriptor { count = 3, stride = 24 }, bytes) == 0, graph.GetLastError());
        Require(graph.SetPositionColorStream("geometry", 24, 0, 12) == 0, graph.GetLastError());
        Require(graph.AddTrianglePass(target, "Project::" + Shader, "geometry", "vertices", 3, 0, 0, 0, 1) == 0,
            graph.GetLastError());
        Require(backend.SubmitGraph(graph) == 0, backend.GetLastError());
        backend.WaitIdle();
    }

    internal static void Step(string phase, PlayerInputSnapshot input)
    {
        switch (phase)
        {
            case "play.move":
                var playing = SceneRuntime.Active;
                var moved = playing.Entities.Single(e => e.Id == Environment.GetEnvironmentVariable("CASCADED_PLAY_ENTITY"));
                Require(moved.Transform.Position.x == -.75f && moved.MeshRenderer.MeshPath == Key,
                    "play did not start with the unsaved transform and mesh reference");
                moved.Transform.Position.x = -.55f;
                SceneRuntime.SelectCamera(playing, playing.Entities.Single(e => e.Camera != null).Id);
                break;
            case "play.input":
            case "input.begin":
                Environment.SetEnvironmentVariable("CASCADED_INPUT_WORKER", null);
                Environment.SetEnvironmentVariable("CASCADED_INPUT_TRANSITION", null);
                inputPresses = inputReleases = 0;
                heldInput = null;
                if (phase == "input.begin") SceneRuntime.Register(Scene.Create("Input fixture"));
                break;
            case "input.leave":
                Require(SceneRuntime.Active != null && input.MoveForward == new ButtonState(false, true, false), "held in A");
                transitionUpdate = input.Update;
                SceneRuntime.Unregister();
                break;
            case "input.empty":
            case "input.enter":
            case "input.resumed":
                Require(input.Update == ++transitionUpdate && input.MoveForward == new ButtonState(false, true, false),
                    $"input changed across scene transition at {phase}");
                Require((SceneRuntime.Active == null) == (phase != "input.resumed"), "unexpected active scene");
                if (phase == "input.enter") SceneRuntime.Register(Scene.Create("Input fixture B"));
                if (phase == "input.resumed") Environment.SetEnvironmentVariable("CASCADED_INPUT_TRANSITION", "matched");
                break;
            case "input.observe":
                ObserveInput(input);
                break;
            case "create":
                CheckProjectRenderAccess();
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
                legacy.MeshRenderer = Cascaded.Samples.Mesh3D.MeshPrimitives.Triangle(Shader, SceneValues.Vec(1, 1, 1));
                CheckCodec(scene);
                CheckSceneAsset(scene);
                break;
            case "close":
                SceneRuntime.Unregister();
                break;
            case "open":
                SceneRuntime.Register(((SceneAsset)AssetDatabase.Current.Load("Levels/runtime.scene")).Instantiate());
                break;
            case "editorCamera":
                var db = AssetDatabase.Current;
                string content = Environment.GetEnvironmentVariable("CASCADED_SOURCE_IMPORTERS_DIR");
                var editorScene = db.OpenScene(content, "Level.scene").Instantiate();
                var gameCamera = editorScene.AddEntity("Game camera");
                gameCamera.Transform.Position = SceneValues.Vec(-.55f, 0, 1);
                gameCamera.Camera = new Camera();
                var runtime = db.SaveScene("Level.scene", editorScene, content).Instantiate();
                SceneRuntime.Register(runtime);
                SceneRuntime.SelectCamera(runtime, gameCamera.Id);
                break;
            case "camera":
                CreateCameraScene();
                break;
            case "reverse":
                SceneRuntime.Active.Entities.Reverse();
                break;
            case "rotate":
                SceneRuntime.Active.Entities.Single(e => e.Name == "foreground").Transform.Rotation.z = MathF.PI / 2;
                break;
            case "moveNear":
                SceneRuntime.Active.Entities.Single(e => e.Name == "foreground").Transform.Position.x -= 3;
                break;
            case "restoreNear":
                SceneRuntime.Active.Entities.Single(e => e.Name == "foreground").Transform.Position.x = -.4f;
                break;
            case "moveCamera":
                SceneRuntime.Active.Entities.Single(e => e.Name == "front").Transform.Position.x = 1;
                break;
            case "backCamera":
                var active = SceneRuntime.Active;
                SceneRuntime.SelectCamera(active, active.Entities.Single(e => e.Name == "back").Id);
                foreach (string invalid in new[] { Guid.NewGuid().ToString(), active.Entities.Single(e => e.Name == "foreground").Id })
                {
                    try { SceneRuntime.SelectCamera(active, invalid); throw new Exception("accepted invalid selection"); }
                    catch (SceneRenderException ex) when (ex.Message.Contains(invalid)) { }
                }
                break;
            case "reactivate":
                var previous = SceneRuntime.Active;
                var fresh = ((SceneAsset)AssetDatabase.Current.Load("Levels/camera.scene")).Instantiate();
                SceneRuntime.Register(fresh);
                try { SceneRuntime.SelectCamera(previous, fresh.Entities.Single(e => e.Name == "back").Id);
                    throw new Exception("retired scene instance controlled the fresh camera"); }
                catch (SceneRenderException) { }
                break;
            case "hierarchy":
                CreateHierarchyScene();
                break;
            case "hierarchyMoveParent":
                SceneRuntime.Active.Entities.Single(e => e.Name == "parent").Transform.Position.x = .5f;
                break;
            case "hierarchyRestore":
                var restoredHierarchy = ((SceneAsset)AssetDatabase.Current.Load("Levels/hierarchy.scene")).Instantiate();
                Require(restoredHierarchy.Entities.Single(e => e.Name == "parent").Transform.Position.x == -.5f,
                    "hierarchy play edit mutated saved asset");
                SceneRuntime.Register(restoredHierarchy);
                SceneRuntime.SelectCamera(restoredHierarchy, restoredHierarchy.Entities.Single(e => e.Name == "cam").Id);
                break;
            case "hierarchyCycle":
                CreateCycleHierarchyScene();
                break;
            case "empty":
                SceneRuntime.Active.Entities.RemoveAll(entity => entity.MeshRenderer != null);
                break;
            case "missingEntry":
                SceneRuntime.Active.Entities.Single(e => e.Name == "foreground").MeshRenderer.ShaderPath = "Project::Shaders/UnavailableEntry";
                break;
            case "missingBlock":
                SceneRuntime.Active.Entities.Single(e => e.Name == "foreground").MeshRenderer.ShaderPath = "Shaders/Test/TestTriangleWithConstantColor";
                break;
            case "cached":
                break;
            case string request when request.StartsWith("load:", StringComparison.Ordinal):
                var draft = ((SceneAsset)AssetDatabase.Current.Load("Levels/runtime.scene")).Instantiate();
                var path = request.Substring("load:".Length);
                var entity = draft.Entities[0];
                entity.MeshRenderer.MeshPath = path;
                if (Environment.GetEnvironmentVariable("MESH_FIXTURE_LATE") == "1")
                {
                    draft.Entities.RemoveAt(0);
                    draft.Entities.Add(entity);
                }
                string file = SceneFile + ".referenced";
                SceneCodec.Save(draft, file);
                var loaded = SceneCodec.Load(file);
                Require(loaded.Entities.Single(e => e.Id == entity.Id).MeshRenderer.MeshPath == path, "bad reference not preserved");
                SceneRuntime.Register(loaded);
                break;
            default:
                SceneRuntime.Active.Entities[0].MeshRenderer.MeshPath = phase;
                break;
        }
    }

    private static void CreateCameraScene()
    {
        var scene = Scene.Create("Camera fixture");
        void Mesh(string name, string shader, float x, float y, float z, float s, bool red)
        {
            var e = scene.AddEntity(name);
            e.Transform.Position = SceneValues.Vec(x, y, z);
            e.Transform.Scale = SceneValues.Vec(-s, s, s);
            e.MeshRenderer = MeshRenderer.FromMesh(shader, red ? SceneValues.Vec(1, 0, 0) : SceneValues.Vec(0, 1, 0), Key);
        }
        Mesh("foreground", Shader, -.4f, .2f, -2, 1, true);
        Mesh("background", "Shaders/Test/TestSceneColor", .8f, .4f, -4, 2, false);
        Mesh("before near", Shader, 0, .35f, -.5f, .12f, true);
        Mesh("beyond far", Shader, 0, -8.4f, -12, 2, true);
        var front = scene.AddEntity("front");
        front.Camera = new Camera { VerticalFovDegrees = 90, NearClip = 1, FarClip = 10 };
        front.Transform.Scale = SceneValues.Vec(-2, 0, 3);
        var back = scene.AddEntity("back");
        back.Transform.Position.z = -6;
        back.Transform.Rotation.y = MathF.PI;
        back.Camera = new Camera { VerticalFovDegrees = 90, NearClip = 1, FarClip = 10 };
        var db = AssetDatabase.Current;
        const string assetKey = "Levels/camera.scene";
        var asset = db.SaveScene(assetKey, scene);
        var bytes = asset.Serialize();
        Require((int)JsonNode.Parse(bytes)["formatVersion"] == 3, "v3 version");
        var a = asset.Instantiate();
        var b = ((SceneAsset)db.Load(assetKey)).Instantiate();
        var lens = a.Entities.Single(e => e.Id == front.Id).Camera;
        lens.FarClip = float.PositiveInfinity;
        try { db.SaveScene(assetKey, a); throw new Exception("saved invalid camera"); }
        catch (ArgumentException ex) when (ex.Message.Contains("farClip")) { }
        Require(((SceneAsset)db.Load(assetKey)).Serialize().SequenceEqual(bytes) &&
                b.Entities.Single(e => e.Id == front.Id).Camera.FarClip == 10, "invalid camera replaced asset or sibling");
        var doc = JsonNode.Parse(bytes);
        var camera = doc["scene"]["entities"][4]["camera"].AsObject();
        string invalidPath = SceneFile + ".invalid";
        foreach (var (field, value) in new[] { ("verticalFovDegrees", 180), ("nearClip", 0), ("farClip", 1) })
        {
            var original = camera[field].DeepClone();
            camera[field] = value;
            File.WriteAllText(invalidPath, doc.ToJsonString());
            try { SceneCodec.Load(invalidPath); throw new Exception("loaded invalid camera"); }
            catch (SceneFormatException ex) when (ex.Message.Contains(field)) { }
            camera[field] = original;
        }
        camera.Remove("nearClip");
        File.WriteAllText(invalidPath, doc.ToJsonString());
        try { SceneCodec.Load(invalidPath); throw new Exception("loaded incomplete camera"); }
        catch (SceneFormatException ex) when (ex.Message.Contains("nearClip")) { }
        SceneRuntime.Register(b);
        SceneRuntime.SelectCamera(b, front.Id);
        try { SceneRuntime.SelectCamera(a, back.Id); throw new Exception("selected from inactive scene"); }
        catch (SceneRenderException) { }
    }

    private static void CreateHierarchyScene()
    {
        var scene = Scene.Create("Hierarchy fixture");
        var parent = scene.AddEntity("parent");
        parent.Transform.Position = SceneValues.Vec(-.5f, 0, -2);
        var child = scene.AddEntity("child");
        child.Transform.Position = SceneValues.Vec(0, 0, 0);
        child.Transform.Scale = SceneValues.Vec(.9f, .9f, .9f);
        child.MeshRenderer = MeshRenderer.FromMesh(Shader, SceneValues.Vec(1, 0, 0), Key);
        child.AddComponent(new Cascaded.Samples.Mesh3D.TransformParent { ParentId = parent.Id });
        var cam = scene.AddEntity("cam");
        cam.Camera = new Camera { VerticalFovDegrees = 90, NearClip = 0.5f, FarClip = 10 };

        var db = AssetDatabase.Current;
        const string assetKey = "Levels/hierarchy.scene";
        var asset = db.SaveScene(assetKey, scene);
        var bytes = asset.Serialize();
        Require((int)JsonNode.Parse(bytes)["formatVersion"] == 4, "hierarchy v4 version");
        var loaded = ((SceneAsset)db.Load(assetKey)).Instantiate();
        var loadedChild = loaded.Entities.Single(e => e.Name == "child");
        Require(loadedChild.TryGetComponent<Cascaded.Samples.Mesh3D.TransformParent>(out var rel) && rel.ParentId == parent.Id,
            "hierarchy parent uuid lost on reload");
        SceneRuntime.Register(loaded);
        SceneRuntime.SelectCamera(loaded, loaded.Entities.Single(e => e.Name == "cam").Id);
    }

    private static void CreateCycleHierarchyScene()
    {
        var scene = Scene.Create("Cycle hierarchy fixture");
        var cycA = scene.AddEntity("cycA");
        var cycB = scene.AddEntity("cycB");
        cycA.AddComponent(new Cascaded.Samples.Mesh3D.TransformParent { ParentId = cycB.Id });
        cycB.AddComponent(new Cascaded.Samples.Mesh3D.TransformParent { ParentId = cycA.Id });
        var orphan = scene.AddEntity("orphan");
        orphan.AddComponent(new Cascaded.Samples.Mesh3D.TransformParent { ParentId = "missing-parent-id" });
        var healthy = scene.AddEntity("healthy");
        healthy.Transform.Position = SceneValues.Vec(.5f, 0, -2);
        healthy.Transform.Scale = SceneValues.Vec(.9f, .9f, .9f);
        healthy.MeshRenderer = MeshRenderer.FromMesh(Shader, SceneValues.Vec(0, 1, 0), Key);
        var cam = scene.AddEntity("cam");
        cam.Camera = new Camera { VerticalFovDegrees = 90, NearClip = 0.5f, FarClip = 10 };
        SceneRuntime.Register(scene);
        SceneRuntime.SelectCamera(scene, cam.Id);
    }

    private static void CheckSceneAsset(Scene scene)
    {
        var db = AssetDatabase.Current;
        const string key = "Levels/editor.scene";
        string product = db.Registry.GetResourceFullPath(key);
        string content = Environment.GetEnvironmentVariable("CASCADED_SOURCE_IMPORTERS_DIR");
        string source = Path.Combine(content, key);
        Directory.CreateDirectory(Path.GetDirectoryName(source));
        SceneCodec.Save(scene, source);
        Require(((SceneAsset)db.Create(SceneAsset.TypeName, key)).Instantiate().Entities.Count == 0, "empty asset");
        var asset = db.OpenScene(content, key);
        var a = asset.Instantiate();
        var b = asset.Instantiate();
        SceneRuntime.Register(b);
        var activation = b.Tasks;
        try { _ = a.Tasks; throw new Exception("editing instance shared the runtime activation"); }
        catch (InvalidOperationException) { }
        float vertex = b.Entities[2].MeshRenderer.Vertices[0];
        a.Entities[2].MeshRenderer.Vertices[0] = 9;
        a.Entities[0].Transform.Position.x = 7;
        a.AddEntity("only A");
        db.SaveAll();
        Require(b.Entities.Count == 3 && b.Entities[2].MeshRenderer.Vertices[0] == vertex &&
                b.Entities[0].Transform.Position.x == .4f && a.Entities[0].Id == b.Entities[0].Id &&
                asset.MeshPaths.Single() == Key && asset.ShaderPaths.Single() == Shader &&
                File.ReadAllBytes(source).SequenceEqual(File.ReadAllBytes(product)), "shared scene snapshot");
        const string other = "Levels/unrelated.scene";
        db.SaveScene(other, b);
        string otherFile = db.Registry.GetResourceFullPath(other);
        File.SetLastWriteTimeUtc(otherFile, new DateTime(2001, 1, 1));
        var untouched = File.GetLastWriteTimeUtc(otherFile);
        byte[] previous = File.ReadAllBytes(product);
        foreach (var path in new[] { source, product })
        {
            using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            {
                try { db.SaveScene(key, a, content); throw new Exception("saved locked file " + path); }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
            Require(db.Registry.HasResource(key) && previous.SequenceEqual(File.ReadAllBytes(source)) &&
                    previous.SequenceEqual(File.ReadAllBytes(product)), "failed save lost previous version");
        }
        db.SaveScene(key, a, content);
        var fresh = ((SceneAsset)db.Load(key)).Instantiate();
        Require(fresh.Entities.Count == 4 && fresh.Entities[2].MeshRenderer.Vertices[0] == 9 &&
                fresh.Entities[0].Transform.Position.x == 7 && fresh.Entities[0].Id == b.Entities[0].Id &&
                b.Entities.Count == 3 && File.ReadAllBytes(product).SequenceEqual(File.ReadAllBytes(source)), "save/reopen");
        File.WriteAllText(source, "{}");
        try { db.OpenScene(content, key); throw new Exception("accepted corrupt scene"); }
        catch (AssetFormatException) { }
        Require(db.Registry.HasResource(key) && ((SceneAsset)db.Load(key)).Instantiate().Entities.Count == 4,
                "corrupt source replaced product");
        db.SaveScene("Levels/runtime.scene", b, db.Registry.GetResourceRootPath());
        Require(File.GetLastWriteTimeUtc(otherFile) == untouched && ReferenceEquals(SceneRuntime.Active, b) &&
                !activation.Token.IsCancellationRequested && a.Entities.Count == 4, "single commit affected another owner");
        var v1 = db.OpenScene(db.Registry.GetResourceRootPath(), "legacy.scene").Instantiate();
        Require(v1.Entities.Single().Id == scene.Entities[2].Id, "v1 asset identity");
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
        renderer.Vertices = new float[9];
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
        File.Copy(scratch, AssetDatabase.Current.Registry.GetResourceFullPath("legacy.scene"), true);
        Require((int)JsonNode.Parse(File.ReadAllBytes(scratch))["formatVersion"] == 1, "legacy save version");
    }
}
