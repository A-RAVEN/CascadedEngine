using System;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed.Editor;

// One synchronous, thread-affine host operation. Keep the generated backend lease
// alive throughout preparation, script initialization and the commit boundary.
internal sealed class ShaderReload : IDisposable
{
    private const string HostLibrary = "CSharpHost";
    [DllImport(HostLibrary)] private static extern IntPtr ShaderReloadRead(IntPtr backend, out IntPtr target, out ulong id);
    [DllImport(HostLibrary)] private static extern IntPtr ShaderReloadPrepare(ref IntPtr batch, IntPtr backend,
        ulong expected, [MarshalAs(UnmanagedType.LPWStr)] string file, [MarshalAs(UnmanagedType.LPStr)] string digest);
    [DllImport(HostLibrary)] private static extern IntPtr ShaderReloadEnter(IntPtr batch);
    [DllImport(HostLibrary)] private static extern IntPtr ShaderReloadLock(IntPtr batch);
    [DllImport(HostLibrary)] private static extern void ShaderReloadCommit(IntPtr batch);
    [DllImport(HostLibrary)] private static extern void ShaderReloadDispose(IntPtr batch);

    private IntPtr batch;
    private static void Check(IntPtr error)
    {
        if (error != IntPtr.Zero) throw new InvalidOperationException(Marshal.PtrToStringUTF8(error));
    }

    internal sealed class Owner(CRenderBackend backend)
    {
        private ulong expected;
        private IntPtr Self => !backend.Disposed ? backend.NativeSelf :
            throw new InvalidOperationException("项目渲染后端已退出");
        internal string Target { get; private set; }

        internal void Capture()
        {
            Check(ShaderReloadRead(Self, out var target, out expected));
            Target = Marshal.PtrToStringUTF8(target);
        }

        internal void Prepare(ShaderReload change, string file, string hash)
        {
            try { Check(ShaderReloadPrepare(ref change.batch, Self, expected, file, hash)); }
            catch (Exception ex) { throw new InvalidOperationException($"Project [{Target}] {file}: {ex.Message}", ex); }
        }
    }

    internal void Enter() => Check(ShaderReloadEnter(batch));
    internal void Publish(Action<Action> publish, Action swap)
    {
        Check(ShaderReloadLock(batch));
        // Release every native lock before the caller starts retiring failed
        // scripts. A Dispose callback may itself look up a shader.
        try { publish(swap); }
        finally { Dispose(); }
    }
    internal void Commit() => ShaderReloadCommit(batch);
    public void Dispose()
    {
        if (batch == IntPtr.Zero) return;
        ShaderReloadDispose(batch);
        batch = IntPtr.Zero;
    }
}

// An editor session owns a specific set of mounts, independent of other renderers
// loaded by the process. The active assembly and libraries share one restart record.
internal sealed class ProjectShaderSession
{
    private readonly CRenderBackend[] devices;
    private readonly string store, marker;
    private string previous, lastAssembly;
    internal string[] Targets { get; }

    internal ProjectShaderSession(string content, params CRenderBackend[] devices)
    {
        string mounted = Environment.GetEnvironmentVariable("CASCADED_MOUNTED_PROJECT_ROOT");
        var project = Directory.GetParent(content).FullName;
        bool matches = !string.IsNullOrWhiteSpace(mounted) &&
            string.Equals(Path.TrimEndingDirectorySeparator(Path.GetFullPath(mounted)), project, StringComparison.OrdinalIgnoreCase);
        this.devices = matches ? devices.Distinct().ToArray() : [];
        Targets = CaptureOwners().Select(o => o.Target).Distinct().Order().ToArray();
        store = Path.Combine(project, ".cascaded", "shader-reload", string.Join("-", Targets));
        marker = Path.Combine(store, "current");
        if (Targets.Length != 0 && File.Exists(marker)) previous = File.ReadAllText(marker);
    }

    private ShaderReload.Owner[] CaptureOwners()
    {
        var owners = devices.Select(device => new ShaderReload.Owner(device)).ToArray();
        foreach (var owner in owners) owner.Capture();
        return owners;
    }

