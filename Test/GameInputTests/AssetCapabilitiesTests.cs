using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

internal static class AssetCapabilitiesTests
{
    private sealed class CustomCreator : IAssetCreator
    {
        public AssetCreatorDescriptor Descriptor { get; }
        public CustomCreator(AssetCreatorDescriptor descriptor) => Descriptor = descriptor;
        public byte[] CreateContent(AssetCreationContext context) =>
            Encoding.UTF8.GetBytes($"custom:{context.RelativePath}:{context.LeafName}");
    }

    internal static void Run()
    {
        void Require(bool ok, string msg)
        {
            if (!ok) throw new InvalidOperationException("AssetCapabilitiesTests: " + msg);
        }

        // 1. Builtin snapshot & lookup.
        var snap = AssetTypeCapabilities.Snapshot();
        var builtinIds = snap.Where(s => s.Source == "builtin").Select(s => s.Creator.Descriptor.TypeId).ToList();
        Require(builtinIds.SequenceEqual(new[] { "builtin.folder", "builtin.csharp-script", "builtin.entity-behavior", "builtin.scene", "builtin.shader" }),
            "unexpected builtin creators: " + string.Join(",", builtinIds));

        // 2. Register / duplicate / invalid / Unregister / ClearForOwner.
        var custom = new CustomCreator(new AssetCreatorDescriptor(
            "custom.test.note", "文档/笔记", "文档", "file", ".note", "NewNote"));
        AssetTypeCapabilities.Register(custom);
        try
        {
            Require(ReferenceEquals(AssetTypeCapabilities.Find("custom.test.note", out string src), custom) && src == "custom",
                "custom creator not found");
            bool dupThrown = false;
            try { AssetTypeCapabilities.Register(custom); }
            catch (ArgumentException) { dupThrown = true; }
            Require(dupThrown, "duplicate custom typeId must throw");

            bool builtinDupThrown = false;
            try
            {
                AssetTypeCapabilities.Register(new CustomCreator(new AssetCreatorDescriptor(
                    "builtin.folder", "Fake", "基础", "folder", "", "Fake", IsDirectory: true)));
            }
            catch (ArgumentException) { builtinDupThrown = true; }
            Require(builtinDupThrown, "duplicate builtin typeId must throw");

            foreach (var bad in new[]
            {
                new AssetCreatorDescriptor("", "Menu", "Cat", "icon", ".txt", "Def"),
                new AssetCreatorDescriptor("bad.ext", "Menu", "Cat", "icon", "txt", "Def"),
                new AssetCreatorDescriptor("bad.dir", "Menu", "Cat", "icon", ".dir", "Def", IsDirectory: true),
                new AssetCreatorDescriptor("bad.menu", "", "Cat", "icon", ".txt", "Def"),
                new AssetCreatorDescriptor("bad.def", "Menu", "Cat", "icon", ".txt", ""),
            })
            {
                bool invalidThrown = false;
                try { AssetTypeCapabilities.Register(new CustomCreator(bad)); }
                catch (ArgumentException) { invalidThrown = true; }
                Require(invalidThrown, "invalid descriptor must throw: " + bad.TypeId);
            }
        }
        finally
        {
            Require(AssetTypeCapabilities.Unregister("custom.test.note"), "Unregister must return true");
            Require(!AssetTypeCapabilities.Unregister("custom.test.note"), "second Unregister must return false");
            Require(AssetTypeCapabilities.Find("custom.test.note", out _) == null, "custom creator still registered");
        }

        // 2b. Multi-generation hot-reload staging (Stage / ActivateStage / rollback / ClearForOwner).
        var v1 = new CustomCreator(new AssetCreatorDescriptor("custom.reload.item", "重载/V1", "测试", "file", ".rld", "ItemV1"));
        var v2 = new CustomCreator(new AssetCreatorDescriptor("custom.reload.item", "重载/V2", "测试", "file", ".rld", "ItemV2"));
        var v3 = new CustomCreator(new AssetCreatorDescriptor("custom.reload.item", "重载/V3", "测试", "file", ".rld", "ItemV3"));
        try
        {
            using (AssetTypeCapabilities.Stage(101))
            {
                AssetTypeCapabilities.RegisterForOwner(v1, 101);
                // Uncommitted staged entry MUST NOT leak into live Find/Snapshot before activation.
                Require(AssetTypeCapabilities.Find("custom.reload.item", out _) == null, "uncommitted v1 leaked into Find");
                AssetTypeCapabilities.ActivateStage(101, 0);
            }
            Require(ReferenceEquals(AssetTypeCapabilities.Find("custom.reload.item", out string s1), v1) && s1 == "custom", "v1 active");

            // Reload #2 with identical TypeId MUST succeed atomically while v1 remains live during staging.
            using (AssetTypeCapabilities.Stage(102))
            {
                AssetTypeCapabilities.RegisterForOwner(v2, 102);
                Require(ReferenceEquals(AssetTypeCapabilities.Find("custom.reload.item", out _), v1), "v1 must stay live during v2 staging");
                AssetTypeCapabilities.ActivateStage(102, 101);
            }
            Require(ReferenceEquals(AssetTypeCapabilities.Find("custom.reload.item", out _), v2), "v2 replaced v1");

            // Reload #3 aborted without ActivateStage MUST leave v2 intact.
            using (AssetTypeCapabilities.Stage(103))
            {
                AssetTypeCapabilities.RegisterForOwner(v3, 103);
            }
            Require(ReferenceEquals(AssetTypeCapabilities.Find("custom.reload.item", out _), v2), "aborted v3 corrupted v2");

            // ClearForOwner(102) removes v2 cleanly.
            AssetTypeCapabilities.ClearForOwner(102);
            Require(AssetTypeCapabilities.Find("custom.reload.item", out _) == null, "ClearForOwner did not remove v2");
        }
        finally
        {
            AssetTypeCapabilities.ClearForOwner(101);
            AssetTypeCapabilities.ClearForOwner(102);
            AssetTypeCapabilities.ClearForOwner(103);
        }

        // 3. C# identifier validation.
        Require(AssetTypeCapabilities.IsValidCSharpIdentifier("PlayerController"), "valid identifier");
        Require(AssetTypeCapabilities.IsValidCSharpIdentifier("_Helper2"), "underscore identifier");
        foreach (string badId in new[] { "", "1Bad", "class", "namespace", "My-Script", "My Script", "Foo.Bar" })
        {
            Require(!AssetTypeCapabilities.IsValidCSharpIdentifier(badId), "invalid C# id accepted: " + badId);
        }

        // 4. Builtin & custom creation, rename, delete, reveal, and security guards.
        var root = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "asset-cap-" + Guid.NewGuid().ToString("N"))).FullName;
        var products = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "asset-cap-prod-" + Guid.NewGuid().ToString("N"))).FullName;
        try
        {
            // Folder creation (empty directory).
            var folderCreator = AssetTypeCapabilities.Find("builtin.folder", out _);
            string dirKey = AssetDatabase.CreateWithCreator(root, "", "Scripts", folderCreator, products);
            Require(dirKey == "Scripts" && Directory.Exists(Path.Combine(root, "Scripts")), "folder created");

            // C# script creation + invalid identifier rejection.
            var csCreator = AssetTypeCapabilities.Find("builtin.csharp-script", out _);
            bool badCsThrown = false;
            try { AssetDatabase.CreateWithCreator(root, "Scripts", "123Invalid", csCreator, products); }
            catch (ArgumentException) { badCsThrown = true; }
            Require(badCsThrown, "numeric C# class name must throw");
            Require(!File.Exists(Path.Combine(root, "Scripts", "123Invalid.cs")), "rejected script must not leave file");

            string csKey = AssetDatabase.CreateWithCreator(root, "Scripts", "HeroLogic", csCreator, products);
            Require(csKey == "Scripts/HeroLogic.cs", "cs key: " + csKey);
            string csText = File.ReadAllText(Path.Combine(root, "Scripts", "HeroLogic.cs"));
            Require(csText.Contains("public sealed class HeroLogic"), "cs class name template");

            // Scene creation + SceneCodec.Load round-trip.
            var sceneCreator = AssetTypeCapabilities.Find("builtin.scene", out _);
            string sceneKey = AssetDatabase.CreateWithCreator(root, "", "Level01", sceneCreator, products);
            Require(sceneKey == "Level01.scene", "scene key");
            var decodedScene = SceneCodec.Load(Path.Combine(root, "Level01.scene"));
            Require(decodedScene.Name == "Level01", "scene codec load name");

            // Shader creation.
            var shaderCreator = AssetTypeCapabilities.Find("builtin.shader", out _);
            string shaderKey = AssetDatabase.CreateWithCreator(root, "", "ToonLit", shaderCreator, products);
            Require(shaderKey == "ToonLit.slang", "shader key");
            string slangText = File.ReadAllText(Path.Combine(root, "ToonLit.slang"));
            Require(slangText.Contains("[shader(\"vertex\")]") && slangText.Contains("[shader(\"fragment\")]"), "shader template");

            // Collision rejection.
            bool collisionThrown = false;
            try { AssetDatabase.CreateWithCreator(root, "", "ToonLit", shaderCreator, products); }
            catch (IOException) { collisionThrown = true; }
            Require(collisionThrown, "duplicate file must throw IOException");

            // Custom creator file creation.
            string customKey = AssetDatabase.CreateWithCreator(root, "Scripts", "DesignDoc", custom, products);
            Require(customKey == "Scripts/DesignDoc.note", "custom key");
            Require(File.ReadAllText(Path.Combine(root, "Scripts", "DesignDoc.note")) == "custom:Scripts/DesignDoc.note:DesignDoc",
                "custom content");

            // Reveal path resolution.
            string revealFull = AssetDatabase.ResolveRevealPath(root, "Scripts/HeroLogic.cs");
            Require(string.Equals(Path.GetFullPath(revealFull), Path.GetFullPath(Path.Combine(root, "Scripts", "HeroLogic.cs")),
                StringComparison.OrdinalIgnoreCase), "reveal full path");

            // Rename file (preserves extension when omitted) & collision rejection.
            string renamedCs = AssetDatabase.RenameEntry(root, "Scripts/HeroLogic.cs", "HeroRenamed", products);
            Require(renamedCs == "Scripts/HeroRenamed.cs", "renamed cs: " + renamedCs);
            Require(!File.Exists(Path.Combine(root, "Scripts", "HeroLogic.cs")) &&
                    File.Exists(Path.Combine(root, "Scripts", "HeroRenamed.cs")), "renamed file on disk");

            bool sameNameThrown = false;
            try { AssetDatabase.RenameEntry(root, "Scripts/HeroRenamed.cs", "HeroRenamed", products); }
            catch (ArgumentException) { sameNameThrown = true; }
            Require(sameNameThrown, "rename to same name must throw");

            // Rename folder (and verify child moves with it).
            string renamedDir = AssetDatabase.RenameEntry(root, "Scripts", "GameplayScripts", products);
            Require(renamedDir == "GameplayScripts" &&
                    File.Exists(Path.Combine(root, "GameplayScripts", "HeroRenamed.cs")), "renamed folder");

            // Traversal / reserved / backslash rejection across Create, Rename, Delete, Reveal.
            foreach (string badPath in new[] { "../escape", "GameplayScripts\\HeroRenamed.cs", "/GameplayScripts", "CON", "aux.cs" })
            {
                bool threwR = false, threwD = false, threwRev = false;
                try { AssetDatabase.RenameEntry(root, badPath, "OkName", products); } catch (ArgumentException) { threwR = true; }
                try { AssetDatabase.DeleteEntry(root, badPath, products); } catch (ArgumentException) { threwD = true; }
                try { AssetDatabase.ResolveRevealPath(root, badPath); } catch (ArgumentException) { threwRev = true; }
                Require(threwR && threwD && threwRev, "bad path not rejected: " + badPath);
            }

            // Reparse point / junction inside directory must block recursive delete & rename.
            string safeFolder = Directory.CreateDirectory(Path.Combine(root, "WithLink")).FullName;
            string externalTarget = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "ext-target-" + Guid.NewGuid().ToString("N"))).FullName;
            string sentinel = Path.Combine(externalTarget, "keep.txt");
            File.WriteAllText(sentinel, "do-not-delete");
            string innerJunction = Path.Combine(safeFolder, "inner_link");
            try
            {
                if (OperatingSystem.IsWindows())
                {
                    using var mk = Process.Start(new ProcessStartInfo("cmd.exe")
                    {
                        Arguments = $"/d /c mklink /J \"{innerJunction}\" \"{externalTarget}\"",
                        CreateNoWindow = true,
                        UseShellExecute = false,
                    });
                    Require(mk != null && mk.WaitForExit(10000) && mk.ExitCode == 0, "mklink inner junction");
                }
                else
                {
                    Directory.CreateSymbolicLink(innerJunction, externalTarget);
                }

                bool delLinkThrew = false;
                try { AssetDatabase.DeleteEntry(root, "WithLink", products); }
                catch (IOException) { delLinkThrew = true; }
                Require(delLinkThrew, "delete dir containing junction must throw IOException");
                Require(File.Exists(sentinel), "external junction target must remain untouched");

                bool renLinkThrew = false;
                try { AssetDatabase.RenameEntry(root, "WithLink", "WithLink2", products); }
                catch (IOException) { renLinkThrew = true; }
                Require(renLinkThrew, "rename dir containing junction must throw IOException");
            }
            finally
            {
                if (Directory.Exists(innerJunction)) Directory.Delete(innerJunction);
                if (Directory.Exists(externalTarget)) Directory.Delete(externalTarget, recursive: true);
            }

            // Delete file and directory cleanly.
            AssetDatabase.DeleteEntry(root, "ToonLit.slang", products);
            Require(!File.Exists(Path.Combine(root, "ToonLit.slang")), "deleted file");
            AssetDatabase.DeleteEntry(root, "GameplayScripts", products);
            Require(!Directory.Exists(Path.Combine(root, "GameplayScripts")), "deleted directory");
        }
        finally
        {
            if (Directory.Exists(root)) Directory.Delete(root, recursive: true);
            if (Directory.Exists(products)) Directory.Delete(products, recursive: true);
        }
        Console.WriteLine("PASS: AssetCapabilitiesTests (builtin/custom creators, rename, delete, reveal, junction & path guards)");
    }
}
