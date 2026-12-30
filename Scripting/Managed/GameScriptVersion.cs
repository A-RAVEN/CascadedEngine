using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using Scripting.Managed.Assets;

namespace Scripting.Managed;

internal sealed class GameScriptVersion
{
    private sealed class GameContext(string path, bool collectible) : AssemblyLoadContext(Path.GetFileName(Path.GetDirectoryName(path)), collectible)
    {
        private readonly AssemblyDependencyResolver resolver = new(path);
        protected override Assembly Load(AssemblyName name)
        {
            var engine = typeof(IGameScript).Assembly;
            if (name.Name == engine.GetName().Name) return engine;
            string file = resolver.ResolveAssemblyToPath(name);
            if (file == null && !string.IsNullOrEmpty(name.Name))
            {
                string local = Path.Combine(Path.GetDirectoryName(path) ?? string.Empty, name.Name + ".dll");
                if (File.Exists(local)) file = local;
            }
            if (file == null) return null;
            using var stream = File.OpenRead(file);
            return LoadFromStream(stream);
        }

        protected override IntPtr LoadUnmanagedDll(string name)
        {
            string file = resolver.ResolveUnmanagedDllToPath(name);
            // ProjectReference content may sit beside GameScripts.dll without a
            // native deps.json entry. Stream-loaded assemblies have no Location.
            if (file == null && Path.GetFileName(name) == name)
            {
                string filename = name.EndsWith(".dll", StringComparison.OrdinalIgnoreCase) ? name : name + ".dll";
                string local = Path.Combine(Path.GetDirectoryName(path), filename);
                if (File.Exists(local)) file = local;
            }
            if (file == null) return IntPtr.Zero;
            if (IsCollectible)
            {
                // Windows locks a loaded DLL past Unload(). Keep version build
                // directories disposable and share identical binaries across reloads.
                using var input = File.OpenRead(file);
                string hash = Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(input));
                string cache = Path.Combine(CascadedTemp.Root, "native-modules", hash);
                Directory.CreateDirectory(cache);
                string cached = Path.Combine(cache, Path.GetFileName(file));
                if (!File.Exists(cached))
                {
                    string staging = cached + "." + Guid.NewGuid().ToString("N");
                    try
                    {
                        File.Copy(file, staging);
                        File.Move(staging, cached);
                    }
                    catch (IOException) when (File.Exists(cached)) { }
                    finally { File.Delete(staging); }
                }
                file = cached;
            }
            return LoadUnmanagedDllFromPath(file);
        }
    }

    internal readonly Dictionary<string, GeneratedAssetCodec> Codecs = new(StringComparer.Ordinal);
    internal readonly List<IGameScript> Scripts = new();
    internal Editor.IMeshAuthoring MeshAuthoring;
    internal readonly RenderPipelines Pipelines = new();
    internal readonly GameModules Modules = new();
    internal readonly Scene.SceneComponentRegistry Components = new();
    internal readonly Scene.EntityBehaviorRegistry Behaviors = new();
    internal readonly ScriptWorkGroup Work = new();
    internal readonly NativeWorkers Workers = new();
    internal readonly ProfilerMarkerCache ProfilerMarkers = new();
    internal readonly AssemblyLoadContext Context;
    private static long nextInstance;
    internal readonly long Instance = System.Threading.Interlocked.Increment(ref nextInstance);
    internal Guid ModuleId { get; private set; }
    internal int TypeCount, EngineTypes;

    internal GameScriptVersion(string path, bool collectible)
    {
        Context = collectible || File.Exists(Path.ChangeExtension(path, ".deps.json"))
            ? new GameContext(path, collectible)
            : AssemblyLoadContext.GetLoadContext(typeof(IGameScript).Assembly);
    }

    internal Type[] Discover(string path)
    {
        using var initialization = GameAssembly.EnterVersionInitialization(this);
        Assembly assembly;
        if (Context.IsCollectible)
        {
            using var stream = File.OpenRead(path);
            assembly = Context.LoadFromStream(stream);
        }
        else assembly = Context.LoadFromAssemblyPath(path);
        ModuleId = assembly.ManifestModule.ModuleVersionId;
        RuntimeHelpers.RunModuleConstructor(assembly.ManifestModule.ModuleHandle);
        var types = assembly.GetTypes();
        TypeCount = types.Length;
        EngineTypes = types.Count(t => t.Namespace == "Scripting.Managed" ||
            t.Namespace?.StartsWith("Scripting.Managed.", StringComparison.Ordinal) == true);
        var implementations = types.Where(t => t.IsClass && !t.IsAbstract && typeof(IGameScript).IsAssignableFrom(t))
            .OrderBy(t => t.FullName, StringComparer.Ordinal).ToArray();
        if (implementations.Length == 0) throw new InvalidDataException("游戏程序集没有 IGameScript 实现");
        Behaviors.Discover(assembly);
        return implementations;
    }

    internal void Instantiate(Type[] implementations)
    {
        foreach (var type in implementations)
        {
            var script = (IGameScript)Activator.CreateInstance(type);
            Scripts.Add(script);
            if (script is Editor.IMeshAuthoring authoring)
            {
                if (MeshAuthoring != null) throw new InvalidOperationException("Duplicate mesh authoring provider");
                MeshAuthoring = authoring;
            }
            if (script is IProjectRendering rendering) rendering.RegisterPipelines(Pipelines);
            if (script is Scene.IProjectSceneComponents source) source.RegisterSceneComponents(Components);
            if (script is IProjectModules project) project.RegisterModules(Modules);
        }
        Components.Seal();
        Behaviors.Seal();
        Modules.Seal();
        Pipelines.Seal();
    }

    internal void StartScript(IGameScript script)
    {
        if (script is IWorkerConsumer consumer) consumer.InitializeWorkers(Workers);
        script.OnEngineReady();
    }

    internal void Retire()
    {
        ProfilerMarkers.Retire();
        Modules.Retire();
        Pipelines.Retire();
        MeshAuthoring = null;
        for (int i = Scripts.Count - 1; i >= 0; --i)
        {
            if (Scripts[i] is not IDisposable owner) continue;
            try { owner.Dispose(); }
            catch (Exception e) { Host.LogFromEditor($"Game script disposal failed: {e.Message}"); }
        }
        Scripts.Clear();
        Behaviors.Retire();
        Components.Retire();
        Workers.Retire();
        if (Context.IsCollectible) Context.Unload();
    }
}
