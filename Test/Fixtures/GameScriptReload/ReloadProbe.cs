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

[AssetType("reload.settings")]
public sealed partial class ReloadSettings { public int Value; }

// Copied into an isolated game project by the editor acceptance test.
public sealed partial class ReloadProbe : IGameScript
{
    private const string AssetPath = "reload-settings.json";
    private static readonly ProfilerMarker Startup = new("Reload.Start");
    private ReloadSettings settings;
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
        if (speed == -1)
        {
            settings.Value = 101;
            db.Create("reload.settings", "rejected.json");
            db.Registry.ReleaseResource(AssetPath);
            db.Registry.UnregisterFactory("reload.settings");
            db.Create("reload.settings", "reinstalled.json");
            SceneRuntime.Register(Scene.Create("failed candidate"));
            throw new Exception("Rejected candidate fixture");
        }
        Result("ACTIVE", speed.ToString());
    }

    public void OnUpdate(GameUpdateContext update)
    {
        string command = Environment.GetEnvironmentVariable("RELOAD_COMMAND");
        if (command == null) return;
        using var action = Profiler.Scope("Reload.Command");
        Result("COMMAND", null);
        if (command == "move")
        {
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
            db.SaveAll();
            settings = (ReloadSettings)db.Load(AssetPath);
            if (settings.Value != 73 || db.Registry.HasResource("reinstalled.json"))
                throw new Exception("Explicit save/load or registry rollback failed");
            Result("CHECK", $"{contexts.Count},{contexts.FindAll(c => c.IsAlive).Count},{settings.Value}," +
                $"{db.Registry.HasResource("rejected.json")},{AssetFactoryBase.PendingCount}");
        }
    }
}
