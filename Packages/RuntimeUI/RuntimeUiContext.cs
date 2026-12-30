using System;
using System.Collections.Generic;
using System.IO;
using System.Security.Cryptography;
using Scripting.Managed;
using Scripting.Managed.Assets;

namespace Cascaded.RuntimeUI;

/// <summary>
/// 运行时 GUI 上下文（RmlUi + FreeType 托管包装）：
/// 管辖文档加载、热重载、中文字体回退、MVVM 数据模型、非重入事件轮询、视口输入映射与诊断日志。
/// </summary>
public sealed class RuntimeUiContext : IDisposable
{
    private sealed class WatchedDocument
    {
        public uint DocId;
        public string RelativePath;
        public readonly List<string> ExtraWatchRelativePaths = new();
        public readonly List<string> WatchedFiles = new();
        public readonly Dictionary<string, (bool Existed, DateTime WriteUtc, byte[] Hash)> FileStamps = new(StringComparer.OrdinalIgnoreCase);
    }

    private readonly object gate = new();
    private readonly Dictionary<string, RuntimeUiDataModel> models = new(StringComparer.Ordinal);
    private readonly Dictionary<uint, WatchedDocument> watchedDocs = new();
    private readonly List<string> diagnostics = new();
    private readonly string contentRoot;
    private readonly IDisposable hotReloadSub;
    private nint handle;
    private bool disposed;
    private bool lastLeftDown;
    private bool lastHovered;
    private int lastPointerX = int.MinValue;
    private int lastPointerY = int.MinValue;
    private double hotReloadAccum;

    public string Name { get; }
    public string ContentRoot => contentRoot;
    public int Width { get; private set; }
    public int Height { get; private set; }
    public float DpRatio { get; private set; }
    public bool IsDisposed => disposed;

    /// <summary>由业务层设置（例如 Esc 暂停菜单打开时置 true）以显式阻断玩法输入。</summary>
    public bool ModalOpen { get; set; }

    /// <summary>当前鼠标指针是否悬停或交互于非穿透 UI 元素上。</summary>
    public bool IsPointerOverInteractive
    {
        get
        {
            lock (gate)
            {
                if (disposed || handle == 0) return false;
                return RuntimeUiNative.ca_ui_is_pointer_over_interactive(handle) != 0;
            }
        }
    }

    /// <summary>组合判据：模态菜单开启或鼠标正在交互 UI 时为 true，提示玩法系统屏蔽角色/相机操作。</summary>
    public bool BlocksGameplayInput => ModalOpen || IsPointerOverInteractive;

    public IReadOnlyList<string> Diagnostics
    {
        get
        {
            DrainNativeDiagnostics();
            lock (gate) return diagnostics.ToArray();
        }
    }

    public unsafe RuntimeUiContext(string name, string contentRoot, int width = 1280, int height = 720, float dpRatio = 1.0f)
    {
        Name = string.IsNullOrWhiteSpace(name) ? "runtime_ui" : name;
        this.contentRoot = string.IsNullOrWhiteSpace(contentRoot) ? string.Empty : Path.GetFullPath(contentRoot);
        Width = Math.Max(1, width);
        Height = Math.Max(1, height);
        DpRatio = float.IsFinite(dpRatio) && dpRatio >= 0.25f && dpRatio <= 8.0f ? dpRatio : 1.0f;

        Span<byte> err = stackalloc byte[512];
        fixed (byte* errPtr = err)
        {
            handle = RuntimeUiNative.ca_ui_context_create(Name, this.contentRoot, Width, Height, DpRatio, errPtr, err.Length);
        }
        if (handle == 0)
            throw new InvalidOperationException($"创建 RuntimeUI 上下文失败：{RuntimeUiNative.ReadUtf8Z(err)}");
        if (!string.IsNullOrEmpty(this.contentRoot))
            hotReloadSub = AssetHotReloadHub.Subscribe(OnAssetsReloaded);
    }

