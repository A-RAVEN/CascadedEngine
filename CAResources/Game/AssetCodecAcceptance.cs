using System;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Threading;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace CascadedGame;

// Invoked by the native host integration test in its own resource root.
internal static class AssetCodecAcceptance
{
    private const string Id = "game.model-display";
    private const string Path = "display.asset";
    private const string Fixture = """
        {"data":{"Variants":[{"Scale":2.5,"Mode":1}],"Tags":[null,"npc"],"Visible":true,"MeshPath":"Models/tree.mesh"},"version":1,"type":"game.model-display"}
        """;

    private static void Check(bool condition, string detail)
    {
        if (!condition) throw new InvalidOperationException("Asset codec: " + detail);
    }

    private static void Put(string path, byte[] bytes)
    {
        using var stream = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.ReadWrite);
        stream.Write(bytes);
    }

    internal static void Run()
    {
        var db = AssetDatabase.Current;
        Check(ReferenceEquals(db, AssetDatabase.Current), "database lifetime");
        var scene = Scene.Create("asset codecs");
        SceneRuntime.Register(scene);
        try
        {
            int caller = Environment.CurrentManagedThreadId;
            var verified = scene.Tasks.RunAsync(ct =>
            {
                Check(caller != Environment.CurrentManagedThreadId, "worker");
                var value = (ModelDisplay)GeneratedAssetCodec.Decode(Encoding.UTF8.GetBytes(Fixture), Path);
                Check(value.MeshPath == "Models/tree.mesh" && value.Visible &&
                    value.Variants.Single().Mode == DisplayMode.Wireframe && value.Variants[0].Scale == 2.5f &&
                    value.Tags.SequenceEqual(new string[] { null, "npc" }), "handwritten input");
                using var json = JsonDocument.Parse(new ModelDisplay { MeshPath = "oak", Tags = null }.Serialize());
                var data = json.RootElement.GetProperty("data");
                return data.GetProperty("MeshPath").GetString() == "oak" &&
                    data.GetProperty("Variants").GetArrayLength() == 0 &&
                    data.GetProperty("Tags").ValueKind == JsonValueKind.Null;
            });
            Check(verified.WaitAsync(TimeSpan.FromSeconds(8)).GetAwaiter().GetResult(), "independent writer");
        }
        finally { SceneRuntime.Unregister(); }

        var conflict = new GeneratedAssetCodec<ModelDisplay>(Id, 99,
            (ref Utf8JsonReader _) => throw new Exception("conflicting reader used"),
            (_, _) => throw new Exception("conflicting writer used"));
        try { GeneratedAssetCodec.Register(conflict); throw new Exception("accepted conflicting ID"); }
        catch (InvalidOperationException ex) when (ex.Message.Contains(Id)) { }
        var created = (ModelDisplay)db.Create(Id, Path);
        created.MeshPath = "Models/oak.mesh";
        created.Variants = new[] { new DisplayVariant { Mode = DisplayMode.Wireframe, Scale = 3 } };
        created.Tags.Add(new string('x', 2048));
        db.SaveAll();
        long originalLength = new FileInfo(db.Registry.GetResourceFullPath(Path)).Length;
        created.Tags.Clear();
        created.Tags.Add("tree");
        db.SaveAll();
        Check(new FileInfo(db.Registry.GetResourceFullPath(Path)).Length < originalLength, "shorter rewrite");
        Check(db.Registry.ReleaseResource(Path), "release before reload");
        var restored = (ModelDisplay)db.Load(Path);
        Check(restored != created && restored.MeshPath == created.MeshPath && restored.Visible &&
            restored.Variants.Single().Scale == 3 && restored.Variants[0].Mode == DisplayMode.Wireframe &&
            restored.Tags.Single() == "tree", "registered disk roundtrip");

        var fullPath = db.Registry.GetResourceFullPath(Path);
        // Use an old timestamp to detect a rewrite even on a coarse filesystem.
        // Equality is judged by content, including edits with an unchanged timestamp.
        byte[] original = File.ReadAllBytes(fullPath);
        File.SetLastWriteTimeUtc(fullPath, DateTime.UtcNow.AddHours(-2));
        DateTime marker = File.GetLastWriteTimeUtc(fullPath);
        db.SaveAll();
        Check(File.GetLastWriteTimeUtc(fullPath) == marker && original.SequenceEqual(File.ReadAllBytes(fullPath)),
            "unchanged resource rewritten");
        restored.MeshPath = "Models/elm.mesh";
        db.SaveAll();
        var edited = File.ReadAllBytes(fullPath);
        Check(edited.Length == original.Length && !edited.SequenceEqual(original) &&
            Encoding.UTF8.GetString(edited).Contains("Models/elm.mesh"), "same length in-place edit");
        restored.MeshPath = "Models/oak.mesh";
        db.SaveAll();
        Check(original.SequenceEqual(File.ReadAllBytes(fullPath)), "restored contents");
        var stamp = File.GetLastWriteTimeUtc(fullPath);
        Put(fullPath, edited);
        File.SetLastWriteTimeUtc(fullPath, stamp);
        db.SaveAll();
        Check(original.SequenceEqual(File.ReadAllBytes(fullPath)), "external edit with same timestamp");
        File.Delete(fullPath);
        db.SaveAll();
        Check(original.SequenceEqual(File.ReadAllBytes(fullPath)), "missing file not rebuilt");
        EngineLog.Write($"[asset-save] verified unchanged, same length, external edit and missing file size={original.Length}");
        foreach (string broken in new[] { Fixture.Replace(Id, "unknown"), Fixture.Replace("\"version\":1", "\"version\":2"),
            Fixture.Replace("\"Mode\":1", "\"Mode\":1,\"Mode\":1"), Fixture[..^1], Fixture + "!",
            Fixture.Replace("true", "123"), Fixture.Replace("\"Visible\":true,", "") })
        {
            Put(fullPath, Encoding.UTF8.GetBytes(broken));
            try { db.Load(Path); throw new Exception("accepted corrupt file: " + broken); }
            catch (AssetFormatException ex) when (ex.AssetPath == Path && ex.Message.Length > Path.Length) { }
            Check(db.Registry.HasResource(Path), "lost old entry");
            db.SaveAll();
            using var stream = new FileStream(fullPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
            using var saved = JsonDocument.Parse(stream);
            Check(saved.RootElement.GetProperty("data").GetProperty("MeshPath").GetString() == "Models/oak.mesh",
                "old entry contents");
        }
        // Handwritten v1 binary fixtures: one RGBA8 texel and an empty mesh.
        Legacy(db, "legacy.texture", "4341545801000000010000000100000006000000040000000000000012345678");
        Legacy(db, "legacy.mesh", "43414D4801000000000000000000000000000000000000000000000000000000");
        Check(AssetFactoryBase.PendingCount == 0, "pending factory objects");
        EngineLog.Write("Asset codecs verified disk, worker, failure preservation and legacy bytes");
    }

    private static void Legacy(AssetDatabase db, string path, string hex)
    {
        byte[] bytes = Convert.FromHexString(hex);
        string fullPath = db.Registry.GetResourceFullPath(path);
        Put(fullPath, bytes);
        var resource = db.Load(path);
        if (resource is Texture2D texture)
            Check(texture.Width == 1 && texture.Height == 1 && texture.Pixels.SequenceEqual(bytes[^4..]), "CATX fields");
        else Check(resource is Mesh mesh && mesh.VertexCount == 0 && mesh.IndexCount == 0, "CAMH fields");
        db.SaveAll();
        using var file = new FileStream(fullPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
        var actual = new byte[file.Length];
        file.ReadExactly(actual);
        Check(bytes.SequenceEqual(actual), "legacy file " + path);
    }
}
