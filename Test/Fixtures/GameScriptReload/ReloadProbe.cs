using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Linq;
using System.IO;
using System.Runtime.Loader;
using System.Threading;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

[AssetType("fixture.gold", Extension = ".mat", Version = 2)]
[CreateAssetMenu("Material/Gold", Icon = "Au")]
public sealed partial class Gold { public int Weight = 31; }
[AssetType("fixture.grass", Extension = ".mat")]
[CreateAssetMenu("Material/Grass", Icon = "Leaf")]
public sealed partial class Grass { public int Height = 17; }
[AssetType("fixture.config", Extension = ".config")]
[CreateAssetMenu("Options/World", Icon = "Cfg")]
public sealed partial class WorldOptions { public int Size = 64; }

[AssetType("reload.settings")]
public sealed partial class ReloadSettings { public int Value; }

[AssetType("reload.other")]
public sealed partial class OtherSettings { public int Value; }

// Copied into an isolated game project by the editor acceptance test.
public sealed partial class ReloadProbe : IGameScript
{
    private const string AssetPath = "reload-settings.json";
    private static readonly ProfilerMarker Startup = new("Reload.Start");
    private ReloadSettings settings;
    private AssetScope assets;
    private AssetHandle<ReloadSettings> handle;
    private static void Require(bool condition, string name)
    {
        if (!condition) throw new Exception($"Asset scope check failed: {name}");
    }

    private static void ValueComponent<T>(T value) where T : unmanaged { }

    private static void Reject<T>(Action action, string path) where T : Exception
    {
        try { action(); }
        catch (T error) when (error.Message.Contains(path, StringComparison.Ordinal)) { return; }
        throw new Exception("Unexpected acquisition at " + path);
    }

    private void CheckCurrent(int expected)
    {
        Require(assets.TryResolve(handle, out var current) &&
            ReferenceEquals(current, settings) && current.Value == expected, "current payload " + expected);
    }

    private static void CheckIndependentPath(AssetDatabase db)
    {
        const string path = "independent.json";
        var first = (OtherSettings)db.Create("reload.other", path);
        using var a = db.OpenScope();
        using var b = new AssetDatabase(db.Registry).OpenScope();
        var left = a.Acquire<OtherSettings>(path);
        var right = b.Acquire<OtherSettings>(path);
        var copy = a.Acquire<OtherSettings>(path);
        ValueComponent(left);
        first.Value = 71;
        Require(a.TryResolve(left, out var l) && a.TryResolve(copy, out var c) &&
            b.TryResolve(right, out var r) && ReferenceEquals(l, first) &&
            ReferenceEquals(c, l) && ReferenceEquals(r, l) && c.Value == 71, "shared mutation");
        Reject<InvalidOperationException>(() => b.Acquire<ReloadSettings>(path), path);
        Require(!a.TryResolve(right, out _) && !b.TryResolve(left, out _) &&
            !b.TryResolve(default(AssetHandle<OtherSettings>), out _), "wrong owner");
        a.Dispose();
        Require(!a.TryResolve(left, out _) && b.TryResolve(right, out _), "closed");
        db.SaveAll();
        Require(b.TryResolve(right, out _) && db.Registry.ReleaseResource(path) &&
            !b.TryResolve(right, out _) && File.Exists(db.Registry.GetResourceFullPath(path)), "release");
        Reject<KeyNotFoundException>(() => b.Acquire<OtherSettings>(path), path);
        Require(!db.Registry.HasResource(path), "no implicit load");
        var second = (OtherSettings)db.Create("reload.other", path);
        second.Value = 29;
        var replacement = b.Acquire<OtherSettings>(path);
        Require(!b.TryResolve(right, out _) && b.TryResolve(replacement, out var next) &&
            ReferenceEquals(next, second) && next.Value == 29 && first.Value == 71, "new registration");
        var loaded = (OtherSettings)db.Load(path);
        Require(!b.TryResolve(replacement, out _) && loaded.Value == 71 &&
            b.TryResolve(b.Acquire<OtherSettings>(path), out var read) && ReferenceEquals(read, loaded), "load");
        db.Registry.ReleaseResource(path);
    }
    private int speed = 1;
    static partial void Configure(ref int speed);
    private static void Result(string key, string value) => Environment.SetEnvironmentVariable("RELOAD_" + key, value);
    public void OnEngineReady() => Configure(ref speed);

    [ModuleInitializer]
    internal static void RecordVersions()
    {
        using var init = Profiler.Scope("Reload.Module");
        var contexts = (List<WeakReference>)AppContext.GetData("reload.contexts") ?? new();
        foreach (var context in AssemblyLoadContext.All)
            if (context.IsCollectible && context.Assemblies.Any(a => a.GetName().Name == "GameScripts") &&
                !contexts.Any(reference => ReferenceEquals(reference.Target, context)))
                contexts.Add(new WeakReference(context, trackResurrection: true));
        AppContext.SetData("reload.contexts", contexts);
    }

