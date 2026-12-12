using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using System.Xml.Linq;
using Scripting.Managed;
using Scripting.Managed.Editor;
using Scene = Scripting.Managed.Scene.Scene;
using SceneRuntime = Scripting.Managed.Scene.SceneRuntime;

internal static class ModuleProjectTests
{
    private const string ProjectRelativePath = "Scripting/Game/Cascaded.Game.csproj";
    private const string ReadingsVariable = "CASCADED_GAME_MODULE_READINGS";
    private const string FactoryFailureVariable = "CASCADED_GAME_MODULE_FACTORY_FAILURE";
    private const string DisposeFailureVariable = "CASCADED_GAME_MODULE_THROW_DISPOSE";
    private const string AssemblyVariable = "CASCADED_GAME_ASSEMBLY";
    private static readonly string[] Packages = ["Fixture.Counter", "Fixture.Sampler"];

    internal static void Run()
    {
        var temp = Directory.CreateDirectory(Path.Combine(CascadedTemp.Root, "game-modules-" + Guid.NewGuid().ToString("N")));
        string project = temp.CreateSubdirectory("Project").FullName;
        string output = Path.Combine(temp.FullName, "Boot");
        string readings = Path.Combine(temp.FullName, "modules.log");
        var play = new EditorScenePlay();
        var originalEnvironment = new Dictionary<string, string>();
        void SetEnvironment(string key, string value)
        {
            originalEnvironment.Add(key, Environment.GetEnvironmentVariable(key));
            Environment.SetEnvironmentVariable(key, value);
        }

        try
        {
            SetEnvironment("CASCADED_EDITOR", "1");
            SetEnvironment(ReadingsVariable, readings);
            SetEnvironment(FactoryFailureVariable, null);
            SetEnvironment(DisposeFailureVariable, null);
            SetEnvironment(AssemblyVariable, null);
            SetEnvironment(GameAssembly.ReadingsVariable, null);
            CopyProject(project);
            string versionA = Build(project, output);
            foreach (string package in Packages)
                Check.True(File.Exists(Path.Combine(output, package + ".dll")), $"Fixture build did not produce {package}.");
            ExerciseVersions(play, project, versionA, readings);
            RemovePackages(project, output, readings);
        }
        finally
        {
            play.Finish();
            GameAssembly.Shutdown();
            foreach (var entry in originalEnvironment)
                Environment.SetEnvironmentVariable(entry.Key, entry.Value);
            temp.Delete(recursive: true);
        }
    }

