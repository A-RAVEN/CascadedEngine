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

            // 9. ASSET-05: Per-type identity policy contracts, Stage/ActivateStage/ClearForOwner, disallowed .meta & extension-change guards.
            VerifyAssetIdentityPoliciesAndGuards(Require, root, products);
        }
        finally
        {
            if (Directory.Exists(root)) Directory.Delete(root, recursive: true);
            if (Directory.Exists(products)) Directory.Delete(products, recursive: true);
        }
        Console.WriteLine("PASS: AssetIdentityTests (Godot hybrid identity, ASSET-05 per-type policies, guards, move/rename/duplicate, dual-write refs)");
    }

    private sealed class DummyCreator : IAssetCreator
    {
        public AssetCreatorDescriptor Descriptor { get; }
        public DummyCreator(AssetCreatorDescriptor desc) => Descriptor = desc;
        public byte[] CreateContent(AssetCreationContext context) => Encoding.UTF8.GetBytes("{}");
    }

    private static void VerifyAssetIdentityPoliciesAndGuards(Action<bool, string> Require, string root, string products)
    {
        // 9a. Built-in policies match ASSET-05a / offline table 1:1
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Scenes/A.scene") == AssetIdentityStorageMode.EmbeddedHeader, "builtin .scene EmbeddedHeader");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Materials/A.mat") == AssetIdentityStorageMode.EmbeddedHeader, "builtin .mat EmbeddedHeader");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Audio/A.cue") == AssetIdentityStorageMode.EmbeddedHeader, "builtin .cue EmbeddedHeader");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Audio/A.mix") == AssetIdentityStorageMode.EmbeddedHeader, "builtin .mix EmbeddedHeader");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Textures/A.png") == AssetIdentityStorageMode.SidecarMeta, "builtin .png SidecarMeta");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Shaders/A.slang") == AssetIdentityStorageMode.SidecarMeta, "builtin .slang SidecarMeta");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Audio/A.wav") == AssetIdentityStorageMode.SidecarMeta, "builtin .wav SidecarMeta");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Game/A.cs") == AssetIdentityStorageMode.None, "builtin .cs None");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("UI/A.rml") == AssetIdentityStorageMode.None, "builtin .rml None");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("UI/A.rcss") == AssetIdentityStorageMode.None, "builtin .rcss None");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Audio/A.aud") == AssetIdentityStorageMode.None, "builtin .aud None");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Unknown/A.xyz", null, AssetTargetRoot.RuntimeAssets) == AssetIdentityStorageMode.None, "unknown in CAAssets -> None");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Unknown/A.xyz", null, AssetTargetRoot.SourceFiles) == AssetIdentityStorageMode.SidecarMeta, "unknown in CAResources -> SidecarMeta");

        // 9b. Overload resolution check (6/7/8/9 args without CS0121)
        _ = new AssetCreatorDescriptor("t.6", "M6", "C", "i", ".t6", "N6");
        _ = new AssetCreatorDescriptor("t.7", "M7", "C", "i", ".t7", "N7", false);
        _ = new AssetCreatorDescriptor("t.8", "M8", "C", "i", ".t8", "N8", TargetRoot: AssetTargetRoot.SourceFiles);
        _ = new AssetCreatorDescriptor("t.9", "M9", "C", "i", ".t9", "N9", false, AssetTargetRoot.RuntimeAssets, AssetIdentityStorageMode.EmbeddedHeader);

        // 9c. Reject illegal combinations and built-in conflicts
        bool threwCombo1 = false;
        try { AssetTypeCapabilities.RegisterIdentityPolicy(new AssetIdentityPolicy(".bad1", AssetIdentityStorageMode.SidecarMeta, AssetTargetRoot.RuntimeAssets)); }
        catch (ArgumentException) { threwCombo1 = true; }
        Require(threwCombo1, "SidecarMeta + RuntimeAssets must throw");

        bool threwCombo2 = false;
        try { AssetTypeCapabilities.RegisterIdentityPolicy(new AssetIdentityPolicy(".bad2", AssetIdentityStorageMode.EmbeddedHeader, AssetTargetRoot.SourceFiles)); }
        catch (ArgumentException) { threwCombo2 = true; }
        Require(threwCombo2, "EmbeddedHeader + SourceFiles must throw");

        bool threwOverride = false;
        try { AssetTypeCapabilities.RegisterIdentityPolicy(new AssetIdentityPolicy(".scene", AssetIdentityStorageMode.SidecarMeta, AssetTargetRoot.SourceFiles)); }
        catch (ArgumentException) { threwOverride = true; }
        Require(threwOverride, "Overriding built-in .scene must throw");

        bool threwMeta = false;
        try { AssetTypeCapabilities.RegisterIdentityPolicy(new AssetIdentityPolicy(".meta", AssetIdentityStorageMode.None, AssetTargetRoot.SourceFiles)); }
        catch (ArgumentException) { threwMeta = true; }
        Require(threwMeta, "Registering .meta policy must throw");

        // 9d. Stage / ActivateStage / ClearForOwner hot-reload lifecycle + shared-extension creators
        using (AssetTypeCapabilities.Stage(101))
        {
            AssetTypeCapabilities.RegisterIdentityPolicyForOwner(
                new AssetIdentityPolicy(".dlg", AssetIdentityStorageMode.EmbeddedHeader, AssetTargetRoot.RuntimeAssets), 101);
            AssetTypeCapabilities.RegisterForOwner(new DummyCreator(
                new AssetCreatorDescriptor("custom.dlg1", "Dialog 1", "Story", "code", ".dlg", "Dlg1", false, AssetTargetRoot.RuntimeAssets, AssetIdentityStorageMode.EmbeddedHeader)), 101);
            AssetTypeCapabilities.RegisterForOwner(new DummyCreator(
                new AssetCreatorDescriptor("custom.dlg2", "Dialog 2", "Story", "code", ".dlg", "Dlg2", false, AssetTargetRoot.RuntimeAssets, AssetIdentityStorageMode.EmbeddedHeader)), 101);
            AssetTypeCapabilities.ActivateStage(101, 0);
        }
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Story/Intro.dlg") == AssetIdentityStorageMode.EmbeddedHeader, "staged custom .dlg active");
        Require(AssetTypeCapabilities.Unregister("custom.dlg1"), "unregister first shared-ext creator");
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Story/Intro.dlg") == AssetIdentityStorageMode.EmbeddedHeader, "shared-ext policy survives unregister of 1 of 2 creators");

        // Reload to owner 102 re-declaring same .dlg (must NOT conflict with retiring owner 101!)
        using (AssetTypeCapabilities.Stage(102))
        {
            AssetTypeCapabilities.RegisterIdentityPolicyForOwner(
                new AssetIdentityPolicy(".dlg", AssetIdentityStorageMode.EmbeddedHeader, AssetTargetRoot.RuntimeAssets), 102);
            AssetTypeCapabilities.ActivateStage(102, 101);
        }
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Story/Intro.dlg") == AssetIdentityStorageMode.EmbeddedHeader, "reloaded owner 102 .dlg active");
        AssetTypeCapabilities.ClearForOwner(102);
        Require(AssetTypeCapabilities.ResolveIdentityStorage("Story/Intro.dlg", null, AssetTargetRoot.RuntimeAssets) == AssetIdentityStorageMode.None, "cleared owner 102 reverts .dlg to fallback");

        // 9e. Disallowed .meta beside non-SidecarMeta files (.cs, .rml, .scene) flagged in MalformedMetas & NOT indexed
        var splitProj = Directory.CreateDirectory(Path.Combine(root, "SplitPolicyCheck"));
        var splitSrc = Directory.CreateDirectory(Path.Combine(splitProj.FullName, "CAResources")).FullName;
        var splitAssets = Directory.CreateDirectory(Path.Combine(splitProj.FullName, "CAAssets")).FullName;
        File.WriteAllText(Path.Combine(splitSrc, "Logic.cs"), "class Logic {}");
        AssetMeta.WriteSidecarMeta(Path.Combine(splitSrc, "Logic.cs"), AssetMeta.NewGuid());
        File.WriteAllText(Path.Combine(splitAssets, "Hud.rml"), "<rml/>");
        AssetMeta.WriteSidecarMeta(Path.Combine(splitAssets, "Hud.rml"), AssetMeta.NewGuid());

        var srcIdx = AssetIdentityIndex.Build(splitSrc);
        Require(!srcIdx.TryGetGuid("Logic.cs", out _), "disallowed Logic.cs.meta must not be indexed");
        Require(srcIdx.MalformedMetas.Any(m => m.MetaPath == "Logic.cs.meta"), "disallowed Logic.cs.meta reported in MalformedMetas");
        var assetIdx = AssetIdentityIndex.Build(splitAssets);
        Require(!assetIdx.TryGetGuid("Hud.rml", out _), "disallowed Hud.rml.meta must not be indexed");
        Require(assetIdx.MalformedMetas.Any(m => m.MetaPath == "Hud.rml.meta"), "disallowed Hud.rml.meta reported in MalformedMetas");

        // 9f. Extension-change guards in RenameEntry & DuplicateEntry
        string pngPath = Path.Combine(splitSrc, "Sky.jpeg");
        File.WriteAllBytes(pngPath, new byte[] { 0xFF, 0xD8, 0xFF });
        string skyGuid = AssetIdentityIndex.EnsureIdentity(splitSrc, "Sky.jpeg");
        // Same-policy extension change (.jpeg -> .jpg) MUST succeed & preserve GUID
        string renamedJpg = AssetDatabase.RenameEntry(splitSrc, "Sky.jpeg", "Sky.jpg", products);
        Require(renamedJpg == "Sky.jpg" && File.Exists(Path.Combine(splitSrc, "Sky.jpg.meta")), "same-policy .jpeg -> .jpg allowed with .meta sync");
        Require(AssetMeta.TryReadSidecarGuid(Path.Combine(splitSrc, "Sky.jpg.meta"), out string afterJpgGuid, out _) && afterJpgGuid == skyGuid, "GUID preserved on .jpeg -> .jpg");

        // Cross-policy extension change (.jpg -> .cs) MUST be rejected and preserve original file & .meta
        bool threwPngToCs = false;
        try { AssetDatabase.RenameEntry(splitSrc, "Sky.jpg", "Sky.cs", products); }
        catch (ArgumentException) { threwPngToCs = true; }
        Require(threwPngToCs && File.Exists(Path.Combine(splitSrc, "Sky.jpg")) && File.Exists(Path.Combine(splitSrc, "Sky.jpg.meta")) && !File.Exists(Path.Combine(splitSrc, "Sky.cs")),
            "cross-policy .jpg -> .cs rename must throw and keep original intact");

        bool threwDupToCs = false;
        try { AssetDatabase.DuplicateEntry(splitSrc, "Sky.jpg", "SkyDup.cs", products); }
        catch (ArgumentException) { threwDupToCs = true; }
        Require(threwDupToCs && !File.Exists(Path.Combine(splitSrc, "SkyDup.cs")), "cross-policy .jpg -> .cs duplicate must throw");

        // No-extension file -> .cs / .scene MUST be rejected
        File.WriteAllText(Path.Combine(splitSrc, "README"), "hello");
        bool threwNoExt = false;
        try { AssetDatabase.RenameEntry(splitSrc, "README", "README.cs", products); }
        catch (ArgumentException) { threwNoExt = true; }
        Require(threwNoExt && File.Exists(Path.Combine(splitSrc, "README")), "no-ext -> .cs rename must throw");

        // EmbeddedHeader (.scene) changing extension even to another EmbeddedHeader (.mat) MUST be rejected
        string scFile = Path.Combine(splitAssets, "Demo.scene");
        File.WriteAllText(scFile, "{\"formatVersion\":5,\"assetGuid\":\"" + AssetMeta.NewGuid() + "\",\"scene\":{\"name\":\"Demo\",\"entities\":[]}}");
        bool threwSceneToMat = false;
        try { AssetDatabase.RenameEntry(splitAssets, "Demo.scene", "Demo.mat", products); }
        catch (ArgumentException) { threwSceneToMat = true; }
        Require(threwSceneToMat && File.Exists(scFile) && !File.Exists(Path.Combine(splitAssets, "Demo.mat")),
            "EmbeddedHeader .scene -> .mat extension change must throw");

        // EnsureIdentity MUST throw on None-policy types (.cs and .rml)
        bool threwEnsureCs = false;
        try { AssetIdentityIndex.EnsureIdentity(splitSrc, "Logic.cs"); }
        catch (InvalidOperationException) { threwEnsureCs = true; }
        Require(threwEnsureCs, "EnsureIdentity must throw on None-policy .cs");

        bool threwEnsureRml = false;
        try { AssetIdentityIndex.EnsureIdentity(splitAssets, "Hud.rml"); }
        catch (InvalidOperationException) { threwEnsureRml = true; }
        Require(threwEnsureRml, "EnsureIdentity must throw on None-policy .rml");

        // CAAssets rootHint enforcement in RenameEntry & DuplicateEntry (M1):
        // Unregistered non-JSON file in CAAssets resolves as None -> renaming to .rml (None + RuntimeAssets) MUST succeed,
        // while renaming or duplicating to .png (SidecarMeta + SourceFiles) MUST be rejected!
        Directory.CreateDirectory(Path.Combine(splitAssets, "Data"));
        string customAsset = Path.Combine(splitAssets, "Data", "Config.custom");
        File.WriteAllText(customAsset, "plain text config");
        bool threwCustomToPng = false;
        try { AssetDatabase.RenameEntry(splitAssets, "Data/Config.custom", "Config.png", products); }
        catch (ArgumentException) { threwCustomToPng = true; }
        Require(threwCustomToPng && File.Exists(customAsset) && !File.Exists(Path.Combine(splitAssets, "Data", "Config.png")),
            "CAAssets unregistered file -> SourceFiles .png rename must throw");

        bool threwDupCustomToPng = false;
        try { AssetDatabase.DuplicateEntry(splitAssets, "Data/Config.custom", "ConfigCopy.png", products); }
        catch (ArgumentException) { threwDupCustomToPng = true; }
        Require(threwDupCustomToPng && !File.Exists(Path.Combine(splitAssets, "Data", "ConfigCopy.png")),
            "CAAssets unregistered file -> SourceFiles .png duplicate must throw");

        string renamedRml = AssetDatabase.RenameEntry(splitAssets, "Data/Config.custom", "Config.rml", products);
        Require(renamedRml == "Data/Config.rml" && File.Exists(Path.Combine(splitAssets, "Data", "Config.rml")),
            "CAAssets unregistered file (None) -> .rml (None + RuntimeAssets) rename must succeed");
    }
}