    public void OnStart()
    {
        var db = AssetDatabase.Current;
        using var startup = Startup.Auto();
        if (db.Registry.HasResource(AssetPath))
        {
            settings = (ReloadSettings)db.GetLoadedGameResource(AssetPath);
            if (settings.Value != 73) throw new Exception("Lost unsaved resource value");
        }
        else
        {
            settings = (ReloadSettings)db.Create("reload.settings", AssetPath);
            settings.Value = 73;
        }
        assets = db.OpenScope();
        handle = assets.Acquire<ReloadSettings>(AssetPath);
        ValueComponent(handle);
        Require(typeof(AssetHandle<ReloadSettings>) != typeof(AssetHandle<OtherSettings>), "typed components");
        CheckCurrent(73);
        var previous = AppContext.GetData("reload.scope") as AssetScope;
        if (previous != null)
            Reject<InvalidOperationException>(() => previous.Acquire<ReloadSettings>(AssetPath), AssetPath);
        if (speed == -1)
        {
            Require(previous != null, "outgoing scope");
            AppContext.SetData("reload.failedScope", assets);
            settings.Value = 101;
            CheckCurrent(101);
            db.Create("reload.settings", "rejected.json");
            db.Registry.ReleaseResource(AssetPath);
            db.Registry.CreateResource("reload.settings", AssetPath);
            Require(db.Registry.HasResource(AssetPath) && !assets.TryResolve(handle, out _), "detached proxy");
            Reject<KeyNotFoundException>(() => assets.Acquire<ReloadSettings>(AssetPath), AssetPath);
            Result("ASSET_CANDIDATE", "101,detached");
            db.Registry.UnregisterFactory("reload.settings");
            db.Create("reload.settings", "reinstalled.json");
            SceneRuntime.Register(Scene.Create("failed candidate"));
            throw new Exception("Rejected candidate fixture");
        }
        if (speed == 4) AppContext.SetData("reload.retiredScope", previous);
        AppContext.SetData("reload.scope", assets);
        Result("ACTIVE", speed.ToString());
    }

    public void OnUpdate(GameUpdateContext update)
    {
        if (Environment.GetEnvironmentVariable("CHECK_CREATED_ASSETS") == "1")
        {
            Environment.SetEnvironmentVariable("CHECK_CREATED_ASSETS", null);
            var db = AssetDatabase.Current;
            const string key = "Models/Gold.mat";
            Require(db.Registry.HasResource(key) && db.GetLoadedGameResource(key) is Gold { Weight: 31 } &&
                db.GetLoadedGameResource("Models/Grass.mat") is Grass { Height: 17 } &&
                db.GetLoadedGameResource("Models/World.config") is WorldOptions { Size: 64 }, "created registration");
            CheckCurrent(73);
            Require(db.Load(key) is Gold { Weight: 31 }, "load after registration");
            Result("CREATED", "31,17,64,73,31");
        }
        string command = Environment.GetEnvironmentVariable("RELOAD_COMMAND");
        if (command == null) return;
        using var action = Profiler.Scope("Reload.Command");
        Result("COMMAND", null);
        if (command == "move")
        {
            CheckCurrent(73);
            if (speed == 3 && AppContext.GetData("reload.failedScope") is AssetScope rejected)
            {
                Reject<InvalidOperationException>(() => rejected.Acquire<ReloadSettings>(AssetPath), AssetPath);
                Result("ASSET_ROLLBACK", "73,restored");
            }
            var entity = SceneRuntime.Active.Entities.Single(e => e.Id == Environment.GetEnvironmentVariable("CASCADED_PLAY_ENTITY"));
            float start = entity.Transform.Position.x;
            entity.Transform.Position.x += speed;
            Result("MOVE", FormattableString.Invariant($"{start:F2},{entity.Transform.Position.x:F2},{settings.Value}"));
        }
        if (command == "worker")
        {
            var tasks = SceneRuntime.Active.Tasks;
            _ = tasks.RunAsync(token => {
                Result("WORKER", "running");
                if (!SpinWait.SpinUntil(() => Environment.GetEnvironmentVariable("RELOAD_RELEASE") == "1", 60000))
                    throw new TimeoutException();
                Result("WORKER", tasks.TryCommit(() => settings.Value++) ? "stale write" : "cancelled");
                return 0;
            });
        }
        if (command == "check")
        {
            GC.Collect(); GC.WaitForPendingFinalizers(); GC.Collect();
            var contexts = (List<WeakReference>)AppContext.GetData("reload.contexts");
            var db = AssetDatabase.Current;
            if (File.Exists(db.Registry.GetResourceFullPath(AssetPath)))
                throw new Exception("Reload wrote the unsaved resource");
            var retired = (AssetScope)AppContext.GetData("reload.retiredScope");
            Require(retired != null, "retained old scope");
            Reject<InvalidOperationException>(() => retired.Acquire<ReloadSettings>(AssetPath), AssetPath);
            var beforeReattach = handle;
            Require(!assets.TryResolve(beforeReattach, out _), "same object registered again");
            handle = assets.Acquire<ReloadSettings>(AssetPath);
            Require(!assets.TryResolve(beforeReattach, out _), "old handle revived after acquisition");
            CheckCurrent(73);
            CheckIndependentPath(db);
            db.SaveAll();
            CheckCurrent(73);
            settings = (ReloadSettings)db.Load(AssetPath);
            Require(!assets.TryResolve(handle, out _), "replace active");
            handle = assets.Acquire<ReloadSettings>(AssetPath);
            CheckCurrent(73);
            Result("ASSET_SCOPES", "shared,isolated,replaced,retired");
            if (settings.Value != 73 || db.Registry.HasResource("reinstalled.json"))
                throw new Exception("Explicit save/load or registry rollback failed");
            Result("CHECK", $"{contexts.Count},{contexts.FindAll(c => c.IsAlive).Count},{settings.Value}," +
                $"{db.Registry.HasResource("rejected.json")},{AssetFactoryBase.PendingCount}");
        }
    }
}