    private static void ExerciseVersions(EditorScenePlay play, string project, string versionA, string readings)
    {
        var content = Path.Combine(project, "CAResources");
        var scene = Scene.Create("Module test");
        using var compiler = new GameScriptCompiler(content);
        string candidatePath = null;
        int attempts = 0;
        void ValidateCandidate(string path)
        {
            attempts++;
            Validate(path);
            candidatePath = path;
        }
        bool WaitForActivation(string status)
        {
            compiler.Tick(SceneRuntime.Active != null, GameAssembly.WorkGroup?.Idle != false, ValidateCandidate);
            return compiler.Status.Contains(status, StringComparison.Ordinal);
        }

        LoadAndStart(versionA);
        var retiredContext = CaptureProjectContext();
        var retiredPlan = GameAssembly.Modules;
        GameAssembly.Update(new GameSession().BeginUpdate(0.016));
        Check.True(!File.Exists(readings), "Editor idle created a module or ran a module update.");

        var first = StartPlay(play, scene);
        Update(first);
        WriteVersion(content, "Invalid", missingCounter: true);
        compiler.Rescan();
        WaitUntil(() => WaitForActivation("停止试玩后生效"), compiler);
        Check.True(attempts == 0, "The compiler tried to activate a candidate during play.");
        Update(first);
        StopPlay(play);

        WaitUntil(() => WaitForActivation("加载失败"), compiler);
        Check.True(attempts == 1 && candidatePath == null &&
            compiler.Status.Contains("Fixture.Counter.ICounter", StringComparison.Ordinal) &&
            compiler.Status.Contains("Fixture.Sampler.ISampler", StringComparison.Ordinal), compiler.Status);
        Check.Lines(File.ReadAllLines(readings),
            "create A counter=1", "create A sampler=1 counter=1",
            "event A sampler=1 count=1", "update A counter=1 sampler=1 count=1 events=1 shared=True unused=False",
            "event A sampler=1 count=2", "update A counter=1 sampler=1 count=2 events=2 shared=True unused=False",
            "dispose A sampler=1", "dispose A counter=1");

        File.Delete(readings);
        foreach (string mode in new[] { "throw", "null" })
        {
            Environment.SetEnvironmentVariable(FactoryFailureVariable, mode);
            play.Request(scene, "Modules.scene");
            Check.True(play.Advance(null, null, offscreen: true) == null &&
                !play.Busy && SceneRuntime.Active == null && play.Error?.Contains("Fixture.Sampler.ISampler") == true,
                $"Play did not roll back the failed {mode} factory.");
            play.RequestStop();
            play.Advance(null, null, offscreen: true);
        }
        Environment.SetEnvironmentVariable(FactoryFailureVariable, null);
        Check.Lines(File.ReadAllLines(readings),
            "create A counter=2", "failure A sampler=throw", "dispose A counter=2",
            "create A counter=3", "failure A sampler=null", "dispose A counter=3");

        File.Delete(readings);
        var second = StartPlay(play, scene);
        Update(second);
        WriteVersion(content, "B", missingCounter: false);
        compiler.Rescan();
        WaitUntil(() => WaitForActivation("停止试玩后生效"), compiler);
        Check.True(attempts == 1, "The valid candidate activated during play.");
        Environment.SetEnvironmentVariable(DisposeFailureVariable, "1");
        StopPlay(play);
        Environment.SetEnvironmentVariable(DisposeFailureVariable, null);
        Check.Lines(File.ReadAllLines(readings),
            "create A counter=4", "create A sampler=2 counter=4",
            "event A sampler=2 count=1", "update A counter=4 sampler=2 count=1 events=1 shared=True unused=False",
            "dispose A sampler=2", "dispose A counter=4");

        WaitUntil(() => WaitForActivation("已生效"), compiler);
        Check.True(attempts == 2 && candidatePath != null, "The valid candidate did not validate.");
        GameAssembly.Shutdown();
        CheckUnloaded(retiredContext);
        GC.KeepAlive(first);
        GC.KeepAlive(second);
        GC.KeepAlive(retiredPlan);

        File.Delete(readings);
        LoadAndStart(candidatePath);
        Update(StartPlay(play, scene));
        StopPlay(play);
        GameAssembly.Shutdown();
        Check.Lines(File.ReadAllLines(readings),
            "create B counter=1", "create B sampler=1 counter=1",
            "event B sampler=1 count=1", "update B counter=1 sampler=1 count=1 events=1 shared=True unused=False",
            "dispose B sampler=1", "dispose B counter=1");
        Console.WriteLine("PASS: cross-package instances, empty idle, failed-session retry, compiler deferral and retired load context");
    }

    private static void RemovePackages(string project, string output, string readings)
    {
        File.WriteAllText(Path.Combine(project, "CAResources", "Game.cs"), """
            using System;
            using System.IO;
            using Scripting.Managed;
            public sealed class BareGame : IGameScript
            {
                public void OnEngineReady() => Record("ready");
                public void OnStart() => Record("start");
                public void OnUpdate(GameUpdateContext update) => Record("update");
                private static void Record(string hook) =>
                    File.AppendAllLines(Environment.GetEnvironmentVariable("CASCADED_GAME_MODULE_READINGS"), new[] { hook });
            }
            """);
        string dormantOutput = Path.Combine(Path.GetDirectoryName(output), "WithUnselectedPackages");
        string dormant = Build(project, dormantOutput);
        foreach (string package in Packages)
            Check.True(File.Exists(Path.Combine(dormantOutput, package + ".dll")), $"Dormant fixture is missing {package}.");
        RunBare(dormant, readings);

        string projectFile = Path.Combine(project, ProjectRelativePath);
        var source = XDocument.Load(projectFile);
        foreach (var reference in source.Descendants("ProjectReference").ToArray()) reference.Remove();
        source.Save(projectFile);
        Directory.Delete(output, recursive: true);
        string bare = Build(project, output);
        foreach (string package in Packages)
            Check.True(!File.Exists(Path.Combine(output, package + ".dll")), $"Removed package {package} survived a clean build.");
        RunBare(bare, readings);
        Console.WriteLine("PASS: no-registration project loads no packages and starts after clean removal of both references");
    }

