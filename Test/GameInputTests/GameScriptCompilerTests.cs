using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.Loader;
using System.Security.Cryptography;
using System.Threading;
using Scripting.Managed;
using Scripting.Managed.Editor;

internal static class GameScriptCompilerTests
{
    private static void VerifyCandidateContent()
    {
        var root = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "candidate-test-" + Guid.NewGuid().ToString("N")));
        try
        {
            string content = root.CreateSubdirectory("CAResources").FullName;
            string game = root.CreateSubdirectory("Scripting/Game").FullName;
            File.WriteAllText(Path.Combine(game, "Cascaded.Game.csproj"), """
                <Project Sdk="Microsoft.NET.Sdk">
                  <PropertyGroup><TargetFramework>net8.0</TargetFramework><AssemblyName>GameScripts</AssemblyName></PropertyGroup>
                  <ItemGroup><Compile Include="../../CAResources/**/*.cs" /></ItemGroup>
                </Project>
                """);
            var source = Path.Combine(content, "Renderer.cs");
            var timestamp = DateTime.UtcNow.AddMinutes(-10);
            void Save(string value)
            {
                File.WriteAllText(source, value == "error" ? "#error GalleryCompileFailure" :
                    $"public static class Renderer {{ public const string Color = \"{value}\"; }}");
                // A superseded build can finish writing its cache after an edit was saved.
                File.SetLastWriteTimeUtc(source, timestamp);
            }

            Save("blue");
            using var compiler = new GameScriptCompiler(content);
            string color = null;
            int count = 0;
            void Activate(string path)
            {
                byte[] bytes = File.ReadAllBytes(path);
                var context = new AssemblyLoadContext(null, isCollectible: true);
                try
                {
                    using var stream = new MemoryStream(bytes);
                    var renderer = context.LoadFromStream(stream).GetType("Renderer", throwOnError: true);
                    color = (string)renderer.GetField("Color").GetRawConstantValue();
                    ++count;
                    Console.WriteLine($"activation={count} color={color} sha256={Convert.ToHexString(SHA256.HashData(bytes))}");
                }
                finally { context.Unload(); }
            }
            void Until(Func<bool> done, bool playing = false)
            {
                var clock = Stopwatch.StartNew();
                do
                {
                    compiler.Tick(playing, true, Activate);
                    if (done()) return;
                    Thread.Sleep(20);
                } while (clock.Elapsed < TimeSpan.FromSeconds(60));
                throw new TimeoutException(compiler.Status);
            }
            void Expect(int expected, string value)
            {
                if (count != expected || color != value)
                    throw new InvalidOperationException($"Expected activation {expected} with {value}, got {count} with {color}");
            }

            Until(() => count > 0);
            Expect(1, "blue");
            Save("ruby");
            compiler.Rescan();
            Until(() => compiler.Status.Contains("停止试玩后生效"), playing: true);
            Expect(1, "blue");
            if (!compiler.Tick(false, false, Activate)) throw new Exception("Candidate did not wait for callbacks");
            Expect(1, "blue");
            Until(() => count > 1);
            Expect(2, "ruby");
            Save("error");
            compiler.Rescan();
            Until(() => compiler.Status.Contains("GalleryCompileFailure") || count > 2);
            Expect(2, "ruby");
            Save("cyan");
            compiler.Rescan();
            Until(() => count > 2);
            Expect(3, "cyan");
            Console.WriteLine("PASS: stale intermediate, play and callback barriers, diagnostics and recovery");
        }
        finally { root.Delete(true); }
    }

    internal static void Run()
    {
        VerifyCandidateContent();
        var root = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "compiler-test-" + Guid.NewGuid().ToString("N")));
        string content = root.CreateSubdirectory("CAResources").FullName;
        string game = root.CreateSubdirectory("Scripting/Game").FullName;
        string pause = Path.Combine(game, "pause.build");
        string child = Path.Combine(game, "child.pid");
        File.WriteAllText(Path.Combine(game, "Cascaded.Game.csproj"), """
            <Project Sdk="Microsoft.NET.Sdk">
              <PropertyGroup><TargetFramework>net8.0</TargetFramework><AssemblyName>GameScripts</AssemblyName></PropertyGroup>
              <ItemGroup><Compile Include="../../CAResources/**/*.cs" /></ItemGroup>
              <Target Name="PauseCompilerFixture" BeforeTargets="CoreCompile" Condition="Exists('pause.build')">
                <Exec Command="powershell -NoProfile -Command &quot;Set-Content child.pid $PID; while (Test-Path pause.build) { Start-Sleep -Milliseconds 100 }&quot;" />
              </Target>
            </Project>
            """);
        File.WriteAllText(pause, "");
        var result = "";
        int activations = 0;
        string processPath = Environment.GetEnvironmentVariable("PATH");
        try
        {
            using var compiler = new GameScriptCompiler(content);
            void Wait(Func<bool> predicate)
            {
                var timer = Stopwatch.StartNew();
                do
                {
                    compiler.Tick(false, true, path => { activations++; result = path; });
                    if (predicate()) return;
                    Thread.Sleep(20);
                } while (timer.Elapsed < TimeSpan.FromSeconds(90));
                throw new TimeoutException(compiler.Status);
            }
            Environment.SetEnvironmentVariable("PATH", game);
            Wait(() => compiler.Status.Contains("dotnet", StringComparison.OrdinalIgnoreCase));
            Environment.SetEnvironmentVariable("PATH", processPath);
            compiler.Rescan(); // same recovery as a dropped watcher notification
            Wait(() => File.Exists(child));
            string source = Path.Combine(content, "A.cs");
            File.WriteAllText(source, "#error stale");
            string renamed = Path.Combine(content, "Renamed.cs");
            File.Move(source, renamed);
            File.Delete(renamed);
            File.WriteAllText(Path.Combine(content, "Final.cs"), "public class Final {}");
            Thread.Sleep(350);
            File.Delete(pause);
            Wait(() => activations != 0);
            if (activations != 1 || !File.Exists(result)) throw new Exception("Stale build activated");

            // Remove a previously known input, then restore it after MSBuild
            // expanded its Compile glob. A retained dependency watch must not
            // turn that restored file into part of the failed request.
            string final = Path.Combine(content, "Final.cs");
            File.Delete(child);
            File.WriteAllText(pause, "");
            File.WriteAllText(Path.Combine(game, "Consumer.cs"), "public class Consumer : Final {}");
            File.Delete(final);
            Wait(() => File.Exists(child));
            File.WriteAllText(final, "public class Final {}");
            File.Delete(pause);
            bool superseded = false;
            Wait(() =>
            {
                if (compiler.Status.Contains("失败")) throw new InvalidOperationException(compiler.Status);
                superseded |= compiler.Status.Contains("已过期");
                return activations > 1;
            });
            if (!superseded || activations != 2 || !File.Exists(result)) throw new Exception("Lost restored script");
            Console.WriteLine("PASS: restoration during compile superseded the incomplete source set");
            File.Delete(child);
            File.WriteAllText(pause, "");
            File.AppendAllText(Path.Combine(content, "Final.cs"), "// changed");
            Wait(() => File.Exists(child) && new FileInfo(child).Length > 0);
            using var nestedProcess = Process.GetProcessById(int.Parse(File.ReadAllText(child)));
            compiler.Dispose();
            if (!nestedProcess.WaitForExit(5000)) throw new Exception("Compiler child survived shutdown");
        }
        finally
        {
            Environment.SetEnvironmentVariable("PATH", processPath);
            root.Delete(true);
        }
        Console.WriteLine("PASS: missing SDK, rescan, overlapping saves, rename/delete and compiler shutdown");
        ProjectCompilerTests.Run();
    }
}
