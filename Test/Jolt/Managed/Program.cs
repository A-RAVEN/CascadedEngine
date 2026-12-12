using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Scripting.Managed;
using Scripting.Managed.Editor;

static class Program
{
    static readonly List<WeakReference> contexts = new();
    static nint module;
    static nint Export(string name) => NativeLibrary.GetExport(module, name);

    static unsafe void RetireDuringUpdate(GameScriptVersion version)
    {
        var script = version.Scripts.Single();
        var step = Task.Run(() =>
        {
            ((delegate* unmanaged<void>)Export("PauseStep"))();
            script.OnUpdate(new GameUpdateContext(0.016, null));
        });
        if (!SpinWait.SpinUntil(() => ((delegate* unmanaged<int>)Export("StepPaused"))() == 1, 10000))
            throw new Exception("No physical work submitted");
        using var started = new CountdownEvent(2);
        Task Close() => Task.Run(() => { started.Signal(); version.Workers.Retire(); });
        var one = Close();
        var two = Close();
        try
        {
            if (!started.Wait(10000) || Task.WaitAny(new[] { one, two }, 100) != -1)
                throw new Exception("Retirement returned during Step");
        }
        finally { ((delegate* unmanaged<void>)Export("ResumeStep"))(); }
        if (!Task.WaitAll(new[] { one, two, step }, 10000)) throw new Exception("Retirement timeout");
        try { script.OnUpdate(default); throw new Exception("Retired module accepted Step"); }
        catch (ObjectDisposedException) {}
    }

    static GameScriptVersion Start(string path, bool collectible)
    {
        var version = new GameScriptVersion(path, collectible);
        if (collectible) contexts.Add(new WeakReference(version.Context));
        try
        {
            version.Instantiate(version.Discover(path));
            foreach (var script in version.Scripts) version.StartScript(script);
            foreach (var script in version.Scripts) script.OnStart();
            return version;
        }
        catch
        {
            version.Retire();
            throw;
        }
    }

    static void Play(GameScriptVersion version)
    {
        var session = new PlayLifetime();
        GameAssembly.DispatchUpdate(version.Scripts, new GameUpdateContext(0.016, null) { Play = session });
        session.Finish();
        using var owner = new MemoryStream();
        if (session.TryRegister(owner) || !owner.CanWrite) throw new Exception("Retired session took ownership");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    static void Verify(string fixture, string content)
    {
        var startup = Start(fixture, false);
        startup.Retire();
        var old = Start(fixture, true);
        Play(old);
        Play(old);
        using var compiler = new GameScriptCompiler(content);
        var timeout = Stopwatch.StartNew();
        string path = null;
        while (!compiler.Status.Contains("停止试玩后生效"))
        {
            compiler.Tick(true, true, p => throw new Exception("Activated during play"));
            if (timeout.Elapsed.TotalSeconds > 120 || compiler.Status.Contains("失败") || compiler.Status.Contains("error "))
                throw new Exception(compiler.Status);
            Thread.Sleep(50);
        }
        compiler.Tick(false, true, p => path = p);
        if (path == null) throw new Exception(compiler.Status);
        Environment.SetEnvironmentVariable("JOLT_REJECT_CANDIDATE", "1");
        try { Start(path, true); throw new Exception("Candidate unexpectedly succeeded"); }
        catch (Exception e) when (e.Message == "Jolt candidate failure") {}
        finally { Environment.SetEnvironmentVariable("JOLT_REJECT_CANDIDATE", null); }
        Play(old);
        var next = Start(path, true);
        RetireDuringUpdate(old);
        old.Retire();
        Play(next);
        next.Retire();
    }

    static unsafe void CheckAbi(string fixture, nint manager, nint api)
    {
        nint library = NativeLibrary.Load(Path.Combine(Path.GetDirectoryName(Path.GetFullPath(fixture)),
                                                      "CascadedJoltNative.dll"));
        var create = (delegate* unmanaged<nint, nint, nint>)NativeLibrary.GetExport(library, "CreateRuntime");
        var open = (delegate* unmanaged<nint, nint>)Export("OpenScope");
        var close = (delegate* unmanaged<nint, void>)Export("CloseScope");
        nint scope = open(manager);
        try
        {
            int size = Marshal.ReadInt32(api, 4);
            byte* copy = stackalloc byte[size];
            foreach (int offset in new[] { 0, 4, 8, 8 + IntPtr.Size, 8 + 2 * IntPtr.Size, 8 + 3 * IntPtr.Size })
            {
                Buffer.MemoryCopy((void*)api, copy, size, size);
                if (offset < 8) *(int*)(copy + offset) = 0;
                else *(nint*)(copy + offset) = 0;
                if (create((nint)copy, scope) != 0) throw new Exception($"Accepted invalid worker API at {offset}");
            }
        }
        finally
        {
            close(scope);
            NativeLibrary.Free(library);
        }
        var workers = new NativeWorkers();
        NativeWorkerScope failed = null;
        try
        {
            workers.CreateModule<IDisposable>(lease =>
            {
                failed = lease;
                throw new InvalidOperationException("module construction");
            });
        }
        catch (InvalidOperationException e) when (e.Message == "module construction") {}
        if (failed?.Handle != 0) throw new Exception("Failed constructor retained scope");
        workers.Retire();
    }

    static unsafe void Main(string[] args)
    {
        module = NativeLibrary.Load(Path.GetFullPath(args[0]));
        var open = (delegate* unmanaged<uint, nint>)Export("OpenPool");
        var close = (delegate* unmanaged<nint, void>)Export("ClosePool");
        var api = (delegate* unmanaged<nint>)Export("Workers");
        var manager = open(4);
        NativeWorkers.Install(manager, api(), Export("OpenScope"), Export("CloseScope"));
        try
        {
            CheckAbi(args[1], manager, api());
            Verify(Path.GetFullPath(args[1]), Path.GetFullPath(args[2]));
            for (int i = 0; i < 10 && contexts.Any(w => w.IsAlive); ++i)
            {
                GC.Collect();
                GC.WaitForPendingFinalizers();
            }
            if (contexts.Any(w => w.IsAlive)) throw new Exception("Retired script context survived");
            Console.WriteLine($"PASS startup, repeat play, compiled candidate rollback/retry, collected={contexts.Count}");
        }
        finally
        {
            NativeWorkers.Install(0, 0, 0, 0);
            close(manager);
        }
    }
}