    private void OnAssetsReloaded(AssetReloadEvent ev)
    {
        if (ev == null ||
            (ev.ChangedAssetPaths.Count == 0 && ev.DeletedAssetPaths.Count == 0) ||
            string.IsNullOrEmpty(contentRoot))
            return;
        List<uint> toReload = null;
        lock (gate)
        {
            if (disposed || handle == 0 || watchedDocs.Count == 0) return;
            void CollectMatches(System.Collections.Generic.IReadOnlyList<string> paths)
            {
                foreach (string rel in paths)
                {
                    if (string.IsNullOrWhiteSpace(rel)) continue;
                    if (!rel.EndsWith(".rml", StringComparison.OrdinalIgnoreCase) &&
                        !rel.EndsWith(".rcss", StringComparison.OrdinalIgnoreCase))
                        continue;
                    string normRel = rel.Replace('\\', '/').TrimStart('/');
                    string fullChanged = Path.GetFullPath(Path.Combine(contentRoot, normRel.Replace('/', Path.DirectorySeparatorChar)));
                    foreach (var doc in watchedDocs.Values)
                    {
                        bool matched = string.Equals(doc.RelativePath.Replace('\\', '/').TrimStart('/'), normRel, StringComparison.OrdinalIgnoreCase);
                        if (!matched)
                        {
                            foreach (string w in doc.WatchedFiles)
                            {
                                if (string.Equals(Path.GetFullPath(w), fullChanged, StringComparison.OrdinalIgnoreCase))
                                {
                                    matched = true;
                                    break;
                                }
                            }
                        }
                        if (matched)
                        {
                            toReload ??= new List<uint>();
                            if (!toReload.Contains(doc.DocId))
                                toReload.Add(doc.DocId);
                        }
                    }
                }
            }
            CollectMatches(ev.ChangedAssetPaths);
            CollectMatches(ev.DeletedAssetPaths);
        }
        if (toReload != null)
        {
            foreach (uint docId in toReload)
                ReloadDocument(docId);
        }
    }

    private void CheckOpen() => ObjectDisposedException.ThrowIf(disposed || handle == 0, this);

    public void SetViewport(int width, int height, float dpRatio = 1.0f)
    {
        int w = Math.Max(1, width);
        int h = Math.Max(1, height);
        float dp = float.IsFinite(dpRatio) && dpRatio >= 0.25f && dpRatio <= 8.0f ? dpRatio : DpRatio;
        lock (gate)
        {
            if (disposed || handle == 0) return;
            if (w == Width && h == Height && MathF.Abs(dp - DpRatio) <= 1e-4f) return;
            Width = w;
            Height = h;
            DpRatio = dp;
            RuntimeUiNative.ca_ui_set_viewport(handle, w, h, dp);
        }
    }

    public unsafe bool LoadFontFace(string path, bool fallbackFace = false, bool allowExternalPath = false)
    {
        if (string.IsNullOrWhiteSpace(path)) return false;
        lock (gate)
        {
            CheckOpen();
            Span<byte> err = stackalloc byte[512];
            int rc;
            fixed (byte* errPtr = err)
            {
                rc = RuntimeUiNative.ca_ui_load_font_face(handle, path, fallbackFace ? 1 : 0, allowExternalPath ? 1 : 0, errPtr, err.Length);
            }
            if (rc != 0)
            {
                RecordDiagnostic($"[Font] {RuntimeUiNative.ReadUtf8Z(err)}");
                return false;
            }
            return true;
        }
    }

    /// <summary>按需加载 Windows 系统默认 CJK / 西文字体作为回退，避免随仓提交大体积字体文件。</summary>
    public bool TryLoadDefaultSystemFonts()
    {
        if (!OperatingSystem.IsWindows()) return false;
        string fontsDir = Environment.GetFolderPath(Environment.SpecialFolder.Fonts);
        if (string.IsNullOrWhiteSpace(fontsDir) || !Directory.Exists(fontsDir)) return false;
        string[] candidates = { "msyh.ttc", "simhei.ttf", "segoeui.ttf", "arial.ttf" };
        bool anyLoaded = false;
        foreach (string file in candidates)
        {
            string full = Path.Combine(fontsDir, file);
            if (!File.Exists(full)) continue;
            if (LoadFontFace(full, fallbackFace: true, allowExternalPath: true))
                anyLoaded = true;
            // First CJK face (msyh/simhei) covers both Latin and CJK; keep one fallback at most.
            if (anyLoaded && (file.Equals("msyh.ttc", StringComparison.OrdinalIgnoreCase) ||
                              file.Equals("simhei.ttf", StringComparison.OrdinalIgnoreCase)))
                break;
        }
        return anyLoaded;
    }

