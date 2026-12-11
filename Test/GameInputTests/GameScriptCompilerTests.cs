using System;
using System.Diagnostics;
using System.IO;
using System.Threading;
using Scripting.Managed;
using Scripting.Managed.Editor;

internal static class GameScriptCompilerTests
{
    internal static void Run()
    {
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
    }
}
