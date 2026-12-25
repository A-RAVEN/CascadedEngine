using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.Loader;
using System.Security.Cryptography;
using System.Threading;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Editor;

internal static class ProjectCompilerTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException(message);
    }

    private static string ReadColor(string assembly)
    {
        var context = new AssemblyLoadContext(null, true);
        try
        {
            using var stream = File.OpenRead(assembly);
            var type = context.LoadFromStream(stream).GetType("Renderer", true);
            return (string)type.GetField("Color").GetRawConstantValue();
        }
        finally { context.Unload(); }
    }

    internal static void Run()
    {
        var project = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "shader-test-" + Guid.NewGuid().ToString("N")));
        try
        {
            VerifyDirectRead(project.CreateSubdirectory("direct"));
            Exercise(project);
            VerifyRollback(project.CreateSubdirectory("rollback"));
            VerifyGallery(project.CreateSubdirectory("gallery"));
        }
        finally { project.Delete(true); }
    }

    private static void VerifyRollback(DirectoryInfo project)
    {
        foreach (bool missing in new[] { false, true })
        {
            var root = project.CreateSubdirectory(missing.ToString());
            string game = root.CreateSubdirectory("Scripting/Game").FullName;
            string content = root.CreateSubdirectory("CAResources").FullName;
            string path = Path.Combine(content, "Material.g.cs");
            string candidate = Path.Combine(project.FullName, "candidate");
            File.WriteAllText(candidate, "candidate");
            if (!missing) File.WriteAllText(path, "initial");
            var output = new ProjectOutput(path, candidate, ProjectInputs.Digest(path), ProjectInputs.Digest(candidate));
            var inputs = new ProjectInputs(content, game, true);
            inputs.Capture();
            inputs.Expect(path, output.Previous);
            var rejected = new InvalidOperationException("reject installed candidate");
            DateTime? saved = null;
            try
            {
                ProjectPublication.Publish(root.FullName, [output], inputs, () => { }, () =>
                {
                    Check(File.ReadAllText(path) == "candidate", "Missing installed candidate");
                    string temp = Path.Combine(content, "user-save");
                    File.WriteAllText(temp, "latest user edit");
                    File.Move(temp, path, true);
                    saved = File.GetLastWriteTimeUtc(path);
                    throw rejected;
                });
                throw new Exception("Ignored publication rejection");
            }
            catch (InvalidOperationException ex) when (ReferenceEquals(ex, rejected)) { }
            Check(saved == File.GetLastWriteTimeUtc(path) && File.ReadAllText(path) == "latest user edit" &&
                Directory.EnumerateFileSystemEntries(content).Single() == path,
                "Rollback lost a user save or left temporary files");
            Console.WriteLine($"PASS: generated file save survived rollback missing={missing}");
        }
    }

    private static void VerifyGallery(DirectoryInfo project)
    {
        var repo = new DirectoryInfo(typeof(IGameScript).Assembly.Location).Parent;
        while (!File.Exists(Path.Combine(repo.FullName, "Tools", "build_project_shaders.py"))) repo = repo.Parent;
        string sample = Path.Combine(repo.FullName, "Samples", "RenderGallery");
        string root = project.FullName, content = Path.Combine(root, "CAResources");
        foreach (string file in Directory.EnumerateFiles(sample, "Shader*.json")
            .Concat(Directory.EnumerateFiles(Path.Combine(sample, "CAResources"), "*", SearchOption.AllDirectories))
            .Append(Path.Combine(sample, "Scripting/Game/Cascaded.Game.csproj")))
        {
            string dest = Path.Combine(root, Path.GetRelativePath(sample, file));
            Directory.CreateDirectory(Path.GetDirectoryName(dest));
            File.Copy(file, dest);
        }
        using var config = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(root, "ShaderProject.json")));
        Check(config.RootElement.GetProperty("manifests").EnumerateArray()
            .Any(m => m.GetString() == "ShaderParameters.json"), "RenderGallery missing editor manifest");
        using var compiler = new GameScriptCompiler(content, ["vulkan", "d3d12"]);
        string[] Publish(bool changed)
        {
            long previous = compiler.ActiveVersion, published = 0;
            string dll = null;
            var timer = Stopwatch.StartNew();
            while (compiler.ActiveVersion == previous)
            {
                compiler.TickProject(false, true, build => build.Publish(() =>
                {
                    published = build.Version;
                    dll = build.Assembly;
                }));
                if (timer.Elapsed.TotalSeconds > 90) throw new TimeoutException(compiler.Status);
                Thread.Sleep(20);
            }
            Check(compiler.ActiveVersion == published && File.Exists(dll), "Gallery did not publish new scripts");
            var context = new AssemblyLoadContext(null, true);
            try
            {
                using var stream = File.OpenRead(dll);
                var assembly = context.LoadFromStream(stream);
                var surface = assembly.GetType("Gallery.Shaders.Material+Surface", true);
                var tint = surface.GetField("GalleryTint");
                var args = surface.GetMethod("Create").GetParameters();
                int stride = (int)surface.GetField("Stride").GetRawConstantValue();
                Check(stride == (changed ? 48 : 32) && args.Length == (changed ? 3 : 2) &&
                    args.All(a => a.ParameterType == typeof(System.Numerics.Vector4)) &&
                    (changed ? tint?.FieldType == typeof(System.Numerics.Vector4) &&
                        System.Runtime.InteropServices.Marshal.OffsetOf(surface, tint.Name).ToInt32() == 32 : tint == null),
                    "Wrong gallery layout");
                assembly.GetType("Gallery.Shaders.Sprite+SpriteResources", true);
                Console.WriteLine($"Gallery published={published} mvid={assembly.ManifestModule.ModuleVersionId} stride={stride}");
            }
            finally { context.Unload(); }
            string generated = File.ReadAllText(Path.Combine(content, "ShaderParameters.g.cs"));
            Check(generated.Contains("@GalleryTint") == changed && generated.Contains("@SpriteResources"),
                "Gallery source and DLL disagree");
            return new[] { "Vulkan", "D3D12" }.Select(backend =>
            {
                string name = backend + "ShaderLibrary.shLib";
                string digest = ProjectInputs.Digest(Path.Combine(root, "CAAssets", name));
                var meta = File.ReadAllLines(Path.Combine(root, "CAAssets.shader-manifests", name + ".manifest"));
                Check(digest != null && meta.SequenceEqual(new[] { "shLib-v4", backend.ToLowerInvariant(), digest }),
                    "Wrong library publication for " + backend);
                byte[] bytes = File.ReadAllBytes(Path.Combine(root, "CAAssets", name));
                var expected = Directory.EnumerateFiles(content, "*.slang", SearchOption.AllDirectories)
                    .Select(p => Path.GetRelativePath(content, p).Replace('\\', '/')[..^6])
                    .OrderBy(p => p, StringComparer.Ordinal).ToArray();
                Check(Scripting.Managed.Assets.ShaderLibrarySources.TryRead(bytes, out var sources, out var error)
                    && sources.SequenceEqual(expected), backend + " source mapping mismatch " + error);
                Array.Fill(bytes, byte.MaxValue, bytes.Length - 16, 8);
                Check(!Scripting.Managed.Assets.ShaderLibrarySources.TryRead(bytes, out _, out error)
                    && error.Contains("shLib-v4"), "Invalid membership size accepted");
                Console.WriteLine($"Gallery {backend} {digest} sources={string.Join(",", sources)}");
                return digest;
            }).ToArray();
        }
        string[] initial = Publish(false);
        string shader = Path.Combine(content, "Shaders/Material.slang");
        string caller = Path.Combine(content, "MaterialExample.cs");
        string updated = File.ReadAllText(shader).Replace("float4 scaleAndOffset;", "float4 scaleAndOffset; float4 galleryTint;")
            .Replace("saturate(color)", "saturate(color * surface.data[0].galleryTint.xyz)");
        string script = File.ReadAllText(caller).Replace("Surface.Create(colorAndGloss, place)",
            "Surface.Create(colorAndGloss, place, Vector4.One)");
        Check(updated.Contains("float4 galleryTint;") && updated.Contains("surface.data[0].galleryTint.xyz") &&
            script.Contains("Surface.Create(colorAndGloss, place, Vector4.One)"), "Gallery fixture drift");
        File.WriteAllText(shader, updated);
        File.WriteAllText(caller, script);
        string[] current = Publish(true);
        Check(initial[0] != current[0] && initial[1] != current[1], "Stale gallery library");
        Console.WriteLine("PASS: RenderGallery generated Material and retained Sprite on both targets");
    }

    private static void VerifyDirectRead(DirectoryInfo project)
    {
        string content = project.CreateSubdirectory("CAResources").FullName;
        string game = project.CreateSubdirectory("Scripting/Game").FullName;
        string Name(string file) => Path.Combine(project.FullName, file);
        File.WriteAllText(Path.Combine(game, "Cascaded.Game.csproj"), """
            <Project Sdk="Microsoft.NET.Sdk">
              <PropertyGroup><TargetFramework>net8.0</TargetFramework><AssemblyName>GameScripts</AssemblyName></PropertyGroup>
              <Target Name="PauseBefore" BeforeTargets="CoreCompile" Condition="Exists('../../before')">
                <Exec Command="powershell -NoProfile -Command &quot;Set-Content ../../ready 1; while (Test-Path ../../before) { Start-Sleep -Milliseconds 50 }&quot;" />
              </Target>
              <Target Name="PauseAfter" AfterTargets="CoreCompile" Condition="Exists('../../after')">
                <Copy SourceFiles="@(IntermediateAssembly)" DestinationFiles="../../actual.dll" />
                <Exec Command="powershell -NoProfile -Command &quot;Set-Content ../../compiled 1; while (Test-Path ../../after) { Start-Sleep -Milliseconds 50 }&quot;" />
              </Target>
            </Project>
            """);
        string source = Path.Combine(game, "Renderer.cs");
        void Save(string value, string suffix) => File.WriteAllText(source,
            $"public static class Renderer {{ public const string Color = \"{value}\"; }} // {suffix}");
        Save("red", "first");
        using var compiler = new GameScriptCompiler(content);
        var colors = new System.Collections.Generic.List<string>();
        long stale = 0;
        void Wait(Func<bool> done)
        {
            var timer = Stopwatch.StartNew();
            do
            {
                compiler.Tick(false, true, path =>
                {
                    colors.Add(ReadColor(path));
                    Console.WriteLine($"activate version={compiler.StartedVersion} value={colors[^1]}");
                });
                Check(!compiler.Status.Contains("失败") && !colors.Contains("blue"), compiler.Status);
                if (compiler.Status.Contains("已过期")) stale = compiler.StartedVersion;
                if (done()) return;
                Thread.Sleep(20);
            } while (timer.Elapsed < TimeSpan.FromSeconds(90));
            throw new TimeoutException(compiler.Status);
        }
        Wait(() => compiler.ActiveVersion != 0);
        long first = compiler.ActiveVersion, builds = compiler.DotnetBuilds;
        File.WriteAllText(Name("before"), "");
        File.WriteAllText(Name("after"), "");
        Save("red", "second");
        Wait(() => File.Exists(Name("ready")));
        long interrupted = compiler.StartedVersion;
        Save("blue", "second");
        File.Delete(Name("before"));
        Wait(() => File.Exists(Name("compiled")));
        Check(ReadColor(Name("actual.dll")) == "blue" && compiler.ActiveVersion == first,
            "The paused compilation did not observe blue");
        Save("red", "second");
        File.Delete(Name("after"));
        Wait(() => compiler.ActiveVersion > first);
        Check(interrupted > first && stale == interrupted && compiler.ActiveVersion > stale &&
            compiler.DotnetBuilds >= builds + 2 && colors.SequenceEqual(new[] { "red", "red" }),
            "Activated intermediate script or missed automatic retry");
        Console.WriteLine($"PASS: direct script red/blue/red discarded blue version {stale}, builds={compiler.DotnetBuilds}");
    }

    private static void Exercise(DirectoryInfo project)
    {
        var repo = new DirectoryInfo(typeof(IGameScript).Assembly.Location).Parent;
        while (!File.Exists(Path.Combine(repo.FullName, "Tools", "build_project_shaders.py"))) repo = repo.Parent;
        string mesh = Path.Combine(repo.FullName, "Samples", "Mesh3D");
        string content = project.CreateSubdirectory("CAResources").FullName;
        string game = project.CreateSubdirectory("Scripting/Game").FullName;
        string shaders = project.CreateSubdirectory("CAResources/Shaders").FullName;
        File.Copy(Path.Combine(mesh, "Scripting/Game/Cascaded.Game.csproj"), Path.Combine(game, "Cascaded.Game.csproj"));
        foreach (string name in new[] { "SceneColor.slang", "CameraData.hslang" })
            File.Copy(Path.Combine(mesh, "CAResources/Shaders", name), Path.Combine(shaders, name));

        string shader = Path.Combine(shaders, "SceneColor.slang");
        string source = Path.Combine(content, "Renderer.cs");
        string generated = Path.Combine(content, "Game/SceneColor.g.cs");
        string library = Path.Combine(project.FullName, "CAAssets", "VulkanShaderLibrary.shLib");
        string manifest = Path.Combine(project.FullName, "CAAssets.shader-manifests", "VulkanShaderLibrary.shLib.manifest");
        void Save(string color) => File.WriteAllText(source,
            $"public static class Renderer {{ public const string Color = \"{color}\"; }}");
        string scene = Path.Combine(content, "Level.scene");
        File.WriteAllText(scene, "0");
        Save("red");
        var snapshot = new ProjectInputs(content, game, true);
        snapshot.Capture();
        var a = File.ReadAllBytes(shader);
        File.AppendAllText(shader, "// superseded");
        string b = ProjectInputs.Digest(shader);
        File.WriteAllBytes(shader, a);
        void Receipt(string sha) => snapshot.Dependencies(System.Text.Json.JsonSerializer.SerializeToElement(
            new System.Collections.Generic.Dictionary<string, string> { [shader] = sha }));
        Receipt(ProjectInputs.Digest(shader));
        bool rejected = false;
        try { Receipt(b); }
        catch (ProjectInputsChanged) { rejected = true; }
        Check(rejected && snapshot.Matches(), "Accepted intermediate Shader digest");
        Console.WriteLine("PASS: restored shader accepts A, rejects B receipt");
        using var compiler = new GameScriptCompiler(content, ["vulkan"]);
        string status = null;
        void Wait(Action<ProjectBuild> activate, Func<bool> done, bool playing = false)
        {
            var timer = Stopwatch.StartNew();
            do
            {
                compiler.TickProject(playing, true, activate);
                if (compiler.Status != status)
                {
                    status = compiler.Status;
                    Console.WriteLine($"[project] active={compiler.ActiveVersion} started={compiler.StartedVersion} " +
                        $"builds={compiler.DotnetBuilds} {status}");
                }
                if (done()) return;
                Thread.Sleep(20);
            } while (timer.Elapsed < TimeSpan.FromSeconds(90));
            throw new TimeoutException(compiler.Status);
        }
        string current = null;
        void Apply(ProjectBuild build)
        {
            string color = ReadColor(build.Assembly);
            build.Publish(() => current = color);
        }
        Wait(Apply, () => compiler.ActiveVersion != 0);
        long first = compiler.ActiveVersion, builds = compiler.DotnetBuilds;
        byte[] firstBytes = File.ReadAllBytes(library), firstMeta = File.ReadAllBytes(manifest);
        Check(current == "red" && !File.Exists(generated) && firstBytes.Length > 0 &&
            File.ReadAllText(manifest).Contains(Convert.ToHexString(SHA256.HashData(firstBytes)).ToLowerInvariant()),
            "Initial script and library mismatch");
        int saves = 0;
        string staging = Path.Combine(project.FullName, "save.tmp");
        File.WriteAllText(shader, File.ReadAllText(shader).Replace("vertex.color * object.tint.rgb;",
            "vertex.color * object.tint.rgb * 0.75;"));
        bool early = false;
        Wait(_ => early = true, () =>
        {
            if (early || compiler.Status.Contains("失败")) throw new InvalidOperationException(compiler.Status);
            if (compiler.StartedVersion > first && compiler.Status.EndsWith("· Shader vulkan"))
            {
                File.WriteAllText(staging, (++saves).ToString());
                File.Move(staging, scene, true);
                Thread.Sleep(20);
            }
            return compiler.Status.Contains($"版本 {first + 1} 已过期") &&
                compiler.Status.Contains("input changed during shader build, retry");
        });
        Check(saves > 1 && compiler.ActiveVersion == first && firstBytes.SequenceEqual(File.ReadAllBytes(library)) &&
            firstMeta.SequenceEqual(File.ReadAllBytes(manifest)), "Concurrent scene save published a stale library");
        Wait(build =>
        {
            Check(build.Assembly == null, "Scene save recompiled C#");
            build.Publish(() => { });
        }, () => compiler.ActiveVersion > first);
        Check(compiler.ActiveVersion > first + 1 && !firstBytes.SequenceEqual(File.ReadAllBytes(library)) &&
            File.ReadAllText(scene) == saves.ToString() && compiler.DotnetBuilds == builds, "Lost scene save or retry");
        Console.WriteLine($"PASS: {saves} scene saves, retried version {compiler.ActiveVersion} builds={builds}");
        long baseline = compiler.ActiveVersion;
        byte[] original = File.ReadAllBytes(library);
        byte[] meta = File.ReadAllBytes(manifest);
        Check(current == "red" && !File.Exists(generated) && original.Length > 0 &&
            File.ReadAllText(manifest).Contains(Convert.ToHexString(SHA256.HashData(original)).ToLowerInvariant()),
            "Dynamic project did not publish a matched library without generating sources");
        Console.WriteLine($"PASS: no-manifest Vulkan library {Convert.ToHexString(SHA256.HashData(original))} and script {current}");

        // Block only the second rename. Observe a real namespace change at the
        // first destination, and require both original payloads after rollback.
        using (var renamed = new ManualResetEventSlim())
        using (var watch = new FileSystemWatcher(Path.GetDirectoryName(library), Path.GetFileName(library)))
        {
            watch.NotifyFilter = NotifyFilters.FileName;
            watch.Renamed += (_, _) => renamed.Set();
            watch.Created += (_, _) => renamed.Set();
            watch.Deleted += (_, _) => renamed.Set();
            watch.EnableRaisingEvents = true;
            bool committed = false;
            File.WriteAllText(shader, File.ReadAllText(shader).Replace("float4(vertex.color, 1)", "float4(0, 1, 0, 1)"));
            void Locked(ProjectBuild build)
            {
                Check(build.Assembly == null, "Unnecessary script compilation");
                using var block = File.Open(manifest, FileMode.Open, FileAccess.Read, FileShare.Read);
                build.Publish(() => committed = true);
            }
            Wait(Locked, () => compiler.Status.Contains("加载失败") || committed);
            Check(!committed && compiler.Status.Contains(manifest) && renamed.Wait(3000) && compiler.ActiveVersion == baseline &&
                original.SequenceEqual(File.ReadAllBytes(library)) && meta.SequenceEqual(File.ReadAllBytes(manifest)),
                compiler.Status);
            Console.WriteLine($"PASS: locked sidecar after library replacement, restored both originals. {compiler.Status}");
        }

        // An edit made inside the commit callback must survive rollback and
        // trigger another real compilation, without explicitly requesting a scan.
        File.Copy(Path.Combine(mesh, "ShaderParameters.json"), Path.Combine(project.FullName, "ShaderParameters.json"));
        File.WriteAllText(Path.Combine(project.FullName, "ShaderProject.json"),
            """{"version":1,"manifests":["ShaderParameters.json"]}""");
        void SaveAndFail(ProjectBuild build)
        {
            Check(ReadColor(build.Assembly) == "red", "Unexpected assembly before simultaneous save");
            build.Publish(() =>
            {
                Check(File.Exists(generated) && !original.SequenceEqual(File.ReadAllBytes(library)),
                    "Commit callback ran before generated code and library were installed");
                Save("blue");
                throw new InvalidOperationException("RejectAfterSave");
            });
        }
        Wait(SaveAndFail, () => compiler.Status.Contains("RejectAfterSave"));
        Check(compiler.ActiveVersion == baseline && !File.Exists(generated) &&
            File.ReadAllText(source).Contains("blue") && original.SequenceEqual(File.ReadAllBytes(library)) &&
            meta.SequenceEqual(File.ReadAllBytes(manifest)), "Rollback lost an edit or left partial products");
        long beforeRetry = compiler.DotnetBuilds;
        Wait(Apply, () => compiler.ActiveVersion > baseline);
        Check(current == "blue" && compiler.DotnetBuilds > beforeRetry &&
            File.ReadAllText(generated).Contains("Cascaded shader parameters v1") &&
            !original.SequenceEqual(File.ReadAllBytes(library)), "Concurrent save did not reach the next assembly");
        Console.WriteLine($"PASS: writeback edit survived rollback, next assembly={current} builds={compiler.DotnetBuilds}");

        byte[] active = File.ReadAllBytes(library);
        long version = compiler.ActiveVersion;
        File.WriteAllText(shader, File.ReadAllText(shader).Replace("float4(0, 1, 0, 1)", "float4(0, 0, 1, 1)"));
        bool late = false;
        Wait(_ => late = true, () => compiler.Status.Contains("停止试玩后生效"), playing: true);
        compiler.Dispose();
        compiler.TickProject(false, true, _ => late = true);
        Check(!late && compiler.ActiveVersion == version && active.SequenceEqual(File.ReadAllBytes(library)),
            "Closed project published a pending shader");
        Console.WriteLine("PASS: closed project discarded prepared shader without touching active files");

        string path = Path.Combine(project.FullName, "ShaderParameters.json");
        byte[] valid = File.ReadAllBytes(path);
        foreach (bool missing in new[] { false, true })
        {
            var captured = new ProjectInputs(content, game, true);
            captured.Capture();
            var options = new System.Collections.Generic.List<string>();
            Check(captured.ShaderArguments(options, true) && captured.Paths.Contains(path), "Missing manifest capture");
            string scratch = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, Guid.NewGuid().ToString("N"))).FullName;
            try
            {
                if (missing) File.Delete(path);
                else File.WriteAllText(path, "{");
                string expected = ProjectInputs.Digest(path) ?? "";
                string report = Path.Combine(scratch, "report.json"), candidate = Path.Combine(scratch, "candidate");
                var start = new ProcessStartInfo("python") { UseShellExecute = false, RedirectStandardError = true };
                foreach (string arg in new[] { "-B", "-X", "utf8", Path.Combine(repo.FullName, "Tools", "build_project_shaders.py"),
                    project.FullName, "--candidate", candidate, "--report", report, "--backend", "vulkan" }.Concat(options))
                    start.ArgumentList.Add(arg);
                using var process = Process.Start(start);
                var error = process.StandardError.ReadToEndAsync();
                if (!process.WaitForExit(30000))
                {
                    process.Kill(entireProcessTree: true);
                    throw new TimeoutException("Manifest failure report");
                }
                string message = error.GetAwaiter().GetResult();
                Check(process.ExitCode != 0 && !File.Exists(Path.Combine(candidate, "candidate.json")) &&
                    message.Contains("ShaderParameters.json") && message.Contains(missing ? "Errno 2" : "invalid JSON"), message);
                using var document = JsonDocument.Parse(File.ReadAllBytes(report));
                var info = document.RootElement;
                var files = info.GetProperty("events").EnumerateArray().Single().GetProperty("files");
                Check(info.GetProperty("stale").GetString() == "" && files.GetProperty(path).GetString() == expected,
                    "Incorrect failed manifest report");
                File.WriteAllBytes(path, valid);
                Check(captured.Matches(), "Failed to restore manifest");
                captured.Dependencies(JsonSerializer.SerializeToElement(
                    new System.Collections.Generic.Dictionary<string, string> { [path] = ProjectInputs.Digest(path) }));
                bool stale = false;
                try { captured.Dependencies(files); }
                catch (ProjectInputsChanged errorWithPath) when (errorWithPath.Message == path) { stale = true; }
                Check(stale, "Superseded manifest diagnostic accepted");
                Console.WriteLine($"PASS: rejected obsolete manifest error missing={missing} {files.GetRawText()}");
            }
            finally { Directory.Delete(scratch, true); }
        }
    }
}