    public unsafe RuntimeUiDataModel CreateDataModel(string modelName)
    {
        if (string.IsNullOrWhiteSpace(modelName))
            throw new ArgumentException("数据模型名不能为空。", nameof(modelName));
        lock (gate)
        {
            CheckOpen();
            if (models.ContainsKey(modelName))
                throw new InvalidOperationException($"重复创建 UI 数据模型：{modelName}");
            Span<byte> err = stackalloc byte[512];
            int rc;
            fixed (byte* errPtr = err)
            {
                rc = RuntimeUiNative.ca_ui_model_begin(handle, modelName, errPtr, err.Length);
            }
            if (rc != 0)
                throw new InvalidOperationException($"创建 UI 数据模型 '{modelName}' 失败：{RuntimeUiNative.ReadUtf8Z(err)}");
            var model = new RuntimeUiDataModel(this, modelName);
            models[modelName] = model;
            return model;
        }
    }

    internal void BindModelFloat(string model, string varName, float value)
    {
        lock (gate)
        {
            CheckOpen();
            if (RuntimeUiNative.ca_ui_model_bind_float(handle, model, varName, value) != 0)
                throw new InvalidOperationException($"绑定 float 变量失败：{model}.{varName}");
        }
    }

    internal void BindModelInt(string model, string varName, int value)
    {
        lock (gate)
        {
            CheckOpen();
            if (RuntimeUiNative.ca_ui_model_bind_int(handle, model, varName, value) != 0)
                throw new InvalidOperationException($"绑定 int 变量失败：{model}.{varName}");
        }
    }

    internal void BindModelBool(string model, string varName, bool value)
    {
        lock (gate)
        {
            CheckOpen();
            if (RuntimeUiNative.ca_ui_model_bind_bool(handle, model, varName, value ? 1 : 0) != 0)
                throw new InvalidOperationException($"绑定 bool 变量失败：{model}.{varName}");
        }
    }

    internal void BindModelString(string model, string varName, string value)
    {
        lock (gate)
        {
            CheckOpen();
            if (RuntimeUiNative.ca_ui_model_bind_string(handle, model, varName, value) != 0)
                throw new InvalidOperationException($"绑定 string 变量失败：{model}.{varName}");
        }
    }

    internal void BindModelEvent(string model, string eventName)
    {
        lock (gate)
        {
            CheckOpen();
            if (RuntimeUiNative.ca_ui_model_bind_event(handle, model, eventName) != 0)
                throw new InvalidOperationException($"绑定动作事件失败：{model}.{eventName}");
        }
    }

    internal void SealModel(string model)
    {
        lock (gate)
        {
            CheckOpen();
            if (RuntimeUiNative.ca_ui_model_seal(handle, model) != 0)
                throw new InvalidOperationException($"封印数据模型失败：{model}");
        }
    }

    internal void SetModelFloat(string model, string varName, float value)
    {
        lock (gate) { if (!disposed && handle != 0) RuntimeUiNative.ca_ui_model_set_float(handle, model, varName, value); }
    }

    internal void SetModelInt(string model, string varName, int value)
    {
        lock (gate) { if (!disposed && handle != 0) RuntimeUiNative.ca_ui_model_set_int(handle, model, varName, value); }
    }

    internal void SetModelBool(string model, string varName, bool value)
    {
        lock (gate) { if (!disposed && handle != 0) RuntimeUiNative.ca_ui_model_set_bool(handle, model, varName, value ? 1 : 0); }
    }

    internal void SetModelString(string model, string varName, string value)
    {
        lock (gate) { if (!disposed && handle != 0) RuntimeUiNative.ca_ui_model_set_string(handle, model, varName, value); }
    }

    internal float GetModelFloat(string model, string varName)
    {
        lock (gate)
        {
            CheckOpen();
            return RuntimeUiNative.ca_ui_model_get_float(handle, model, varName, out float v) == 0 ? v : 0f;
        }
    }

    internal int GetModelInt(string model, string varName)
    {
        lock (gate)
        {
            CheckOpen();
            return RuntimeUiNative.ca_ui_model_get_int(handle, model, varName, out int v) == 0 ? v : 0;
        }
    }

