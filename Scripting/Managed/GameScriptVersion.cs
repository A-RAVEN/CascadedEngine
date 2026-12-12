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
    private sealed class GameContext(string path) : AssemblyLoadContext(Path.GetFileName(Path.GetDirectoryName(path)), true)
    {
        private readonly AssemblyDependencyResolver resolver = new(path);
        protected override Assembly Load(AssemblyName name)
        {
            var engine = typeof(IGameScript).Assembly;
            if (name.Name == engine.GetName().Name) return engine;
            string file = resolver.ResolveAssemblyToPath(name);
            if (file == null) return null;
            using var stream = File.OpenRead(file);
            return LoadFromStream(stream);
        }

        protected override IntPtr LoadUnmanagedDll(string name)
        {
            string file = resolver.ResolveUnmanagedDllToPath(name);
            return file == null ? IntPtr.Zero : LoadUnmanagedDllFromPath(file);
        }
    }

    internal readonly Dictionary<string, GeneratedAssetCodec> Codecs = new(StringComparer.Ordinal);
    internal readonly List<IGameScript> Scripts = new();
    internal Editor.IMeshAuthoring MeshAuthoring;
    internal readonly RenderPipelines Pipelines = new();
    internal readonly ScriptWorkGroup Work = new();
    internal readonly AssemblyLoadContext Context;
    internal int TypeCount, EngineTypes;

    internal GameScriptVersion(string path, bool collectible)
    {
        Context = collectible ? new GameContext(path) : AssemblyLoadContext.GetLoadContext(typeof(IGameScript).Assembly);
    }

    internal Type[] Discover(string path)
    {
        Assembly assembly;
        if (Context.IsCollectible)
        {
            using var stream = File.OpenRead(path);
            assembly = Context.LoadFromStream(stream);
        }
        else assembly = Context.LoadFromAssemblyPath(path);
        RuntimeHelpers.RunModuleConstructor(assembly.ManifestModule.ModuleHandle);
        var types = assembly.GetTypes();
        TypeCount = types.Length;
        EngineTypes = types.Count(t => t.Namespace == "Scripting.Managed" ||
            t.Namespace?.StartsWith("Scripting.Managed.", StringComparison.Ordinal) == true);
        var implementations = types.Where(t => t.IsClass && !t.IsAbstract && typeof(IGameScript).IsAssignableFrom(t))
            .OrderBy(t => t.FullName, StringComparer.Ordinal).ToArray();
        if (implementations.Length == 0) throw new InvalidDataException("游戏程序集没有 IGameScript 实现");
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
        }
        Pipelines.Seal();
    }

    internal void Retire()
    {
        Pipelines.Retire();
        MeshAuthoring = null;
        for (int i = Scripts.Count - 1; i >= 0; --i)
        {
            if (Scripts[i] is not IDisposable owner) continue;
            try { owner.Dispose(); }
            catch (Exception e) { Host.LogFromEditor($"Game script disposal failed: {e.Message}"); }
        }
        Scripts.Clear();
        if (Context.IsCollectible) Context.Unload();
    }
}
