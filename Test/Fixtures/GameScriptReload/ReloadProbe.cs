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

[AssetType("fixture.tone", Extension = ".tune")]
[CreateAssetMenu("Mix/Tone", Icon = "T")]
public sealed partial class Tone
{
    [Range(0,100)] public int Gain = 25;
    [Color] public System.Numerics.Vector4 Tint = new(0,1,0,1);
}

[AssetType("fixture.cold", Extension = ".cold")]
public sealed partial class Unopened { public int Width = 2; }

[AssetType("fixture.ink", Extension = ".mat")]
public sealed partial class Ink { public AssetRef<Texture2D> Map; public int Order; }

[SceneComponent("fixture.coat")]
public struct Coating { public int Layer; public AssetRef<Ink> Material; }

[AssetType("fixture.no-menu", Extension = ".notes")]
public sealed partial class ExistingNotes { public int Number = 33; }

public struct EditSide { public int Weight { get; set; } }
public enum Blend { Solid = 2, Matte = 7 }
[AssetType("fixture.paint", Extension = ".mat")]
[CreateAssetMenu("Surface/Paint", Icon = "P")]
public sealed partial class Paint
{
    public bool Active = true;
    public Blend Blend = Blend.Solid;
    [Color] public System.Numerics.Vector4 Color = new(1,0,0,1);
    public EditSide Left { get; set; } = new() { Weight = 14 };
    public EditSide Right { get; set; } = new() { Weight = 27 };
    [Range(0,1)] public float Scale = 0.5f;
    public string[] Tags = new[] { null, "tag" };
    public System.Numerics.Vector2 UV = new(2,3);
}

[AssetType("reload.settings")]
public sealed partial class ReloadSettings { public int Value; }

[AssetType("reload.other")]
public sealed partial class OtherSettings { public int Value; }

// Copied into an isolated game project by the editor acceptance test.
public sealed partial class ReloadProbe : IGameScript, IProjectSceneComponents
{
    public void RegisterSceneComponents(SceneComponentRegistry registry)
    {
        if (registry.Find("fixture.coat") == null)
            Cascaded.Generated.GameScripts.SceneComponents.Register(registry);
    }

