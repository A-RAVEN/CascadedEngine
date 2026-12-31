using System;
using System.IO;
using System.Reflection;
using System.Runtime.Loader;

namespace Scripting.Managed;

/// <summary>
/// Pure-runtime inversion-of-control bridge implemented by Scripting.Editor.dll.
/// Keeps Scripting.Managed.dll 100% free of Editor, ImGui, CEF, and WebView2 compile-time references.
/// </summary>
internal unsafe interface IEditorHostBridge
{
    bool IsEditorEnabled { get; }
    void TickProbes(EngineApiMirror* api);
    void TickEditor(
        Scripting.Generated.Bindings.Cawindow.IWindowSystem system,
        ScriptRenderBackend backend,
        bool renderTablesBound);
    bool AdvanceScripts();
    GameSession AdvancePlay(
        Scripting.Generated.Bindings.Cawindow.IWindowSystem system,
        Scripting.Generated.Bindings.Cawindow.IWindow hostWindow,
        bool offscreen);
    bool PlayDockedActive { get; }
    bool GameInputAllowed { get; }
    RenderViewport PlayViewport { get; }
    void FinishPlay();
    double LastCefTickMs { get; }
    void RecordConsoleLog(string text);
    void ClearUndoForOwner(long ownerInstance);
    void CancelReimportAndWait();
    (int Imported, int CacheHits, int Skipped, int Pushed, int ManifestEntries) RunUnattendedImport(
        string projectRoot,
        bool pushCache);
    void Shutdown(string reason);
    bool TryRunEditorReverseRoute(
        EngineApiMirror* api,
        string phase,
        Action<string, object> write);
}

/// <summary>
/// Loads Scripting.Editor.dll into the EXACT same AssemblyLoadContext as Host
/// (avoiding duplicate Host static state when CSharpHost loads Scripting.Managed into an isolated ALC).
/// Standalone player (CASCADED_STANDALONE_PLAYER=1) never probes or loads Scripting.Editor.dll.
/// </summary>
internal static class EditorHostBridge
{
    private static readonly object s_gate = new();
    private static IEditorHostBridge s_current;
    private static bool s_attempted;
    private static string s_loadError = string.Empty;
    private static bool s_resolverHooked;

    internal static IEditorHostBridge Current => s_current;
    internal static bool IsEditorEnabled => s_current?.IsEditorEnabled ?? false;

    internal static void Register(IEditorHostBridge bridge)
    {
        lock (s_gate)
        {
            s_current = bridge ?? throw new ArgumentNullException(nameof(bridge));
            s_attempted = true;
            s_loadError = string.Empty;
        }
    }

    internal static bool RequiresEditorAssemblyFromEnvironment()
    {
        if (Environment.GetEnvironmentVariable("CASCADED_EDITOR") == "1") return true;
        if (Environment.GetEnvironmentVariable("CASCADED_EDITOR_IMPORT_ARTIFACTS") == "1") return true;
        if (Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_MANAGER") == "1") return true;
        if (!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_IMGUI_BINDING_READINGS"))) return true;
        if (!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_IMGUI_DOCKING_TRACE"))) return true;
        if (!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_IMGUI_SCENE_SPIKE"))) return true;
        if (!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_IMGUI_WEBVIEW_PROBE"))) return true;
        if (!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_IMGUI_ASSET_BROWSER"))) return true;
        return false;
    }

    internal static bool EnsureLoaded(bool required, out string error)
    {
        error = string.Empty;
        if (s_current != null) return true;

        bool standalone = Environment.GetEnvironmentVariable("CASCADED_STANDALONE_PLAYER") == "1";
        if (standalone)
        {
            if (required)
            {
                error = "独立播放器模式（CASCADED_STANDALONE_PLAYER=1）禁止加载编辑器程序集 Scripting.Editor.dll";
                return false;
            }
            return true;
        }

        lock (s_gate)
        {
            if (s_current != null) return true;
            if (s_attempted)
            {
                if (!required) return true;
                error = string.IsNullOrEmpty(s_loadError)
                    ? "缺少编辑器程序集 Scripting.Editor.dll"
                    : s_loadError;
                return false;
            }

            string hostDir = Path.GetDirectoryName(typeof(Host).Assembly.Location) ?? string.Empty;
            string editorPath = Path.Combine(hostDir, "Scripting.Editor.dll");
            if (!File.Exists(editorPath))
            {
                s_attempted = true;
                s_loadError = $"缺少编辑器程序集 Scripting.Editor.dll（路径：{editorPath}）";
                if (!required) return true;
                error = s_loadError;
                return false;
            }

            try
            {
                var hostAlc = AssemblyLoadContext.GetLoadContext(typeof(Host).Assembly)
                    ?? AssemblyLoadContext.Default;
                HookDependencyResolver(hostAlc, editorPath, hostDir);
                Assembly editorAsm = hostAlc.LoadFromAssemblyPath(editorPath);
                Type bootType = editorAsm.GetType("Scripting.Managed.Editor.EditorHostBootstrap", throwOnError: false);
                MethodInfo register = bootType?.GetMethod(
                    "Register",
                    BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic);
                if (register == null)
                {
                    s_attempted = true;
                    s_loadError = $"编辑器程序集 {editorPath} 缺少入口 Scripting.Managed.Editor.EditorHostBootstrap.Register()";
                    if (!required) return true;
                    error = s_loadError;
                    return false;
                }
                register.Invoke(null, null);
                s_attempted = true;
                if (s_current == null)
                {
                    s_loadError = $"调用 {editorPath} 注册入口后 IEditorHostBridge 仍为空";
                    if (!required) return true;
                    error = s_loadError;
                    return false;
                }
                return true;
            }
            catch (Exception ex)
            {
                s_attempted = true;
                s_loadError = $"加载编辑器程序集 {editorPath} 失败：{ex.GetBaseException().Message}";
                if (!required) return true;
                error = s_loadError;
                return false;
            }
        }
    }

    private static void HookDependencyResolver(AssemblyLoadContext alc, string editorPath, string hostDir)
    {
        if (s_resolverHooked) return;
        s_resolverHooked = true;
        AssemblyDependencyResolver resolver = null;
        try { resolver = new AssemblyDependencyResolver(editorPath); }
        catch (Exception) { resolver = null; }

        alc.Resolving += (context, name) =>
        {
            if (string.IsNullOrEmpty(name?.Name)) return null;
            string resolved = resolver?.ResolveAssemblyToPath(name);
            if (!string.IsNullOrEmpty(resolved) && File.Exists(resolved))
                return context.LoadFromAssemblyPath(resolved);
            string beside = Path.Combine(hostDir, name.Name + ".dll");
            if (File.Exists(beside))
                return context.LoadFromAssemblyPath(beside);
            return null;
        };
    }
}