    internal bool GetModelBool(string model, string varName)
    {
        lock (gate)
        {
            CheckOpen();
            return RuntimeUiNative.ca_ui_model_get_bool(handle, model, varName, out int v) == 0 && v != 0;
        }
    }

    internal unsafe string GetModelString(string model, string varName)
    {
        lock (gate)
        {
            CheckOpen();
            Span<byte> buf = stackalloc byte[512];
            fixed (byte* ptr = buf)
            {
                return RuntimeUiNative.ca_ui_model_get_string(handle, model, varName, ptr, buf.Length) == 0
                    ? RuntimeUiNative.ReadUtf8Z(buf)
                    : string.Empty;
            }
        }
    }

    public unsafe uint LoadDocument(string relativePath, bool showImmediately = true, params string[] extraWatchRelativePaths)
    {
        if (string.IsNullOrWhiteSpace(relativePath))
            throw new ArgumentException("RML 文档相对路径不能为空。", nameof(relativePath));
        lock (gate)
        {
            CheckOpen();
            Span<byte> err = stackalloc byte[512];
            uint docId;
            fixed (byte* errPtr = err)
            {
                docId = RuntimeUiNative.ca_ui_load_document(handle, relativePath, showImmediately ? 1 : 0, errPtr, err.Length);
            }
            DrainNativeDiagnosticsLocked();
            if (docId == 0)
                throw new InvalidDataException($"加载 RML 文档失败：{relativePath}（{RuntimeUiNative.ReadUtf8Z(err)}）");

            var watched = new WatchedDocument { DocId = docId, RelativePath = relativePath };
            if (extraWatchRelativePaths != null)
            {
                foreach (string extra in extraWatchRelativePaths)
                {
                    if (!string.IsNullOrWhiteSpace(extra))
                        watched.ExtraWatchRelativePaths.Add(extra);
                }
            }
            RebuildWatchedFiles(watched);
            watchedDocs[docId] = watched;
            return docId;
        }
    }

    public unsafe uint LoadDocumentFromMemory(string rmlMarkup, bool showImmediately = true)
    {
        if (string.IsNullOrWhiteSpace(rmlMarkup))
            throw new ArgumentException("RML 文本不能为空。", nameof(rmlMarkup));
        lock (gate)
        {
            CheckOpen();
            Span<byte> err = stackalloc byte[512];
            uint docId;
            fixed (byte* errPtr = err)
            {
                docId = RuntimeUiNative.ca_ui_load_document_memory(handle, rmlMarkup, showImmediately ? 1 : 0, errPtr, err.Length);
            }
            DrainNativeDiagnosticsLocked();
            if (docId == 0)
                throw new InvalidDataException($"解析内存 RML 文档失败：{RuntimeUiNative.ReadUtf8Z(err)}");
            return docId;
        }
    }

