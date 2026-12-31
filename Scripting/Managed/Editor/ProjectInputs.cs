using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Scripting.Managed.Editor;

internal sealed class ProjectInputsChanged(string message) : IOException(message);

// The same path/content snapshot drives debouncing, the C# build decision and
// both publication checks. A missing file is a dependency too (include search).
internal sealed class ProjectInputs(string content, string game, bool shaders)
{
    private readonly Dictionary<string, string> files = new(StringComparer.OrdinalIgnoreCase);
    // Reported dependencies may mention a path that is missing from the
    // project glob. Retaining those watches must not mask a later restoration.
    private readonly HashSet<string> sources = new(StringComparer.Ordinal);
    private readonly string root = Path.GetDirectoryName(content);
    private string Config => Path.Combine(root, "ShaderProject.json");

    [JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
    private sealed record Settings(int version, string[] manifests, string[] includes);

    internal static string Digest(string path)
    {
        if (Directory.Exists(path)) return "<directory>";
        if (!File.Exists(path)) return null;
        using var stream = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(stream)).ToLowerInvariant();
    }

    internal static bool Script(string path) =>
        Path.GetExtension(path).ToLowerInvariant() is ".cs" or ".csproj" or ".props" or ".targets";

    private static bool Module(string path) => path.EndsWith(".slang", StringComparison.Ordinal);

    private IEnumerable<string> Enumerate()
    {
        if (Directory.Exists(game))
        {
            foreach (string path in Directory.EnumerateFiles(game, "*", SearchOption.AllDirectories))
            {
                string relative = Path.GetRelativePath(game, path);
                if (relative.StartsWith("obj" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) ||
                    relative.StartsWith("bin" + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) continue;
                if (Script(path)) yield return path;
            }
        }
        if (Directory.Exists(content))
        {
            foreach (string path in Directory.EnumerateFiles(content, "*", SearchOption.AllDirectories))
                if (path.EndsWith(".cs", StringComparison.OrdinalIgnoreCase) ||
                    shaders && (Module(path) || path.EndsWith(".g.h", StringComparison.OrdinalIgnoreCase)))
                    yield return path;
        }
    }

    internal void Capture()
    {
        foreach (string file in Enumerate())
        {
            files.Add(file, Digest(file));
            sources.Add(file);
        }
        if (shaders) files.Add(Config, Digest(Config));
    }

    internal bool Matches()
    {
        foreach (var (path, expected) in files)
            if (Digest(path) != expected) return false;
        return sources.SetEquals(Enumerate());
    }

    internal IEnumerable<string> Paths => files.Keys;

    // A missing path can be several directories below the nearest watcher.
    // Notice each newly created ancestor so the next watch moves with it.
    private void TrackLookup(string path, string digest)
    {
        Expect(path, digest);
        if (digest != null) return;
        for (string parent = Path.GetDirectoryName(path); parent != null && !Directory.Exists(parent);
             parent = Path.GetDirectoryName(parent))
            files.TryAdd(parent, null);
    }

    internal void Retain(ProjectInputs previous)
    {
        if (previous == null) return;
        foreach (string path in previous.Paths)
            if (!files.ContainsKey(path)) files.Add(path, Digest(path));
    }

    internal bool ShaderArguments(List<string> args, bool hadLibrary)
    {
        if (!shaders) return false;
        bool required = hadLibrary || files.Keys.Any(Module);
        if (files[Config] == null) return required;
        try
        {
            byte[] bytes = File.ReadAllBytes(Config);
            Expect(Config, Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant());
            var config = JsonSerializer.Deserialize<Settings>(bytes);
            if (config?.version != 1 || config.manifests == null)
                throw new InvalidDataException("expected version 1 and manifests");
            foreach (string name in config.manifests)
            {
                if (string.IsNullOrWhiteSpace(name) || Path.IsPathRooted(name) || name.Contains('\\') ||
                    name.Split('/').Contains(".."))
                    throw new InvalidDataException($"invalid manifest path {name}");
                string path = Path.GetFullPath(name, root);
                TrackLookup(path, Digest(path));
                args.Add("--manifest");
                args.Add(name);
                required = true;
            }
            foreach (string name in config.includes ?? [])
            {
                if (string.IsNullOrWhiteSpace(name)) throw new InvalidDataException("invalid include path");
                string path = Path.GetFullPath(name, root);
                TrackLookup(path, Digest(path));
                args.Add("--include");
                args.Add(path);
            }
        }
        catch (ProjectInputsChanged) { throw; }
        catch (Exception ex) { throw new InvalidDataException($"{Config} {ex.Message}", ex); }
        return required;
    }

    internal void Dependencies(JsonElement dependencies)
    {
        foreach (var property in dependencies.EnumerateObject())
        {
            string path = Path.GetFullPath(property.Name);
            string digest = property.Value.GetString();
            TrackLookup(path, digest.Length == 0 ? null : digest);
        }
    }

    internal void Expect(string path, string previous)
    {
        if (!files.TryAdd(path, previous) && files[path] != previous)
            throw new ProjectInputsChanged(path);
    }

    internal void Installed(IEnumerable<ProjectOutput> outputs)
    {
        foreach (var output in outputs)
        {
            files[output.Path] = output.Sha256;
            if (output.Previous == null && output.Path.StartsWith(content + Path.DirectorySeparatorChar,
                StringComparison.OrdinalIgnoreCase)) sources.Add(output.Path);
        }
    }

    internal void Restore(ProjectOutput output)
    {
        files[output.Path] = output.Previous;
        if (output.Previous == null) sources.Remove(output.Path);
    }

    internal Dictionary<string, string> Scripts(IEnumerable<ProjectOutput> outputs)
    {
        var result = files.Where(p => p.Value != null && Script(p.Key))
            .ToDictionary(p => p.Key, p => p.Value, StringComparer.OrdinalIgnoreCase);
        foreach (var output in outputs)
            if (Script(output.Path)) result[output.Path] = output.Sha256;
        return result;
    }

    // Keep the real csproj, imports, references and analyzers. Only redirect the
    // content glob, with one source per destination even when generation changes it.
    internal void Stage(string destination, Dictionary<string, string> scripts, List<ProjectOutput> outputs)
    {
        Directory.CreateDirectory(destination);
        foreach (var (path, digest) in scripts)
        {
            if (!path.StartsWith(content + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) continue;
            string target = Path.Combine(destination, Path.GetRelativePath(content, path));
            Directory.CreateDirectory(Path.GetDirectoryName(target));
            var product = outputs.Find(p => p.Path.Equals(path, StringComparison.OrdinalIgnoreCase));
            File.Copy(product?.Source ?? path, target);
            if (Digest(target) != digest) throw new ProjectInputsChanged(path);
        }
    }
}
