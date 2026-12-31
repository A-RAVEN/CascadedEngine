using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace Scripting.Managed.Editor;

internal sealed record ProjectBuild(long Version, string Assembly, string CandidateRoot, Action<Action> Publish);

internal sealed class GameScriptCompiler : IDisposable
{
    private sealed class Attempt(long version, long revision, string directory, ProjectInputs inputs,
        Action<ProjectBuild> commitTarget)
    {
        internal readonly long Version = version, Revision = revision;
        internal readonly string Directory = directory;
        internal readonly ProjectInputs Inputs = inputs;
        internal readonly Action<ProjectBuild> CommitTarget = commitTarget;
        internal readonly List<ProjectOutput> Outputs = new();
        internal Dictionary<string, string> Scripts;
        internal string Assembly, CandidateRoot, Error, StaleReason;
        internal bool Stale;
    }

    private readonly string content, root, game, project, work;
    private readonly string[] backends;
    private readonly Dictionary<string, FileSystemWatcher> watchers = new(StringComparer.OrdinalIgnoreCase);
    private readonly CancellationTokenSource shutdown = new();
    private long revision = 1, observed, started, active, builds, nextScan;
    private Task<Attempt> build;
    private ProjectInputs previous;
    private volatile HashSet<string> tracked = new(StringComparer.OrdinalIgnoreCase);
    private Attempt pending;
    private Dictionary<string, string> activeScripts;
    private bool hadLibrary, disposed;
    private volatile bool stagedContent;
    private volatile string status = "等待编译";
    internal long ActiveVersion => Interlocked.Read(ref active);
    internal long StartedVersion => Interlocked.Read(ref started);
    internal long DotnetBuilds => Interlocked.Read(ref builds);
    internal string Status => $"游戏脚本 · 当前版本 {(active == 0 ? "启动版本" : active.ToString())}\n{status}";

    private readonly bool sourceless;
    internal bool IsSourceless => sourceless;

    internal GameScriptCompiler(string content) : this(content, [], false) { }