    private void VerifyReferences(string mode)
    {
        var db = AssetDatabase.Current;
        var root = Path.Combine(Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT"), "CAResources");
        var ink = new AssetRef<Ink>("Models/Ink.mat");
        if (mode == "preview")
        {
            var h = assets.Acquire<Ink>(ink.Key);
            Require(db.Prepare(root, ink).Map.Key == "Models/Tile.png" &&
                assets.TryResolve(h, out var preview) && preview.Map.Key == "Models/Tile.png", "preview replaced");
            Result("REF", "preview");
            return;
        }
        if (mode != "read")
        {
            try
            {
                if (mode == "missing") db.Prepare(root, new AssetRef<Texture2D>("Models/Tile.png"));
                else if (mode == "unimported") db.Prepare(root, new AssetRef<Texture2D>("Models/Tile.png"));
                else db.Prepare(root, ink);
            }
            catch (Exception ex) when (ex.Message.Contains(mode switch
            {
                "missing" => "源文件缺失",
                "unimported" => "纹理尚未导入",
                _ => mode
            })) { Result("REF", "rejected"); return; }
            throw new Exception("expected invalid reference " + mode);
        }
        var scene = ((SceneAsset)db.Load("Refs.scene")).Instantiate();
        var assignment = scene.Entities[0].GetComponent<Coating>();
        Require(assignment.Material == ink && assignment.Layer == 77 && scene.Entities[1].Components.Count == 0, "scene reference");
        var old = db.OpenScope();
        db.Prepare(root, assignment.Material);
        var before = old.Acquire<Ink>(ink.Key);
        old.Dispose();
        using var next = db.OpenScope();
        var material = db.Prepare(root, assignment.Material);
        var after = next.Acquire<Ink>(ink.Key);
        Require(!old.TryResolve(before, out _) && !next.TryResolve(before, out _) &&
            next.TryResolve(after, out var fresh) && ReferenceEquals(fresh, material), "scope isolation");
        var cold = new AssetRef<Ink>("Models/Fresh.mat");
        Require(!db.Registry.HasResource(cold.Key), "unexpected registration");
        var loaded = db.Prepare(root, cold);
        var original = next.Acquire<Ink>(cold.Key);
        Require(loaded.Order == 63 && loaded.Map == material.Map &&
            ReferenceEquals(db.Prepare(root, cold), loaded) && next.TryResolve(original, out var same) &&
            ReferenceEquals(loaded, same), "cold prepare");
        var image = db.Prepare(root, material.Map);
        var other = db.Prepare(root, new AssetRef<Texture2D>("Other/Tile.png"));
        Require(image.Pixels.SequenceEqual(new byte[]{ 41, 51, 61, 255 }) &&
            other.Pixels.SequenceEqual(new byte[]{ 141, 151, 161, 255 }), "pixel mismatch");
        Result("REF", assignment.Material.Key + "/" + material.Map.Key + "/41/141/retired");
    }
    private const string AssetPath = "reload-settings.json";
    private static readonly ProfilerMarker Startup = new("Reload.Start");
    private ReloadSettings settings;
    private AssetScope assets;
    private AssetHandle<ReloadSettings> handle;
    private AssetHandle<Paint> firstPaint, secondPaint;
    private bool startedPaint;
    private AssetHandle<Tone> leftTone, rightTone;
    private bool observing;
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
            if (db.Registry.HasResource("Models/A.tune"))
            {
                var tone = (Tone)db.GetLoadedGameResource("Models/A.tune");
                int prior = tone.Gain;
                tone.Gain = 18;
                Result("TONE_CANDIDATE", prior + "->" + tone.Gain);
            }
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
        if (Environment.GetEnvironmentVariable("RELOAD_TONE_CHECK") is string inspect)
        {
            Result("TONE_CHECK", null);
            if (inspect == "gc")
            {
                GC.Collect(); GC.WaitForPendingFinalizers(); GC.Collect();
                var contexts = (List<WeakReference>)AppContext.GetData("reload.contexts");
                Result("TONE", contexts.Count + "," + contexts.Count(c => c.IsAlive));
                return;
            }
            if (!observing)
            {
                leftTone = assets.Acquire<Tone>("Models/A.tune");
                rightTone = assets.Acquire<Tone>("Models/B.tune");
                observing = true;
            }
            Require(assets.TryResolve(leftTone, out var a), "left tone detached");
            Require(assets.TryResolve(rightTone, out var b), "right tone detached");
            if (inspect == "mutate") a.Gain = 53;
            if (inspect == "restore") a.Gain = 44;
            var limit = Tone.GeneratedCodec.Fields.Single(f => f.Key == "Gain").Maximum;
            Result("TONE", FormattableString.Invariant($"{speed},{a.Gain},{b.Gain},{limit},{a.Tint.X},{a.Tint.Y}"));
        }
        if (Environment.GetEnvironmentVariable("RELOAD_REF_CHECK") is string mode)
        {
            Environment.SetEnvironmentVariable("RELOAD_REF_CHECK", null);
            try { VerifyReferences(mode); } catch (Exception ex) { Result("REF", ex.ToString()); }
        }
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
        if (Environment.GetEnvironmentVariable("RELOAD_PAINT_CHECK") == "1")
        {
            Environment.SetEnvironmentVariable("RELOAD_PAINT_CHECK", null);
            const string a = "Models/First.mat", b = "Models/Second.mat";
            if (!startedPaint)
            {
                firstPaint = assets.Acquire<Paint>(a);
                secondPaint = assets.Acquire<Paint>(b);
                startedPaint = true;
            }
            Require(assets.TryResolve(firstPaint, out var left), "lost paint A");
            Require(assets.TryResolve(secondPaint, out var right), "lost paint B");
            var db = AssetDatabase.Current;
            var world = (WorldOptions)db.GetLoadedGameResource("Models/World.config");
            Require(left.Tags.SequenceEqual(new string[] { null, "tag" }) &&
                right.Tags.SequenceEqual(left.Tags) && left.Right.Weight == 27 && right.Left.Weight == 14 &&
                left.UV == new System.Numerics.Vector2(2,3) && left.Color.X == 1 && left.Color.Y == 0 && left.Color.Z == 0,
                "asset fields modified outside target");
            Result("PAINT", FormattableString.Invariant(
                $"{left.Left.Weight},{right.Right.Weight},{world.Size},{left.Active},{(int)left.Blend},{left.Color.W},{left.Scale},{db.ContentRevision(a)},{db.ContentRevision(b)}"));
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
