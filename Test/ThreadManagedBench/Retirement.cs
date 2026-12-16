using System.Reflection;
using System.Runtime.CompilerServices;
using Scripting.Managed;

namespace ThreadManagedBench;

internal static class Retirement
{
    // This method is invoked from a second, collectible copy of the fixture.
    public static void OnWorker(Action body) => body();

    internal static void Check()
    {
        var weak = BlockRetirement();
        for (int i = 0; weak.IsAlive && i < 20; ++i)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
            Thread.Sleep(10);
        }
        Program.Check(!weak.IsAlive, "Retired assembly remained rooted by a continuation.");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference BlockRetirement()
    {
        string path = typeof(Retirement).Assembly.Location;
        var version = new GameScriptVersion(path, collectible: true);
        var weak = new WeakReference(version.Context);
        int unloaded = 0;
        version.Context.Unloading += _ => Interlocked.Increment(ref unloaded);
        using var stream = File.OpenRead(path);
        var callback = version.Context.LoadFromStream(stream).GetType(typeof(Retirement).FullName!, true)!
            .GetMethod(nameof(OnWorker))!.CreateDelegate<Action<Action>>();
        var scope = new ScriptTaskScope(new object(), version.Work);
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        int exited = 0;
        scope.PostContinuation(false, null, () => callback(() =>
        {
            entered.Set();
            if (release.Wait(TimeSpan.FromSeconds(5))) Interlocked.Increment(ref exited);
        }));
        try
        {
            Program.Check(entered.Wait(TimeSpan.FromSeconds(5)), "Collectible callback never entered.");
            scope.Close();
            typeof(GameAssembly).GetMethod("Retire", BindingFlags.Static | BindingFlags.NonPublic)!
                .Invoke(null, new object[] { version });
            GameAssembly.CollectRetired();
            Program.Check(!version.Work.Idle && unloaded == 0, "Unloaded an executing script version.");
        }
        finally { release.Set(); }
        Program.Check(SpinWait.SpinUntil(() => version.Work.Idle, TimeSpan.FromSeconds(5)) && exited == 1,
            "Retired callback failed to leave its version.");
        GameAssembly.CollectRetired();
        GameAssembly.CollectRetired();
        Program.Check(unloaded == 1, "Expected one unload after the last callback.");
        return weak;
    }
}