    private static void RunBare(string path, string readings)
    {
        File.Delete(readings);
        LoadAndStart(path);
        var session = new GameSession();
        session.StartModules(GameAssembly.Modules);
        Update(session);
        var loaded = ProjectLoadContext().Assemblies.Select(assembly => assembly.GetName().Name);
        Check.True(!loaded.Intersect(Packages).Any(), "The no-registration project loaded a package.");
        session.Lifetime.Finish();
        GameAssembly.Shutdown();
        Check.Lines(File.ReadAllLines(readings), "ready", "start", "update");
    }

    private static GameSession StartPlay(EditorScenePlay play, Scene scene)
    {
        play.Request(scene, "Modules.scene");
        var session = play.Advance(null, null, offscreen: true);
        Check.True(session != null, $"Play did not start. {play.Error}");
        return session;
    }

    private static void StopPlay(EditorScenePlay play)
    {
        play.RequestStop();
        play.RequestStop();
        Check.True(play.Advance(null, null, offscreen: true) == null &&
            !play.Busy && play.Error == null, $"Play did not end. {play.Error}");
    }

    private static void Update(GameSession session) =>
        GameAssembly.Update(session.BeginUpdate(0.016) with { Play = session.Lifetime });

    private static void LoadAndStart(string path)
    {
        Environment.SetEnvironmentVariable(AssemblyVariable, path);
        Check.True(GameAssembly.Load(out string error), error);
        GameAssembly.NotifyEngineReady();
        GameAssembly.NotifyStart();
    }

    private static void Validate(string path)
    {
        // The native host supplies the resource transaction used by GameAssembly.Reload.
        // Here the real compiler and script version exercise the managed stage of activation.
        var version = new GameScriptVersion(path, collectible: true);
        try { version.Instantiate(version.Discover(path)); }
        finally { version.Retire(); }
    }

    private static AssemblyLoadContext ProjectLoadContext() =>
        AssemblyLoadContext.All.Single(context =>
            context.Assemblies.Any(assembly => assembly.GetName().Name == "GameScripts"));

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference CaptureProjectContext() => new(ProjectLoadContext());

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckUnloaded(WeakReference reference)
    {
        for (int i = 0; reference.IsAlive && i < 12; i++)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
            GC.Collect();
        }
        Check.True(!reference.IsAlive, "The retired script version is still rooted.");
    }

    private static void WaitUntil(Func<bool> predicate, GameScriptCompiler compiler)
    {
        var timeout = Stopwatch.StartNew();
        while (!predicate())
        {
            if (timeout.Elapsed > TimeSpan.FromSeconds(90)) throw new TimeoutException(compiler.Status);
            Thread.Sleep(20);
        }
    }

    private static void WriteVersion(string content, string name, bool missingCounter) =>
        File.WriteAllText(Path.Combine(content, "FixtureVersion.cs"), $$"""
            internal static class FixtureVersion
            {
                internal const string Name = "{{name}}";
                internal static readonly bool MissingCounter = {{(missingCounter ? "true" : "false")}};
            }
            """);

    private static void CopyProject(string project)
    {
        string fixture = Path.Combine(AppContext.BaseDirectory, "Fixture");
        foreach (string source in Directory.EnumerateFiles(fixture, "*", SearchOption.AllDirectories))
        {
            string destination = Path.Combine(project, Path.GetRelativePath(fixture, source));
            Directory.CreateDirectory(Path.GetDirectoryName(destination));
            File.Copy(source, destination);
        }
    }

    private static string Build(string project, string output)
    {
        var start = new ProcessStartInfo("dotnet")
        {
            WorkingDirectory = project,
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            CreateNoWindow = true
        };
        foreach (string arg in new[]
        {
            "build", ProjectRelativePath, "--nologo", "-v:q", "--disable-build-servers", "-o", output,
            "--artifacts-path", Path.Combine(project, "artifacts"),
            "-p:GameHostAssembly=" + typeof(IGameScript).Assembly.Location, "-p:NuGetAudit=false"
        })
            start.ArgumentList.Add(arg);

        using var process = Process.Start(start);
        var stdout = process.StandardOutput.ReadToEndAsync();
        var stderr = process.StandardError.ReadToEndAsync();
        if (!process.WaitForExit(90_000))
        {
            process.Kill(entireProcessTree: true);
            process.WaitForExit();
            throw new TimeoutException("Timed out building the managed module fixture.");
        }
        Check.True(process.ExitCode == 0, stdout.GetAwaiter().GetResult() + stderr.GetAwaiter().GetResult());
        return Path.Combine(output, GameAssembly.FileName);
    }
}