    public unsafe bool ReloadDocument(uint docId)
    {
        if (docId == 0) return false;
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            Span<byte> err = stackalloc byte[512];
            int rc;
            fixed (byte* errPtr = err)
            {
                rc = RuntimeUiNative.ca_ui_reload_document(handle, docId, errPtr, err.Length);
            }
            DrainNativeDiagnosticsLocked();
            if (rc != 0)
            {
                RecordDiagnostic($"[HotReload] {RuntimeUiNative.ReadUtf8Z(err)}");
                return false;
            }
            if (watchedDocs.TryGetValue(docId, out var watched))
                RebuildWatchedFiles(watched);
            return true;
        }
    }

    public void SetDocumentVisible(uint docId, bool visible)
    {
        lock (gate) { if (!disposed && handle != 0 && docId != 0) RuntimeUiNative.ca_ui_set_document_visible(handle, docId, visible ? 1 : 0); }
    }

    public void UnloadDocument(uint docId)
    {
        lock (gate)
        {
            if (disposed || handle == 0 || docId == 0) return;
            RuntimeUiNative.ca_ui_unload_document(handle, docId);
            watchedDocs.Remove(docId);
        }
    }

    /// <summary>检查磁盘上已加载的 .rml / .rcss 文件是否变化并自动热重载，返回本次重载的文档数。</summary>
    public int PollHotReload(double deltaSeconds = 0.0, double pollIntervalSeconds = 0.25)
    {
        if (string.IsNullOrEmpty(contentRoot)) return 0;
        if (pollIntervalSeconds > 0.0 && deltaSeconds > 0.0)
        {
            hotReloadAccum += deltaSeconds;
            if (hotReloadAccum < pollIntervalSeconds) return 0;
            hotReloadAccum = 0.0;
        }

        List<uint> toReload = null;
        lock (gate)
        {
            if (disposed || handle == 0 || watchedDocs.Count == 0) return 0;
            foreach (var doc in watchedDocs.Values)
            {
                bool changed = false;
                foreach (string fullPath in doc.WatchedFiles)
                {
                    bool exists = File.Exists(fullPath);
                    doc.FileStamps.TryGetValue(fullPath, out var prev);
                    if (!exists)
                    {
                        if (prev.Existed)
                        {
                            doc.FileStamps[fullPath] = (false, default, null);
                            changed = true;
                        }
                        continue;
                    }
                    DateTime writeUtc = File.GetLastWriteTimeUtc(fullPath);
                    if (prev.Existed && prev.WriteUtc == writeUtc)
                        continue;
                    try
                    {
                        byte[] bytes = File.ReadAllBytes(fullPath);
                        byte[] hash = SHA256.HashData(bytes);
                        bool hashDiff = !prev.Existed || prev.Hash == null || !prev.Hash.AsSpan().SequenceEqual(hash);
                        doc.FileStamps[fullPath] = (true, writeUtc, hash);
                        if (hashDiff) changed = true;
                    }
                    catch (IOException)
                    {
                        // File may be mid-save; retry on next poll.
                    }
                }
                if (changed) (toReload ??= new()).Add(doc.DocId);
            }
        }

        int reloaded = 0;
        if (toReload != null)
        {
            foreach (uint docId in toReload)
            {
                if (ReloadDocument(docId)) ++reloaded;
            }
        }
        return reloaded;
    }

    private void RebuildWatchedFiles(WatchedDocument doc)
    {
        doc.WatchedFiles.Clear();
        RegisterWatchFile(doc, doc.RelativePath);
        foreach (string extra in doc.ExtraWatchRelativePaths)
            RegisterWatchFile(doc, extra);
        DiscoverLinkedStylesheets(doc, doc.RelativePath);
    }

    private static bool IsStrictlyInsideRoot(string rootFull, string candidateFull)
    {
        if (string.IsNullOrEmpty(rootFull) || string.IsNullOrEmpty(candidateFull)) return false;
        string rel = Path.GetRelativePath(rootFull, candidateFull);
        if (string.IsNullOrEmpty(rel) || Path.IsPathRooted(rel)) return false;
        if (rel == ".." ||
            rel.StartsWith(".." + Path.DirectorySeparatorChar, StringComparison.Ordinal) ||
            rel.StartsWith(".." + Path.AltDirectorySeparatorChar, StringComparison.Ordinal))
            return false;
        return true;
    }

    private void RegisterWatchFile(WatchedDocument doc, string relativePath)
    {
        if (string.IsNullOrEmpty(contentRoot) || string.IsNullOrWhiteSpace(relativePath)) return;
        string full = Path.GetFullPath(Path.Combine(contentRoot, relativePath.Replace('/', Path.DirectorySeparatorChar)));
        if (!IsStrictlyInsideRoot(contentRoot, full)) return;
        if (!doc.WatchedFiles.Contains(full))
        {
            doc.WatchedFiles.Add(full);
            if (File.Exists(full))
            {
                try
                {
                    byte[] hash = SHA256.HashData(File.ReadAllBytes(full));
                    doc.FileStamps[full] = (true, File.GetLastWriteTimeUtc(full), hash);
                }
                catch (IOException) { }
            }
            else
            {
                doc.FileStamps[full] = (false, default, null);
            }
        }
    }

    private void DiscoverLinkedStylesheets(WatchedDocument doc, string rmlRelPath)
    {
        if (string.IsNullOrEmpty(contentRoot)) return;
        string full = Path.GetFullPath(Path.Combine(contentRoot, rmlRelPath.Replace('/', Path.DirectorySeparatorChar)));
        if (!IsStrictlyInsideRoot(contentRoot, full) || !File.Exists(full)) return;
        try
        {
            string text = File.ReadAllText(full);
            string baseDir = Path.GetDirectoryName(rmlRelPath.Replace('\\', '/')) ?? string.Empty;
            foreach (char quote in new[] { '"', '\'' })
            {
                string marker = "href=" + quote;
                int idx = 0;
                while ((idx = text.IndexOf(marker, idx, StringComparison.OrdinalIgnoreCase)) >= 0)
                {
                    idx += marker.Length;
                    int end = text.IndexOf(quote, idx);
                    if (end < 0) break;
                    string href = text.Substring(idx, end - idx).Trim();
                    if (href.EndsWith(".rcss", StringComparison.OrdinalIgnoreCase))
                    {
                        string rel = string.IsNullOrEmpty(baseDir) ? href : baseDir + "/" + href;
                        RegisterWatchFile(doc, rel);
                    }
                    idx = end + 1;
                }
            }
        }
        catch (IOException) { }
    }

    // ---- Input injection & ViewportNavigation adapter ----

    public bool SendMouseMove(int x, int y, int modifiers = 0)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            return RuntimeUiNative.ca_ui_mouse_move(handle, x, y, modifiers) != 0;
        }
    }

    public void SendMouseLeave()
    {
        lock (gate) { if (!disposed && handle != 0) RuntimeUiNative.ca_ui_mouse_leave(handle); }
    }

    public bool SendMouseButton(int buttonIndex, bool down, int modifiers = 0)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            return RuntimeUiNative.ca_ui_mouse_button(handle, buttonIndex, down ? 1 : 0, modifiers) != 0;
        }
    }

    public bool SendMouseWheel(float deltaY, int modifiers = 0)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            return RuntimeUiNative.ca_ui_mouse_wheel(handle, deltaY, modifiers) != 0;
        }
    }

    public bool SendKey(RuntimeUiKey key, bool down, int modifiers = 0)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            return RuntimeUiNative.ca_ui_key(handle, (int)key, down ? 1 : 0, modifiers) != 0;
        }
    }

    public bool SendTextInput(uint unicodeCodepoint)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            return RuntimeUiNative.ca_ui_text_input(handle, unicodeCodepoint) != 0;
        }
    }

    /// <summary>
    /// 消费来自 ViewportFrame.Navigation（Game 视口）的指针、按键与滚轮输入。
    /// 返回本次是否有 Esc（CancelPressed）触发。
    /// </summary>
    public bool FeedViewportNavigation(in ViewportNavigation nav)
    {
        if (disposed || handle == 0) return false;

        bool hovered = nav.Hovered;
        if (hovered || nav.LeftDown || nav.LeftPressed || nav.LeftReleased)
        {
            int px = (int)MathF.Round(nav.PointerX);
            int py = (int)MathF.Round(nav.PointerY);
            if (px != lastPointerX || py != lastPointerY || !lastHovered)
            {
                SendMouseMove(px, py);
                lastPointerX = px;
                lastPointerY = py;
            }
            lastHovered = true;
        }
        else if (lastHovered)
        {
            SendMouseLeave();
            lastHovered = false;
            lastPointerX = int.MinValue;
            lastPointerY = int.MinValue;
        }

        if (nav.LeftPressed && !lastLeftDown)
        {
            SendMouseButton(0, true);
            lastLeftDown = true;
        }
        // Independent check (not else-if) so fast single-frame press+release clicks always deliver mouse-up.
        if ((nav.LeftReleased || !nav.LeftDown) && lastLeftDown)
        {
            SendMouseButton(0, false);
            lastLeftDown = false;
        }

        if (MathF.Abs(nav.Wheel) > 1e-4f && hovered)
            SendMouseWheel(nav.Wheel);

        if (nav.CancelPressed)
        {
            SendKey(RuntimeUiKey.Escape, true);
            SendKey(RuntimeUiKey.Escape, false);
            return true;
        }
        return false;
    }

    public unsafe void Update(double deltaSeconds)
    {
        List<(RuntimeUiEventKind Kind, RuntimeUiVarType VarType, string Model, string Name, float F, int I, bool B, string S)> dispatched = null;

        lock (gate)
        {
            if (disposed || handle == 0) return;
            RuntimeUiNative.ca_ui_update(handle, deltaSeconds);
            DrainNativeDiagnosticsLocked();

            NativeUiEvent* buf = stackalloc NativeUiEvent[32];
            while (true)
            {
                uint n = RuntimeUiNative.ca_ui_poll_events(handle, buf, 32);
                if (n == 0) break;
                dispatched ??= new((int)n);
                for (uint i = 0; i < n; ++i)
                {
                    var e = buf[i];
                    string m = RuntimeUiNative.ReadFixedUtf8Z(e.ModelName, 64);
                    string nm = RuntimeUiNative.ReadFixedUtf8Z(e.Name, 64);
                    string sv = RuntimeUiNative.ReadFixedUtf8Z(e.StrValue, 256);
                    dispatched.Add(((RuntimeUiEventKind)e.Kind, (RuntimeUiVarType)e.VarType, m, nm, e.FloatValue, e.IntValue, e.BoolValue != 0, sv));
                }
            }
        }

        // Dispatch managed callbacks OUTSIDE lock (gate) so handlers may safely mutate UI state without deadlock!
        // Ensure all queued events execute AND post-dispatch flush runs even if an individual handler throws.
        if (dispatched != null && dispatched.Count > 0)
        {
            List<Exception> handlerErrors = null;
            try
            {
                foreach (var ev in dispatched)
                {
                    RuntimeUiDataModel model;
                    lock (gate) models.TryGetValue(ev.Model, out model);
                    if (model == null) continue;
                    try
                    {
                        if (ev.Kind == RuntimeUiEventKind.Action)
                            model.DispatchAction(ev.Name, ev.S);
                        else if (ev.Kind == RuntimeUiEventKind.VarChanged)
                            model.DispatchVarChanged(ev.VarType, ev.Name, ev.F, ev.I, ev.B, ev.S);
                    }
                    catch (Exception ex)
                    {
                        (handlerErrors ??= new()).Add(ex);
                    }
                }
            }
            finally
            {
                // Flush any data-model mutations made by event handlers immediately so clicks/sliders render with 0-frame lag.
                lock (gate)
                {
                    if (!disposed && handle != 0)
                    {
                        RuntimeUiNative.ca_ui_update(handle, 0.0);
                        DrainNativeDiagnosticsLocked();
                    }
                }
            }
            if (handlerErrors != null)
            {
                if (handlerErrors.Count == 1)
                    System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(handlerErrors[0]).Throw();
                throw new AggregateException(handlerErrors);
            }
        }
    }

    internal unsafe bool TryRenderNative(Action<NativeUiFrameData> consumer)
    {
        lock (gate)
        {
            if (disposed || handle == 0) return false;
            int rc = RuntimeUiNative.ca_ui_render(handle, out var frameData);
            DrainNativeDiagnosticsLocked();
            if (rc != 0) return false;
            consumer(frameData);
            return true;
        }
    }

    public RuntimeUiStats GetStats()
    {
        lock (gate)
        {
            if (disposed || handle == 0) return default;
            RuntimeUiNative.ca_ui_get_stats(handle, out var st);
            return st;
        }
    }

    public void DrainNativeDiagnostics()
    {
        lock (gate) DrainNativeDiagnosticsLocked();
    }

    private unsafe void DrainNativeDiagnosticsLocked()
    {
        if (disposed || handle == 0) return;
        Span<byte> buf = stackalloc byte[512];
        fixed (byte* ptr = buf)
        {
            while (RuntimeUiNative.ca_ui_pop_diagnostic(handle, ptr, buf.Length) != 0)
                RecordDiagnostic(RuntimeUiNative.ReadUtf8Z(buf));
        }
    }

    private void RecordDiagnostic(string message)
    {
        if (string.IsNullOrEmpty(message)) return;
        if (diagnostics.Count >= 128) diagnostics.RemoveAt(0);
        diagnostics.Add(message);
    }

    public void Dispose()
    {
        hotReloadSub?.Dispose();
        lock (gate)
        {
            if (disposed) return;
            disposed = true;
            if (handle != 0)
            {
                RuntimeUiNative.ca_ui_context_destroy(handle);
                handle = 0;
            }
            models.Clear();
            watchedDocs.Clear();
        }
    }
}
