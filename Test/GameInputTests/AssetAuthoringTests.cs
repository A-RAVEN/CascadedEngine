using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Generated.Bindings.ResourceManagement;

internal static class AssetAuthoringTests
{
    private sealed class ManualAsset : ResourceBase
    {
        public ManualAsset() { }
        public override byte[] Serialize() => throw new NotSupportedException();
    }

    internal static void Run()
    {
        var root = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "author-" + Guid.NewGuid().ToString("N"))).FullName;
        string first = Path.Combine(root, "Gold.mat");
        string second = Path.Combine(root, "assets", "Gold.mat");
        var bytes = new byte[] { 31, 17 };
        void Require(bool ok) { if (!ok) throw new Exception("Asset transaction in " + root); }
        bool Written(string path) => File.ReadAllBytes(path).SequenceEqual(bytes);
        bool Clean() => !Directory.EnumerateFiles(root, "*.tmp", SearchOption.AllDirectories).Any();
        var before = GeneratedAssetCodec.MenuSnapshot();
        foreach (var extension in new[] { null, ".scene", ".dLl", ".a/b" })
        {
            var descriptor = new GeneratedAssetCodec<ManualAsset>("manual.asset", 1, null, null, extension, "Manual/Bad", null);
            try { GeneratedAssetCodec.Register(descriptor); throw new Exception("invalid manual entry"); }
            catch (InvalidOperationException e) when (e.Message.Contains("Extension")) { }
            var after = GeneratedAssetCodec.MenuSnapshot();
            Require(before.Generation == after.Generation && before.Items.SequenceEqual(after.Items) &&
                GeneratedAssetCodec.Find("manual.asset") == null);
        }
        Console.WriteLine("Rejected manual menus retained catalog and generation.");
        foreach (string key in new[] { "../Gold", @"dir\Gold", "C:/Gold", "aux.mat", "COM1.mat", "a./x", "a /x", "/x" })
        {
            try { AssetDatabase.AuthoringPath(root, key); throw new Exception(key); }
            catch (ArgumentException) { }
        }
        string junction = Path.Combine(root, "linked");
        string target = Directory.CreateDirectory(Path.GetDirectoryName(second)).FullName;
        if (OperatingSystem.IsWindows())
        {
            using var link = Process.Start(new ProcessStartInfo("cmd.exe") {
                Arguments = $"/d /c mklink /J \"{junction}\" \"{target}\"",
                CreateNoWindow = true, UseShellExecute = false
            });
            if (!link.WaitForExit(10000) || link.ExitCode != 0) throw new Exception("mklink");
        }
        else Directory.CreateSymbolicLink(junction, target);
        try { AssetDatabase.AuthoringPath(root, "linked/Gold.mat"); throw new Exception("junction"); }
        catch (IOException) { }
        Directory.Delete(junction);

        int publishes = 0;
        AssetDatabase.CommitNewFiles(first, first, bytes, () => { Require(Written(first)); ++publishes; });
        Require(publishes == 1 && Clean());
        File.Delete(first);
        File.WriteAllText(second, "external");
        try { AssetDatabase.CommitNewFiles(first, second, bytes, () => ++publishes); throw new Exception("overwrote"); }
        catch (IOException ex) when (ex.Message.Contains(second) && ex.Message.Contains("已完成 1 项")) {
            Console.WriteLine("Second exclusive move rejected: " + ex.Message);
        }
        Require(!File.Exists(first) && File.ReadAllText(second) == "external" && publishes == 1 && Clean());
        File.Delete(second);
        try
        {
            AssetDatabase.CommitNewFiles(first, second, bytes, () => {
                Require(Written(first) && Written(second));
                throw new InvalidOperationException("publication denied");
            });
            throw new Exception("published");
        }
        catch (InvalidOperationException e) when (e.Message == "publication denied") { }
        Require(!File.Exists(first) && !File.Exists(second) && Clean());
        AssetDatabase.CommitNewFiles(first, second, bytes, () => ++publishes);
        Require(Written(first) && Written(second) && publishes == 2 && Clean());
        Console.WriteLine("Authoring paths, junction, same root, both rollbacks and retry passed.");
    }
}