    private Action<ProjectBuild> Capture()
    {
        var owners = CaptureOwners();
        return build => Activate(build, owners);
    }

    internal bool Tick(GameScriptCompiler compiler) =>
        compiler.TickProject(Scene.SceneRuntime.Active != null, GameAssembly.WorkGroup?.Idle != false, null, Capture);

    private static string Hash(string file)
    {
        using var input = File.OpenRead(file);
        return Convert.ToHexString(SHA256.HashData(input)).ToLowerInvariant();
    }

    private static string Copy(string source, string destination)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(destination));
        File.Copy(source, destination);
        return Hash(destination);
    }

    private void Activate(ProjectBuild build, ShaderReload.Owner[] owners)
    {
        if (build.CandidateRoot == null)
        {
            if (build.Assembly != null) ImGuiEditorShell.ReloadProject(build.Assembly, build.Publish);
            else build.Publish(() => { });
            return;
        }

        if (owners.Length == 0)
            throw new InvalidOperationException("项目库的构建请求已过期");
        string token = Guid.NewGuid().ToString("N");
        string directory = Path.Combine(store, token);
        string next = Path.Combine(directory, "next");
        bool committed = false;
        try
        {
            string source = build.Assembly ?? lastAssembly ?? throw new InvalidOperationException("缺少配套的游戏程序集");
            string game = Path.Combine(directory, "game");
            string assembly = Path.Combine(game, GameAssembly.FileName);
            string input = Path.GetDirectoryName(source);
            foreach (var file in Directory.EnumerateFiles(input, "*", SearchOption.AllDirectories))
                Copy(file, Path.Combine(game, Path.GetRelativePath(input, file)));
            string record = token + " " + Hash(assembly);

            using var libraries = new ShaderReload();
            foreach (string target in Targets)
            {
                string name = target switch
                {
                    "vulkan" => "VulkanShaderLibrary.shLib",
                    "d3d12" => "D3D12ShaderLibrary.shLib",
                    _ => throw new NotSupportedException(target)
                };
                string file = Path.Combine(directory, "CAAssets", name);
                string hash = Copy(Path.Combine(build.CandidateRoot, "CAAssets", name), file);
                string manifest = Path.Combine("CAAssets.shader-manifests", name + ".manifest");
                record += " " + hash + " " + Copy(Path.Combine(build.CandidateRoot, manifest), Path.Combine(directory, manifest));
                foreach (var owner in owners)
                    if (owner.Target == target) owner.Prepare(libraries, file, hash);
            }
            File.WriteAllText(next, record);
            using var guard = new FileStream(Path.Combine(store, "publish.lock"), FileMode.OpenOrCreate, FileAccess.Write, FileShare.None);
            if ((File.Exists(marker) ? File.ReadAllText(marker) : null) != previous)
                throw new IOException("项目发布记录已由另一会话更改");
            libraries.Enter();
            void Publish(Action swap)
            {
                libraries.Publish(build.Publish, () =>
                {
                    string backup = Path.Combine(directory, "previous");
                    if (previous == null) File.Move(next, marker);
                    else File.Replace(next, marker, backup);
                    try { swap(); }
                    catch
                    {
                        if (previous == null) File.Delete(marker);
                        else File.Move(backup, marker, true);
                        throw;
                    }
                    libraries.Commit();
                    committed = true;
                    previous = record;
                    lastAssembly = assembly;
                });
            }
            ImGuiEditorShell.ReloadProject(build.Assembly == null ? null : assembly, Publish);
        }
        finally
        {
            if (!committed)
            {
                try { if (Directory.Exists(directory)) Directory.Delete(directory, true); }
                catch (IOException ex) { Host.LogFromEditor(ex.Message); }
            }
        }
        Environment.SetEnvironmentVariable("CASCADED_PROJECT_SHADER_STATUS", null);
        Environment.SetEnvironmentVariable("CASCADED_REJECTED_PROJECT_SHADER_PATH", null);
    }
}
