using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

internal static class AssetIdentityTests
{
    internal static void Run()
    {
        void Require(bool ok, string msg)
        {
            if (!ok) throw new InvalidOperationException("AssetIdentityTests: " + msg);
        }

        var root = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "asset-id-" + Guid.NewGuid().ToString("N"))).FullName;
        var products = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "asset-id-prod-" + Guid.NewGuid().ToString("N"))).FullName;
        try
        {
            // 1. Godot 4 hybrid storage: folder & .cs have NO .meta, .scene & [GameAsset] embed header assetGuid (NO .meta), external files use sidecar .meta.
            var folderCreator = AssetTypeCapabilities.Find("builtin.folder", out _);
            var sceneCreator = AssetTypeCapabilities.Find("builtin.scene", out _);
            var shaderCreator = AssetTypeCapabilities.Find("builtin.shader", out _);
            var csCreator = AssetTypeCapabilities.Find("builtin.csharp-script", out _);

            AssetDatabase.CreateWithCreator(root, "", "Props", folderCreator, products);
            AssetDatabase.CreateWithCreator(root, "", "Archive", folderCreator, products);
            AssetDatabase.CreateWithCreator(root, "Props", "Room", sceneCreator, products);
            AssetDatabase.CreateWithCreator(root, "Props", "Lit", shaderCreator, products);
            AssetDatabase.CreateWithCreator(root, "Props", "Helper", csCreator, products);

            // Create a structured [GameAsset]-like JSON file without GUID, then EnsureIdentity -> embeds header assetGuid, zero .meta.
            string matPath = Path.Combine(root, "Props", "Wood.mat");
            File.WriteAllText(matPath, "{\"type\":\"demo.wood\",\"version\":1,\"data\":{\"Weight\":10}}");
            string matGuid = AssetIdentityIndex.EnsureIdentity(root, "Props/Wood.mat");
            string shaderGuid = AssetIdentityIndex.EnsureIdentity(root, "Props/Lit.slang");

            Require(!File.Exists(Path.Combine(root, "Props.meta")), "folder must not have .meta");
            Require(!File.Exists(Path.Combine(root, "Props", "Room.scene.meta")), ".scene must not have .meta");
            Require(!File.Exists(Path.Combine(root, "Props", "Wood.mat.meta")), "[GameAsset] must not have .meta");
            Require(!File.Exists(Path.Combine(root, "Props", "Helper.cs.meta")), ".cs must not have .meta");
            Require(File.Exists(Path.Combine(root, "Props", "Lit.slang.meta")), "external .slang must have sidecar .meta");

            var idx1 = AssetIdentityIndex.Build(root);
            Require(idx1.TryGetGuid("Props/Room.scene", out string sceneGuid) && !string.IsNullOrEmpty(sceneGuid), "Room.scene header assetGuid indexed");
            Require(idx1.TryGetPath(matGuid, out string pMat) && pMat == "Props/Wood.mat", "Wood.mat header assetGuid indexed");
            Require(idx1.TryGetPath(shaderGuid, out string pSh) && pSh == "Props/Lit.slang", "Lit.slang sidecar .meta indexed");
            Require(idx1.DuplicateGuids.Count == 0 && idx1.OrphanMetas.Count == 0 && idx1.MalformedMetas.Count == 0, "clean index diagnostics");

            // 2. Rename & cross-folder MoveEntry preserve GUIDs & sync sidecar .meta.
            string renamedShader = AssetDatabase.RenameEntry(root, "Props/Lit.slang", "LitV2", products);
            Require(renamedShader == "Props/LitV2.slang" &&
                    !File.Exists(Path.Combine(root, "Props", "Lit.slang.meta")) &&
                    File.Exists(Path.Combine(root, "Props", "LitV2.slang.meta")), "rename synced .meta");

            string movedShader = AssetDatabase.MoveEntry(root, "Props/LitV2.slang", "Archive", products);
            Require(movedShader == "Archive/LitV2.slang" &&
                    !File.Exists(Path.Combine(root, "Props", "LitV2.slang.meta")) &&
                    File.Exists(Path.Combine(root, "Archive", "LitV2.slang.meta")), "move synced .meta");

            string movedMat = AssetDatabase.MoveEntry(root, "Props/Wood.mat", "Archive", products);
            Require(movedMat == "Archive/Wood.mat", "moved Wood.mat");

            var idx2 = AssetIdentityIndex.Build(root);
            var resMat = idx2.Resolve(matGuid, "Props/Wood.mat");
            Require(resMat.Kind == AssetReferenceResolutionKind.ResolvedByGuid && resMat.ResolvedPath == "Archive/Wood.mat",
                "Wood.mat resolved across move by GUID: " + resMat);
            var resShader = idx2.Resolve(shaderGuid, "Props/Lit.slang");
            Require(resShader.Kind == AssetReferenceResolutionKind.ResolvedByGuid && resShader.ResolvedPath == "Archive/LitV2.slang",
                "Lit.slang resolved across rename+move by GUID: " + resShader);

            // 3. SceneCodec v5 MeshRenderer ShaderGuid resolution across move/rename + v1-v4 untouched.
            var sV5 = SceneModel.Create("Tracked");
            var e = sV5.AddEntity("Box");
            e.MeshRenderer = new MeshRenderer
            {
                ShaderPath = "Props/Lit",
                ShaderGuid = shaderGuid,
                Color = SceneValues.Vec(1, 0, 0),
                Vertices = new float[] { 0, 0, 0, 1, 0, 0, 0, 1, 0 },
            };
            byte[] encodedV5 = SceneCodec.Encode(sV5);
            Require(Encoding.UTF8.GetString(encodedV5).Contains("\"formatVersion\": 5"), "v5 written when ShaderGuid present");
            var decodedV5 = SceneCodec.Decode(encodedV5, "Tracked.scene");
            Require(decodedV5.Entities[0].MeshRenderer.ShaderGuid == shaderGuid, "ShaderGuid round-tripped");
            var sceneDiags = SceneCodec.ResolveAssetReferences(decodedV5, root, idx2);
            Require(sceneDiags.Count == 0 && decodedV5.Entities[0].MeshRenderer.ShaderPath == "Archive/LitV2",
                "SceneCodec.ResolveAssetReferences updated moved shaderPath: " + decodedV5.Entities[0].MeshRenderer.ShaderPath);

            // Legacy v1 scene stays v1 when no v5 fields exist.
            var sV1 = SceneModel.Create("Legacy");
            var e1 = sV1.AddEntity("Tri");
            e1.MeshRenderer = new MeshRenderer
            {
                ShaderPath = "Shaders/Basic",
                Color = SceneValues.Vec(1, 1, 1),
                Vertices = new float[] { 0, 0, 0, 1, 0, 0, 0, 1, 0 },
            };
            Require(Encoding.UTF8.GetString(SceneCodec.Encode(sV1)).Contains("\"formatVersion\": 1"), "legacy scene stays v1");

            // 4. AssetRef<T> dual-write JSON + legacy string compatibility.
            var legacyRef = AssetRef<Texture2D>.FromJsonElement(JsonDocument.Parse("\"Textures/A.png\"").RootElement);
            Require(legacyRef.Key == "Textures/A.png" && legacyRef.Guid == null, "legacy string AssetRef");
            var dualRef = new AssetRef<Texture2D>("Textures/A.png", shaderGuid);
            using (var ms = new MemoryStream())
            {
                using (var w = new Utf8JsonWriter(ms)) dualRef.WriteJson(w);
                string json = Encoding.UTF8.GetString(ms.ToArray());
                Require(json.Contains("\"guid\"") && json.Contains("\"path\""), "dual-write JSON object: " + json);
                var reader = new Utf8JsonReader(ms.ToArray());
                reader.Read();
                var parsedDual = AssetRef<Texture2D>.FromJson(ref reader);
                Require(parsedDual.Key == "Textures/A.png" && parsedDual.Guid == shaderGuid, "dual-write round-trip");
            }

            // 5. Fallback by path when external .meta is lost, and explicit Missing when both gone.
            File.Delete(Path.Combine(root, "Archive", "LitV2.slang.meta"));
            var idxFallback = AssetIdentityIndex.Build(root);
            var fb = idxFallback.Resolve(shaderGuid, "Archive/LitV2.slang");
            Require(fb.Kind == AssetReferenceResolutionKind.ResolvedByPathFallback && fb.ResolvedPath == "Archive/LitV2.slang",
                "fallback by path when .meta lost: " + fb);
            var miss = idxFallback.Resolve(shaderGuid, "Props/Missing.slang");
            Require(miss.Kind == AssetReferenceResolutionKind.Missing && miss.Diagnostic.Contains(shaderGuid) && miss.Diagnostic.Contains("Props/Missing.slang"),
                "explicit missing diagnostic: " + miss);

            // 6. DuplicateEntry re-signs fresh GUID (no collision); manual duplicate GUID is detected as Conflict.
            string dupMat = AssetDatabase.DuplicateEntry(root, "Archive/Wood.mat", "WoodCopy", products);
            Require(dupMat == "Archive/WoodCopy.mat", "duplicated WoodCopy.mat");
            var idxDup = AssetIdentityIndex.Build(root);
            Require(idxDup.DuplicateGuids.Count == 0 && idxDup.TryGetGuid("Archive/WoodCopy.mat", out string dupMatGuid) && dupMatGuid != matGuid,
                "DuplicateEntry generated distinct GUID");

            // Simulate external user copy-paste causing duplicate GUID + orphan .meta.
            File.Copy(Path.Combine(root, "Archive", "Wood.mat"), Path.Combine(root, "Archive", "WoodConflict.mat"));
            AssetMeta.WriteSidecarMeta(Path.Combine(root, "Archive", "Ghost.png"), AssetMeta.NewGuid());
            var idxBad = AssetIdentityIndex.Build(root);
            Require(idxBad.DuplicateGuids.Count == 1 && idxBad.DuplicateGuids[0].Guid == matGuid && idxBad.DuplicateGuids[0].Paths.Count == 2,
                "duplicate GUID conflict detected");
            var conflict = idxBad.Resolve(matGuid, "Archive/Wood.mat");
            Require(conflict.Kind == AssetReferenceResolutionKind.Conflict && conflict.ConflictingPaths.Count == 2,
                "Resolve reports Conflict on duplicate GUID");
            Require(idxBad.OrphanMetas.Contains("Archive/Ghost.png.meta"), "orphan .meta detected");

            // 7. Illegal MoveEntry guards: self-nesting dir, direct .meta move, traversal.
            AssetDatabase.CreateWithCreator(root, "Props", "Sub", folderCreator, products);
            bool selfMoveThrew = false;
            try { AssetDatabase.MoveEntry(root, "Props", "Props/Sub", products); }
            catch (ArgumentException) { selfMoveThrew = true; }
            Require(selfMoveThrew, "moving directory into its own child must throw");

            bool metaMoveThrew = false;
            try { AssetDatabase.MoveEntry(root, "Archive/Ghost.png.meta", "Props", products); }
            catch (ArgumentException) { metaMoveThrew = true; }
            Require(metaMoveThrew, "moving .meta directly must throw");

            bool escMoveThrew = false;
            try { AssetDatabase.MoveEntry(root, "Archive/Wood.mat", "../escape", products); }
            catch (ArgumentException) { escMoveThrew = true; }
            Require(escMoveThrew, "moving outside contentRoot must throw");

            // 8. Regression: EnsureIdentity on legacy v1 and v4 .scene files must upgrade cleanly to loadable v5.
            var legacyV1 = SceneModel.Create("LegacyV1");
            var v1Ent = legacyV1.AddEntity("Tri");
            v1Ent.MeshRenderer = new MeshRenderer
            {
                ShaderPath = "Shaders/Basic",
                Color = SceneValues.Vec(1, 0, 0),
                Vertices = new[] { 0f, 0f, 0f, 1f, 0f, 0f, 0f, 1f, 0f }
            };
            string v1File = Path.Combine(root, "Props", "LegacyV1.scene");
            SceneCodec.Save(legacyV1, v1File);
            string v1Guid = AssetIdentityIndex.EnsureIdentity(root, "Props/LegacyV1.scene");
            var loadedV1 = SceneCodec.Load(v1File);
            Require(loadedV1.AssetGuid == v1Guid && loadedV1.Entities.Count == 1,
                "EnsureIdentity on legacy v1 .scene must upgrade to loadable v5");
            Require(!File.Exists(v1File + ".meta"), "Upgraded v1 .scene must not create sidecar .meta");
        }
        finally
        {
            if (Directory.Exists(root)) Directory.Delete(root, recursive: true);
            if (Directory.Exists(products)) Directory.Delete(products, recursive: true);
        }
        Console.WriteLine("PASS: AssetIdentityTests (Godot hybrid identity, move/rename/duplicate, dual-write refs, fallback, conflict & orphan guards)");
    }
}