    internal GameScriptCompiler(string content, string[] backends, bool skipInitialScan = false)
    {
        this.content = Path.TrimEndingDirectorySeparator(Path.GetFullPath(content));
        this.backends = backends;
        root = Path.GetDirectoryName(this.content);
        game = Path.Combine(root, "Scripting", "Game");
        project = Path.Combine(game, "Cascaded.Game.csproj");
        sourceless = !Directory.Exists(this.content);
        if (sourceless)
        {
            nextScan = long.MaxValue;
            status = "无源只读模式（使用预编程序集与预编着色器库）";
            return;
        }
        if (!File.Exists(project)) throw new FileNotFoundException("找不到游戏工程", project);
        string scratch = CascadedTemp.Root;
        // Keep nested shader staging paths well below Windows MAX_PATH (260) even under %LOCALAPPDATA%.
        string job = "gb-" + Guid.NewGuid().ToString("N")[..8];
        // A repository opened as the project contains the normal temp root.
        // Keep the build tool's external-workspace guarantee in that case.
        if (backends.Length != 0 && (Path.TrimEndingDirectorySeparator(scratch).Equals(root,
            StringComparison.OrdinalIgnoreCase) || scratch.StartsWith(root + Path.DirectorySeparatorChar,
            StringComparison.OrdinalIgnoreCase)))
        {
            scratch = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "CascadedEngine", "SB");
        }
        work = Path.Combine(scratch, job);
        try
        {
            Watch(this.content, true);
            Watch(game, true);
            if (backends.Length != 0) Watch(root, false, "ShaderProject.json");
            if (skipInitialScan)
            {
                var baseline = new ProjectInputs(this.content, game, backends.Length != 0);
                baseline.Capture();
                previous = baseline;
                tracked = new HashSet<string>(baseline.Paths, StringComparer.OrdinalIgnoreCase);
                observed = revision;
                nextScan = long.MaxValue;
                if (backends.Length != 0) WatchDependencies(baseline);
                status = "就绪（使用启动程序集，等待源码变更）";
            }
        }
        catch { Dispose(); throw; }
    }

    private void Watch(string directory, bool recursive, string filter = "*")
    {
        if (watchers.TryGetValue(directory, out var existing))
        {
            if (!existing.Filters.Contains(filter)) existing.Filters.Add(filter);
            return;
        }
        var watcher = new FileSystemWatcher(directory, filter)
        {
            IncludeSubdirectories = recursive,
            NotifyFilter = NotifyFilters.FileName | NotifyFilters.DirectoryName | NotifyFilters.LastWrite
        };
        watchers.Add(directory, watcher);
        bool DirectInput(string path)
        {
            if (directory == content)
                return !stagedContent && path.EndsWith(".cs", StringComparison.OrdinalIgnoreCase);
            if (directory != game || !ProjectInputs.Script(path)) return false;
            string relative = Path.GetRelativePath(game, path);
            return !relative.StartsWith("obj" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) &&
                   !relative.StartsWith("bin" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase);
        }
        void Changed(object sender, FileSystemEventArgs ev)
        {
            // MSBuild reads these original files. An A -> B -> A save during
            // compilation is unsafe even when the final content hash matches.
            if (DirectInput(ev.FullPath) || ev is RenamedEventArgs renamed && DirectInput(renamed.OldFullPath))
            {
                Rescan();
                return;
            }
            // Ignore continuous writes to unrelated assets and editor logs.
            // Membership changes still trigger discovery of new input paths.
            if (!recursive || ev.ChangeType != WatcherChangeTypes.Changed || tracked.Contains(ev.FullPath))
                ChangedOnDisk();
        }
        watcher.Changed += Changed;
        watcher.Created += Changed;
        watcher.Deleted += Changed;
        watcher.Renamed += Changed;
        watcher.Error += (_, _) => Rescan();
        watcher.EnableRaisingEvents = true;
    }

    private void WatchDependencies(ProjectInputs inputs)
    {
        // Watch the closest existing parent of a missing lookup, including
        // external include roots. Retain prior watchers on failed compiles.
        foreach (var pair in watchers.ToArray())
        {
            if (pair.Value.IncludeSubdirectories || Directory.Exists(pair.Key)) continue;
            pair.Value.Dispose();
            watchers.Remove(pair.Key);
        }
        foreach (string path in inputs.Paths)
        {
            if (path.StartsWith(content + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) ||
                path.StartsWith(game + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) continue;
            string directory = Path.GetDirectoryName(path);
            while (directory != null && !Directory.Exists(directory)) directory = Path.GetDirectoryName(directory);
            if (directory != null)
                Watch(directory, false, Path.GetRelativePath(directory, path).Split(Path.DirectorySeparatorChar)[0]);
        }
    }

    private void ChangedOnDisk() => Interlocked.Exchange(ref nextScan, Environment.TickCount64 + 250);

    internal void Rescan()
    {
        Interlocked.Increment(ref revision);
        ChangedOnDisk();
    }

    internal bool Tick(bool sceneActive, bool callbacksIdle, Action<string> activate) =>
        TickProject(sceneActive, callbacksIdle, candidate => candidate.Publish(() => activate(candidate.Assembly)));

    // The UI owns activation. Workers and file notifications only prepare or
    // invalidate results, and never enter script, resource or rendering code.
    internal bool TickProject(bool sceneActive, bool callbacksIdle, Action<ProjectBuild> activate,
        Func<Action<ProjectBuild>> capture = null)
    {
        if (disposed || sourceless) return false;
        if (build?.IsCompleted == true)
        {
            try
            {
                var result = build.GetAwaiter().GetResult();
                if (result != null)
                {
                    if (pending != null) Discard(pending.Directory);
                    pending = null;
                    previous = result.Inputs;
                    tracked = new HashSet<string>(previous.Paths, StringComparer.OrdinalIgnoreCase);
                    observed = result.Revision;
                    if (backends.Length != 0) WatchDependencies(previous);
                    if (result.Stale || observed != Interlocked.Read(ref revision))
                    {
                        status = $"版本 {result.Version} 已过期，等待最新输入" + result.StaleReason;
                        Discard(result.Directory);
                        Rescan();
                    }
                    else if (result.Error != null)
                    {
                        status = result.Error;
                        Discard(result.Directory);
                    }
                    else pending = result;
                    // Covers changes before a newly discovered watcher was installed.
                    ChangedOnDisk();
                }
            }
            catch (Exception error) { status = $"版本 {started} 编译失败，{error.Message}"; }
            build = null;
        }
        long due = Interlocked.Read(ref nextScan);
        if (build == null && due <= Environment.TickCount64 &&
            Interlocked.CompareExchange(ref nextScan, long.MaxValue, due) == due)
        {
            long requested = Interlocked.Read(ref revision);
            try
            {
                // Capture mount revisions on the host thread before compilation.
                // A redundant scan cannot change an older pending job's ownership.
                var target = capture?.Invoke();
                build = Task.Run(() => BuildAsync(requested, target, shutdown.Token));
            }
            catch (Exception ex) { status = $"项目库准备失败，{ex.Message}"; }
        }

        if (pending == null || observed != Interlocked.Read(ref revision)) return false;
        if (build != null) return !sceneActive;
        if (sceneActive) { status = $"版本 {started} 已编译，停止试玩后生效"; return false; }
        if (!callbacksIdle) { status = $"版本 {started} 等待脚本任务结束"; return true; }
        var ready = pending;
        pending = null;
        bool committed = false, publishing = true;
        void Validate()
        {
            if (disposed || !publishing || ready.Revision != Interlocked.Read(ref revision) || ready.Version != started || committed)
                throw new ProjectInputsChanged($"版本 {ready.Version} 已过期");
        }
        try
        {
            void Publish(Action commit)
            {
                ProjectPublication.Publish(root, ready.Outputs, ready.Inputs, Validate, commit);
                committed = true;
            }
            Validate();
            (ready.CommitTarget ?? activate)(new(ready.Version, ready.Assembly, ready.CandidateRoot, Publish));
            if (!committed) throw new InvalidOperationException("项目未提交");
        }
        catch (ProjectInputsChanged)
        {
            status = $"版本 {ready.Version} 已过期，等待最新输入";
            Rescan();
        }
        catch (Exception ex)
        {
            status = $"版本 {started} 加载失败，{ex.Message}";
            ChangedOnDisk();
        }
        finally { publishing = false; }
        if (committed)
        {
            active = ready.Version;
            activeScripts = ready.Scripts;
            hadLibrary = ready.CandidateRoot != null;
            status = "已生效";
        }
        else Discard(ready.Directory);
        return false;
    }

    private async Task<Attempt> BuildAsync(long requested, Action<ProjectBuild> target, CancellationToken token)
    {
        // Only suppress a notification if every path and byte still matches the
        // last attempted inputs, including expected writes to generated files.
        if (previous != null && requested == observed)
        {
            try { if (previous.Matches()) return null; }
            catch (IOException) { /* take a fresh snapshot and surface persistent errors */ }
        }

        long version = Interlocked.Increment(ref started);
        string directory = Path.Combine(work, version.ToString());
        var inputs = new ProjectInputs(content, game, backends.Length != 0);
        var result = new Attempt(version, requested, directory, inputs, target);
        string phase = "Shader 构建";
        bool captured = false;
        try
        {
            status = $"正在编译版本 {version} · 项目输入";
            Directory.CreateDirectory(directory);
            inputs.Capture();
            captured = true;
            var options = new List<string>();
            stagedContent = inputs.ShaderArguments(options, hadLibrary);
            if (stagedContent)
            {
                status = $"正在编译版本 {version} · Shader {string.Join(", ", backends)}";
                result.CandidateRoot = Path.Combine(directory, "cand");
                string report = Path.Combine(directory, "dependencies.json");
                var (tool, binary) = ShaderTools();
                var arguments = new List<string> { "-B", "-X", "utf8", tool, root, "--bin", binary,
                    "--candidate", result.CandidateRoot, "--report", report, "--content", Path.GetRelativePath(root, content) };
                arguments.AddRange(options);
                foreach (string backend in backends) arguments.AddRange(["--backend", backend]);
                try { await Run("python", arguments, token).ConfigureAwait(false); }
                finally
                {
                    if (File.Exists(report))
                    {
                        using var json = JsonDocument.Parse(File.ReadAllBytes(report));
                        foreach (var item in json.RootElement.GetProperty("events").EnumerateArray())
                            inputs.Dependencies(item.GetProperty("files"));
                        string reason = json.RootElement.GetProperty("stale").GetString();
                        if (!string.IsNullOrEmpty(reason))
                        {
                            result.StaleReason = " · " + reason;
                            throw new ProjectInputsChanged(reason);
                        }
                    }
                }
                ProjectPublication.ReadReceipt(root, result.CandidateRoot, inputs, result.Outputs);
            }

            token.ThrowIfCancellationRequested();
            result.Scripts = inputs.Scripts(result.Outputs);
            if (result.CandidateRoot == null || activeScripts == null || activeScripts.Count != result.Scripts.Count ||
                result.Scripts.Any(file => !activeScripts.TryGetValue(file.Key, out var old) || old != file.Value))
            {
                phase = "C# 编译";
                status = $"正在编译版本 {version} · C#";
                string output = Path.Combine(directory, "bin");
                var engine = typeof(IGameScript).Assembly;
                var configuration = engine.GetCustomAttribute<AssemblyConfigurationAttribute>()?.Configuration ?? "Debug";
                var arguments = new List<string> { "build", project, "-c", configuration, "--nologo", "-v:q", "-clp:NoSummary",
                    "--disable-build-servers", "--no-incremental", "--artifacts-path", Path.Combine(directory, "cache"),
                    "-o", output, "-p:GameHostAssembly=" + engine.Location, "-p:NuGetAudit=false" };
                string sdkRoot = ResolveEngineSdkRoot();
                if (!string.IsNullOrEmpty(sdkRoot))
                    arguments.Add("-p:CascadedEngineSdk=" + sdkRoot);
                string view = null;
                if (result.CandidateRoot != null)
                {
                    view = Path.Combine(directory, "CAResources");
                    inputs.Stage(view, result.Scripts, result.Outputs);
                    arguments.Add("-p:GameContentRoot=" + view);
                }
                Interlocked.Increment(ref builds);
                await Run("dotnet", arguments, token, view).ConfigureAwait(false);
                result.Assembly = Path.Combine(output, GameAssembly.FileName);
                if (!File.Exists(result.Assembly)) throw new FileNotFoundException(result.Assembly);
            }
            result.Stale = !inputs.Matches();
        }
        catch (Exception error)
        {
            result.Error = $"版本 {version} {phase}失败，{error.Message}";
            inputs.Retain(previous);
            // A compiler error caused by editing in flight belongs to the old
            // request. Only diagnose failures against the still-current inputs.
            result.Stale = error is ProjectInputsChanged || (captured && !inputs.Matches());
        }
        return result;
    }

    internal static string ResolveEngineSdkRoot()
    {
        static bool IsSdk(string dir) =>
            !string.IsNullOrEmpty(dir) &&
            File.Exists(Path.Combine(dir, "sdk", "msbuild", "Cascaded.Game.props"));

        string envSdk = Environment.GetEnvironmentVariable("CASCADED_ENGINE_SDK");
        if (!string.IsNullOrWhiteSpace(envSdk))
        {
            string full = Path.GetFullPath(envSdk.Trim());
            if (IsSdk(full)) return full;
        }
        string assemblyDir = Path.GetDirectoryName(typeof(IGameScript).Assembly.Location);
        if (!string.IsNullOrEmpty(assemblyDir))
        {
            for (var dir = new DirectoryInfo(assemblyDir); dir != null; dir = dir.Parent)
            {
                if (IsSdk(dir.FullName)) return dir.FullName;
            }
        }
        string procDir = !string.IsNullOrEmpty(Environment.ProcessPath)
            ? Path.GetDirectoryName(Environment.ProcessPath)
            : null;
        if (!string.IsNullOrEmpty(procDir))
        {
            for (var dir = new DirectoryInfo(procDir); dir != null; dir = dir.Parent)
            {
                if (IsSdk(dir.FullName)) return dir.FullName;
            }
        }
        return null;
    }

    private static (string Tool, string Binary) ShaderTools()
    {
        string binary = Path.GetDirectoryName(typeof(IGameScript).Assembly.Location) ?? string.Empty;
        string sdkRoot = ResolveEngineSdkRoot();
        if (!string.IsNullOrEmpty(sdkRoot))
        {
            foreach (string folder in new[] { "tools", "Tools" })
            {
                string sdkTool = Path.Combine(sdkRoot, folder, "build_project_shaders.py");
                if (!File.Exists(sdkTool)) continue;
                string sdkBin = Path.Combine(sdkRoot, "bin");
                if (File.Exists(Path.Combine(sdkBin, "ShaderLibraryCompiler.exe")))
                    return (sdkTool, sdkBin);
                if (File.Exists(Path.Combine(binary, "ShaderLibraryCompiler.exe")))
                    return (sdkTool, binary);
                string fallbackBin = Path.Combine(sdkRoot, "out", "build", "x64-relWithDebugInfo", "bin");
                if (File.Exists(Path.Combine(fallbackBin, "ShaderLibraryCompiler.exe")))
                    return (sdkTool, fallbackBin);
                return (sdkTool, binary);
            }
        }
        for (var directory = new DirectoryInfo(binary); directory != null; directory = directory.Parent)
        {
            foreach (string folder in new[] { "Tools", "tools" })
            {
                string tool = Path.Combine(directory.FullName, folder, "build_project_shaders.py");
                if (!File.Exists(tool)) continue;
                if (!File.Exists(Path.Combine(binary, "ShaderLibraryCompiler.exe")))
                    binary = Path.Combine(directory.FullName, "out", "build", "x64-relWithDebugInfo", "bin");
                return (tool, binary);
            }
        }
        throw new FileNotFoundException("Tools/build_project_shaders.py");
    }

    private static string ShaderDiagnostic(string output, string error)
    {
        // The project compiler repeats the Slang diagnostic with its target,
        // module and source excerpt. Prefer that block over the preceding traces.
        const string prefix = "build_project_shaders.py: error: ";
        int reason = error.IndexOf(prefix, StringComparison.Ordinal);
        if (reason >= 0) error = error[(reason + prefix.Length)..];
        int failure = output.IndexOf("Project build failed for ", StringComparison.Ordinal);
        if (failure >= 0 && (output[failure..].Contains("error[") || !output.Contains("error[")))
            output = output[failure..];
        else if (reason >= 0 && !output.Contains("error[") && !error.Contains("compilation failed with exit code"))
            output = ""; // Successful modules followed by a generation or planning error.
        return string.Join("\n", output.Split('\n').Where(line =>
            !line.StartsWith("ShaderBuild ", StringComparison.Ordinal)).Append(error)).Trim();
    }

    private async Task Run(string executable, IEnumerable<string> arguments, CancellationToken token, string view = null)
    {
        token.ThrowIfCancellationRequested();
        var start = new ProcessStartInfo(executable) { WorkingDirectory = game,
            RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true };
        foreach (string arg in arguments) start.ArgumentList.Add(arg);
        using var process = Process.Start(start);
        using var cancel = token.Register(() =>
        {
            try { if (!process.HasExited) process.Kill(entireProcessTree: true); }
            catch (InvalidOperationException) { }
        });
        var stdout = process.StandardOutput.ReadToEndAsync();
        var stderr = process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync().ConfigureAwait(false);
        string output = await stdout.ConfigureAwait(false), error = await stderr.ConfigureAwait(false);
        token.ThrowIfCancellationRequested();
        if (process.ExitCode == 0) return;
        string log = executable == "python" ? ShaderDiagnostic(output, error) : (output + error).Trim();
        if (view != null) log = log.Replace(view, content, StringComparison.OrdinalIgnoreCase);
        throw new InvalidOperationException(log.Length > 0 ? log : $"{executable} exited with code {process.ExitCode}");
    }

    private static void Discard(string directory)
    {
        try { if (Directory.Exists(directory)) Directory.Delete(directory, true); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { /* retry on shutdown */ }
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        foreach (var watcher in watchers.Values) watcher.Dispose();
        shutdown.Cancel();
        try { build?.GetAwaiter().GetResult(); } catch (Exception) { /* session is closing */ }
        shutdown.Dispose();
        // A cancelled build can exit before its child releases an analyzer DLL.
        for (int attempt = 0; Directory.Exists(work); ++attempt)
        {
            try { Directory.Delete(work, recursive: true); break; }
            catch (Exception ex) when (attempt < 6 && ex is IOException or UnauthorizedAccessException)
            {
                Thread.Sleep(20 << attempt);
            }
        }
    }
}
