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
        Preview(db, restored);
        // Handwritten v1 binary fixtures: one RGBA8 texel and an empty mesh.
        Legacy(db, "legacy.texture", "4341545801000000010000000100000006000000040000000000000012345678");
        Legacy(db, "legacy.mesh", "43414D4801000000000000000000000000000000000000000000000000000000");
        Check(AssetFactoryBase.PendingCount == 0, "pending factory objects");
        EngineLog.Write("Asset codecs verified disk, worker, failure preservation and legacy bytes");
    }

    private static void Preview(AssetDatabase db, ModelDisplay ordinary)
    {
        const string key = "preview.asset";
        string root = System.IO.Path.Combine(db.Registry.GetResourceRootPath(), "source");
        Directory.CreateDirectory(root);
        string source = System.IO.Path.Combine(root, key);
        string product = db.Registry.GetResourceFullPath(key);
        var original = new ModelDisplay { MeshPath = "start.mesh" }.Serialize();
        Put(source, original);
        Put(product, original);
        var doc = db.OpenDocument(root, key);
        Check(!db.Registry.HasResource(key), "selection wrote registration");
        using var scope = db.OpenScope();
        using var input = JsonDocument.Parse("\"changed.mesh\"");
        Check(doc.SetField("MeshPath", input.RootElement), "initial preview");
        var handle = scope.Acquire<ModelDisplay>(key);
        Check(doc.Restore() && scope.TryResolve(handle, out var restored) && restored.MeshPath == "start.mesh",
            "restored handle");
        Check(doc.SetField("MeshPath", input.RootElement) && db.ContentRevision(key) == 3, "published revision");
        try { db.Load(key); throw new Exception("load replaced preview"); }
        catch (InvalidOperationException ex) when (ex.Message.Contains("编辑文档")) { }
        Check(doc.UndoCount == 3 && doc.RedoCount == 0 && doc.Undo() && !doc.Dirty && doc.Redo(),
            "restoration must be undoable");
        using var second = JsonDocument.Parse("\"transient.mesh\"");
        doc.PreviewField("MeshPath", second.RootElement);
        doc.PreviewField("MeshPath", input.RootElement);
        doc.EndContinuous(false);
        Check(doc.UndoCount == 3 && doc.RedoCount == 0, "zero net adjustment");
        ordinary.MeshPath = "changed-ordinary.mesh";
        db.SaveAll();
        Check(scope.TryResolve(handle, out var preview) && preview.MeshPath == "changed.mesh" && doc.Dirty &&
            original.SequenceEqual(File.ReadAllBytes(source)) && original.SequenceEqual(File.ReadAllBytes(product)) &&
            File.ReadAllBytes(db.Registry.GetResourceFullPath(Path)).SequenceEqual(ordinary.Serialize()), "bulk preview isolation");
        foreach (string conflict in new[] { source, product })
        {
            Put(conflict, "external"u8.ToArray());
            try { doc.Save(); throw new Exception("external conflict ignored"); }
            catch (IOException ex) when (ex.Message.Contains("外部")) { }
            db.SaveAll();
            Check(doc.Dirty && File.ReadAllText(conflict) == "external" && doc.UndoCount == 3 &&
                doc.RedoCount == 0 && doc.Undo() && !doc.Dirty && doc.Redo() && doc.Dirty &&
                scope.TryResolve(handle, out var pending) && pending.MeshPath == "changed.mesh" &&
                File.ReadAllText(conflict) == "external", "external data or savepoint lost");
            Put(conflict, original);
        }
        doc.Save();
        Check(!doc.Dirty && scope.TryResolve(handle, out var after) && after.MeshPath == "changed.mesh" &&
            File.ReadAllBytes(source).SequenceEqual(after.Serialize()) && File.ReadAllBytes(product).SequenceEqual(after.Serialize()),
            "save changed registration");
        doc.Close();
        Check(scope.TryResolve(handle, out var returned), "handle after release");
        var saved = File.ReadAllBytes(source);
        var previous = File.ReadAllBytes(db.Registry.GetResourceFullPath(Path));
        returned.MeshPath = "after-release.mesh";
        ordinary.MeshPath = "ordinary-again.mesh";
        Check(File.ReadAllBytes(product).SequenceEqual(saved) && !saved.SequenceEqual(returned.Serialize()) &&
            !previous.SequenceEqual(ordinary.Serialize()), "unchanged before bulk");
        db.SaveAll();
        Check(File.ReadAllBytes(product).SequenceEqual(returned.Serialize()) &&
            File.ReadAllBytes(source).SequenceEqual(saved) &&
            File.ReadAllBytes(db.Registry.GetResourceFullPath(Path)).SequenceEqual(ordinary.Serialize()), "bulk after release");
        EngineLog.Write("[asset-edit] returned registration and ordinary asset both written, source unchanged");
        var single = db.OpenDocument(db.Registry.GetResourceRootPath(), key);
        using var hide = JsonDocument.Parse("false");
        single.SetField("Visible", hide.RootElement);
        single.Save();
        single.Close();
        Check(scope.TryResolve(handle, out var same) && !same.Visible &&
            File.ReadAllBytes(product).SequenceEqual(same.Serialize()), "single root");
        Check(db.Registry.ReleaseResource(key), "release after single root");
        AdoptExternal(db, root);
        EngineLog.Write("[asset-edit] registration stable, preview isolated, ordinary changed, source/product conflicts, single root");
    }

    private static void AdoptExternal(AssetDatabase db, string root)
    {
        const string key = "adopt.asset";
        string source = System.IO.Path.Combine(root, key);
        string product = db.Registry.GetResourceFullPath(key);
        byte[] original = new ModelDisplay { MeshPath = "original.mesh" }.Serialize();
        byte[] external = new ModelDisplay { MeshPath = "external.mesh" }.Serialize();
        Put(source, original);
        Put(product, original);
        var doc = db.OpenDocument(root, key);
        using var scope = db.OpenScope();
        using var input = JsonDocument.Parse("\"draft.mesh\"");
        Check(doc.SetField("MeshPath", input.RootElement), "draft");
        var handle = scope.Acquire<ModelDisplay>(key);
        long revision = db.ContentRevision(key);
        var draft = doc.Snapshot();
        Check(!db.Registry.ReleaseResource(key), "released a live preview");
        db.SaveAll();
        Check(scope.TryResolve(handle, out var live) && live.MeshPath == "draft.mesh" &&
            original.SequenceEqual(File.ReadAllBytes(source)) && original.SequenceEqual(File.ReadAllBytes(product)),
            "lost protected draft");
        void Preserved(string expected, byte[] expectedProduct)
        {
            db.SaveAll();
            Check(doc.Dirty && doc.UndoCount == 1 && doc.RedoCount == 0 && doc.Snapshot().SequenceEqual(draft) &&
                db.ContentRevision(key) == revision && scope.TryResolve(handle, out var registered) &&
                registered.MeshPath == expected && external.SequenceEqual(File.ReadAllBytes(source)) &&
                expectedProduct.SequenceEqual(File.ReadAllBytes(product)), "conflict lost state " + expected);
        }
        Put(source, external);
        Put(product, external);
        try { doc.Save(); throw new Exception("saved over external"); }
        catch (IOException ex) when (ex.Message.Contains("外部")) { }
        Preserved("draft.mesh", external);
        live.MeshPath = "other.mesh";
        try { doc.Close(true); throw new Exception("overwrote other writer"); }
        catch (InvalidOperationException ex) when (ex.Message.Contains("其他使用者")) { }
        Preserved("other.mesh", external);
        live.MeshPath = "draft.mesh";
        Put(product, original);
        try { doc.Close(true); throw new Exception("adopted split pair"); }
        catch (IOException ex) when (ex.Message.Contains("源和产物不一致")) { }
        Preserved("draft.mesh", original);
        Put(product, external);
        doc.Close(true);
        Check(scope.TryResolve(handle, out var adopted) && adopted.MeshPath == "external.mesh" &&
            db.ContentRevision(key) > revision, "old handle failed to adopt before reopen");
        db.SaveAll();
        Check(external.SequenceEqual(File.ReadAllBytes(product)) && external.SequenceEqual(File.ReadAllBytes(source)),
            "bulk overwrote external");
        var reopened = db.OpenDocument(root, key);
        Check(!reopened.Dirty && reopened.Snapshot().SequenceEqual(external) &&
            reopened.UndoCount == 0 && reopened.RedoCount == 0, "reopen external");
        using var next = JsonDocument.Parse("\"next.mesh\"");
        Check(reopened.SetField("MeshPath", next.RootElement) &&
            scope.TryResolve(handle, out var edited) && edited.MeshPath == "next.mesh" &&
            external.SequenceEqual(File.ReadAllBytes(product)) && external.SequenceEqual(File.ReadAllBytes(source)) &&
            reopened.Undo() && scope.TryResolve(handle, out var undo) && undo.MeshPath == "external.mesh",
            "edit after external");
        reopened.Close();
        Check(db.Registry.ReleaseResource(key), "release after adoption");
        EngineLog.Write("[asset-edit] release blocked, other writer and split pair preserved, old handle adopted external before reopen, edit and undo");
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
