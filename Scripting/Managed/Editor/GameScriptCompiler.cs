using System;
using System.Diagnostics;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Threading;
using System.Threading.Tasks;

namespace Scripting.Managed.Editor;

internal sealed class GameScriptCompiler : IDisposable
{
    private readonly string project, work;
    private readonly List<FileSystemWatcher> watchers = new();
    private readonly CancellationTokenSource shutdown = new();
    private readonly object gate = new();
    private long requested = 1, started, active;
    private long lastChange;
    private Task<string> build;
    private string pending;
    private bool disposed;
    private string status = "等待编译";
    internal string Status => $"游戏脚本 · 当前版本 {(active == 0 ? "启动版本" : active.ToString())}\n{status}";

    internal GameScriptCompiler(string content)
    {
        project = Path.GetFullPath(Path.Combine(content, "..", "Scripting", "Game", "Cascaded.Game.csproj"));
        if (!File.Exists(project)) throw new FileNotFoundException("找不到游戏工程", project);
        work = Path.Combine(CascadedTemp.Root, "game-build-" + Guid.NewGuid().ToString("N"));
        try
        {
            foreach (string root in new[] { content, Path.GetDirectoryName(project) })
            {
                Watch(root, "*.cs", NotifyFilters.FileName | NotifyFilters.LastWrite);
                Watch(root, "*", NotifyFilters.DirectoryName);
            }
        }
        catch { Dispose(); throw; }
    }

    private void Watch(string root, string filter, NotifyFilters events)
    {
        var watcher = new FileSystemWatcher(root, filter) { IncludeSubdirectories = true, NotifyFilter = events };
        watchers.Add(watcher);
        bool Included(string path)
        {
            string relative = Path.GetRelativePath(root, path);
            return !relative.StartsWith("obj" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) &&
                !relative.StartsWith("bin" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase);
        }
        void Changed(object sender, FileSystemEventArgs ev) { if (Included(ev.FullPath)) Rescan(); }
        watcher.Changed += Changed;
        watcher.Created += Changed;
        watcher.Deleted += Changed;
        watcher.Renamed += (_, ev) => { if (Included(ev.OldFullPath) || Included(ev.FullPath)) Rescan(); };
        watcher.Error += (_, _) => Rescan();
        watcher.EnableRaisingEvents = true;
    }

    internal void Rescan()
    {
        lock (gate) { requested++; lastChange = Environment.TickCount64; }
    }

    // Called between game updates. Returns true when a ready candidate needs to
    // drain callbacks before a queued play request can enter a new activation.
    internal bool Tick(bool sceneActive, bool callbacksIdle, Action<string> activate)
    {
        lock (gate)
        {
            if (build != null && build.IsCompleted)
            {
                try
                {
                    string result = build.GetAwaiter().GetResult();
                    if (started == requested) pending = result;
                }
                catch (Exception ex) { if (started == requested) status = ex.Message; }
                build = null;
            }
            if (requested != started)
            {
                pending = null;
                if (build == null && Environment.TickCount64 - lastChange >= 250)
                {
                    started = requested;
                    status = $"正在编译版本 {started}";
                    build = BuildAsync(started, shutdown.Token);
                }
            }
            if (pending == null) return false;
            if (sceneActive) { status = $"版本 {started} 已编译，停止试玩后生效"; return false; }
            if (!callbacksIdle) { status = $"版本 {started} 等待脚本任务结束"; return true; }
            try { activate(pending); active = started; status = "已生效"; }
            catch (Exception ex) { status = $"版本 {started} 加载失败：{ex.Message}"; }
            pending = null;
            return false;
        }
    }

    private async Task<string> BuildAsync(long version, CancellationToken token)
    {
        string output = Path.Combine(work, version.ToString());
        var engine = typeof(IGameScript).Assembly;
        var configuration = engine.GetCustomAttribute<AssemblyConfigurationAttribute>()?.Configuration ?? "Debug";
        var start = new ProcessStartInfo("dotnet") { WorkingDirectory = Path.GetDirectoryName(project),
            RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true };
        // A superseded build may finish writing intermediates after the next edit.
        // A fresh output directory alone does not force MSBuild to compile the new inputs.
        foreach (string arg in new[] { "build", project, "-c", configuration, "--nologo", "-v:q",
            "--disable-build-servers", "--no-incremental", "--artifacts-path", Path.Combine(work, "cache"), "-o", output,
            "-p:GameHostAssembly=" + engine.Location, "-p:NuGetAudit=false" }) start.ArgumentList.Add(arg);
        using var process = Process.Start(start);
        using var cancel = token.Register(() =>
        {
            try { if (!process.HasExited) process.Kill(entireProcessTree: true); }
            catch (InvalidOperationException) { }
        });
        var stdout = process.StandardOutput.ReadToEndAsync();
        var stderr = process.StandardError.ReadToEndAsync();
        await process.WaitForExitAsync().ConfigureAwait(false);
        string log = (await stdout.ConfigureAwait(false)) + (await stderr.ConfigureAwait(false));
        token.ThrowIfCancellationRequested();
        if (process.ExitCode != 0) throw new InvalidOperationException(log.Trim());
        return Path.Combine(output, GameAssembly.FileName);
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        foreach (var watcher in watchers) watcher.Dispose();
        shutdown.Cancel();
        try { build?.GetAwaiter().GetResult(); } catch (Exception) { /* session is closing */ }
        shutdown.Dispose();
        // A cancelled dotnet build can exit before its child compiler releases
        // the analyzer DLL on Windows. Only retry this session's private tree.
        for (int attempt = 0; Directory.Exists(work); ++attempt)
        {
            try
            {
                Directory.Delete(work, recursive: true);
                break;
            }
            catch (Exception ex) when (attempt < 6 && ex is IOException or UnauthorizedAccessException)
            {
                Thread.Sleep(20 << attempt);
            }
        }
    }
}
