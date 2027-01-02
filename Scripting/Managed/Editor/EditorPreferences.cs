using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Editor
{
    /// <summary>
    /// ED-10 editor preference payload (schema v1). Serialization is hand-written with Utf8JsonWriter
    /// (no reflection/JsonSerializer) so field names and ordering stay stable across platforms.
    /// </summary>
    internal sealed class EditorPreferencesData
    {
        internal const int CurrentSchemaVersion = 1;
        internal const float MinCameraSpeed = 0.25f;
        internal const float MaxCameraSpeed = 20.0f;
        internal const int MinSnapPresetIndex = 0;
        internal const int MaxSnapPresetIndex = 2;
        internal const float DefaultCameraSpeed = 1.0f;

        public int SchemaVersion = CurrentSchemaVersion;
        public bool SnapEnabled;
        public int SnapPresetIndex = 1;
        public float SceneCameraSpeed = DefaultCameraSpeed;
        public bool ConsoleShowInfo = true;
        public bool ConsoleShowWarn = true;
        public bool ConsoleShowError = true;
        public bool ConsoleCollapse = true;
        public string ConsoleFilter = string.Empty;
        public bool KeepWorldOnReparent = true;
        public bool ShowSceneView = true;
        public bool ShowGameView = true;
        public bool ShowHierarchy = true;
        public bool ShowInspector = true;
        public bool ShowAssetBrowser = true;
        public bool ShowConsole = true;
        public bool DebugDrawEnabled = true;
        public bool DebugDrawShowGrid = true;
        public bool DebugDrawShowLights = true;
        public bool DebugDrawShowColliders;
        public bool DebugDrawShowCameras = true;
        public bool DebugDrawShowSkeletons;

        internal EditorPreferencesData Clone() => new()
        {
            SchemaVersion = SchemaVersion,
            SnapEnabled = SnapEnabled,
            SnapPresetIndex = SnapPresetIndex,
            SceneCameraSpeed = SceneCameraSpeed,
            ConsoleShowInfo = ConsoleShowInfo,
            ConsoleShowWarn = ConsoleShowWarn,
            ConsoleShowError = ConsoleShowError,
            ConsoleCollapse = ConsoleCollapse,
            ConsoleFilter = ConsoleFilter ?? string.Empty,
            KeepWorldOnReparent = KeepWorldOnReparent,
            ShowSceneView = ShowSceneView,
            ShowGameView = ShowGameView,
            ShowHierarchy = ShowHierarchy,
            ShowInspector = ShowInspector,
            ShowAssetBrowser = ShowAssetBrowser,
            ShowConsole = ShowConsole,
            DebugDrawEnabled = DebugDrawEnabled,
            DebugDrawShowGrid = DebugDrawShowGrid,
            DebugDrawShowLights = DebugDrawShowLights,
            DebugDrawShowColliders = DebugDrawShowColliders,
            DebugDrawShowCameras = DebugDrawShowCameras,
            DebugDrawShowSkeletons = DebugDrawShowSkeletons,
        };

        internal bool ValueEquals(EditorPreferencesData other)
        {
            if (other == null) return false;
            return SchemaVersion == other.SchemaVersion &&
                   SnapEnabled == other.SnapEnabled &&
                   SnapPresetIndex == other.SnapPresetIndex &&
                   SceneCameraSpeed.Equals(other.SceneCameraSpeed) &&
                   ConsoleShowInfo == other.ConsoleShowInfo &&
                   ConsoleShowWarn == other.ConsoleShowWarn &&
                   ConsoleShowError == other.ConsoleShowError &&
                   ConsoleCollapse == other.ConsoleCollapse &&
                   string.Equals(ConsoleFilter ?? string.Empty, other.ConsoleFilter ?? string.Empty, StringComparison.Ordinal) &&
                   KeepWorldOnReparent == other.KeepWorldOnReparent &&
                   ShowSceneView == other.ShowSceneView &&
                   ShowGameView == other.ShowGameView &&
                   ShowHierarchy == other.ShowHierarchy &&
                   ShowInspector == other.ShowInspector &&
                   ShowAssetBrowser == other.ShowAssetBrowser &&
                   ShowConsole == other.ShowConsole &&
                   DebugDrawEnabled == other.DebugDrawEnabled &&
                   DebugDrawShowGrid == other.DebugDrawShowGrid &&
                   DebugDrawShowLights == other.DebugDrawShowLights &&
                   DebugDrawShowColliders == other.DebugDrawShowColliders &&
                   DebugDrawShowCameras == other.DebugDrawShowCameras &&
                   DebugDrawShowSkeletons == other.DebugDrawShowSkeletons;
        }

        internal static float ClampCameraSpeed(float value) =>
            float.IsFinite(value) ? Math.Clamp(value, MinCameraSpeed, MaxCameraSpeed) : DefaultCameraSpeed;

        /// <summary>Clamps or resets out-of-range fields and returns a human-readable issue list (empty if clean).</summary>
        internal List<string> Sanitize()
        {
            var issues = new List<string>();
            SchemaVersion = CurrentSchemaVersion;
            if (SnapPresetIndex < MinSnapPresetIndex || SnapPresetIndex > MaxSnapPresetIndex)
            {
                issues.Add($"snapPresetIndex 越界（{SnapPresetIndex}），已裁剪至合法范围");
                SnapPresetIndex = Math.Clamp(SnapPresetIndex, MinSnapPresetIndex, MaxSnapPresetIndex);
            }
            if (!float.IsFinite(SceneCameraSpeed))
            {
                issues.Add("sceneCameraSpeed 非有限数值，已回退默认值 1.0");
                SceneCameraSpeed = DefaultCameraSpeed;
            }
            else if (SceneCameraSpeed < MinCameraSpeed || SceneCameraSpeed > MaxCameraSpeed)
            {
                issues.Add($"sceneCameraSpeed 越界（{SceneCameraSpeed.ToString("0.###", CultureInfo.InvariantCulture)}），已裁剪至 [{MinCameraSpeed}, {MaxCameraSpeed}]");
                SceneCameraSpeed = Math.Clamp(SceneCameraSpeed, MinCameraSpeed, MaxCameraSpeed);
            }
            ConsoleFilter ??= string.Empty;
            return issues;
        }
    }

    /// <summary>
    /// Project-scoped preference store backed by &lt;project&gt;/.cascaded/editor_prefs.json.
    /// Dirty-only: loading or opening without changes never writes; updates are debounced 500ms and atomically flushed.
    /// </summary>
    internal sealed class EditorPreferencesStore
    {
        internal const string NoPrefsVariable = "CASCADED_EDITOR_NO_PREFS";
        internal const int DebounceMilliseconds = 500;
        internal const string RelativePrefsPath = ".cascaded/editor_prefs.json";
        private const string TempFileName = "editor_prefs.json.tmp";

        private EditorPreferencesData persisted;
        private long lastDirtyMs;
        private readonly List<string> warnings = new();

        internal string ProjectRoot { get; }
        internal string FilePath => string.IsNullOrEmpty(ProjectRoot) ? string.Empty : Path.Combine(ProjectRoot, ".cascaded", "editor_prefs.json");
        internal EditorPreferencesData Current { get; private set; } = new();
        internal bool Dirty { get; private set; }
        internal bool Disabled { get; }
        internal string LastWarning { get; private set; } = string.Empty;
        internal string LastError { get; private set; } = string.Empty;
        internal long LastDirtyTimestampMs => lastDirtyMs;
        internal IReadOnlyList<string> LoadWarnings => warnings;

        private EditorPreferencesStore(string projectRoot, bool disabled)
        {
            ProjectRoot = projectRoot ?? string.Empty;
            Disabled = disabled;
        }

        internal static bool IsDisabledByEnvironment() =>
            string.Equals(Environment.GetEnvironmentVariable(NoPrefsVariable)?.Trim(), "1", StringComparison.Ordinal);

        internal static bool TryResolveProjectRoot(string projectRoot, out string normalized, out string error)
        {
            normalized = string.Empty;
            error = null;
            if (string.IsNullOrWhiteSpace(projectRoot))
            {
                error = "工程根目录为空";
                return false;
            }
            try
            {
                normalized = Path.TrimEndingDirectorySeparator(Path.GetFullPath(projectRoot));
            }
            catch (Exception ex)
            {
                error = "工程根目录非法：" + ex.Message;
                return false;
            }
            if (!Directory.Exists(normalized))
            {
                error = "工程根目录不存在：" + normalized;
                return false;
            }
            string leaf = Path.GetFileName(normalized);
            var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
            if (string.Equals(leaf, "CAResources", cmp) || string.Equals(leaf, "CAAssets", cmp) ||
                string.Equals(leaf, "CAAssets.shader-manifests", cmp))
            {
                error = "编辑器偏好不能写入资源目录：" + leaf;
                return false;
            }
            if (AssetArtifactPaths.HasReparsePointInPath(normalized))
            {
                error = "工程根目录不能是符号链接/Junction";
                return false;
            }
            try
            {
                string sdkRoot = GameScriptCompiler.ResolveEngineSdkRoot();
                if (!string.IsNullOrWhiteSpace(sdkRoot) &&
                    string.Equals(normalized, Path.TrimEndingDirectorySeparator(Path.GetFullPath(sdkRoot)), cmp))
                {
                    error = "编辑器偏好不能写入只读 Engine SDK 根目录";
                    return false;
                }
            }
            catch (Exception)
            {
            }
            return true;
        }

        internal static EditorPreferencesStore Open(string projectRoot)
        {
            bool disabled = IsDisabledByEnvironment();
            if (disabled)
            {
                // Isolation switch: skip both loading and writing, keep defaults in memory.
                return new EditorPreferencesStore(projectRoot ?? string.Empty, disabled: true);
            }
            if (!TryResolveProjectRoot(projectRoot, out string root, out string rootError))
            {
                var invalid = new EditorPreferencesStore(projectRoot ?? string.Empty, disabled: false);
                invalid.Current = new EditorPreferencesData();
                invalid.persisted = invalid.Current.Clone();
                invalid.RecordWarning(rootError ?? "工程根目录不可用");
                return invalid;
            }
            var store = new EditorPreferencesStore(root, disabled: false);
            store.LoadFromDisk();
            return store;
        }

        private void RecordWarning(string message)
        {
            if (string.IsNullOrWhiteSpace(message)) return;
            warnings.Add(message.Trim());
            LastWarning = string.Join("；", warnings);
        }

        private void LoadFromDisk()
        {
            var defaults = new EditorPreferencesData();
            Current = defaults;
            persisted = defaults.Clone();
            Dirty = false;
            LastWarning = string.Empty;
            warnings.Clear();
            LastError = string.Empty;

            string file = FilePath;
            if (AssetArtifactPaths.HasReparsePointBelow(ProjectRoot, ".cascaded") ||
                AssetArtifactPaths.HasReparsePointBelow(ProjectRoot, RelativePrefsPath))
            {
                RecordWarning("编辑器偏好路径包含符号链接/Junction，已回退默认值且禁止写入");
                return;
            }
            if (!File.Exists(file)) return;

            JsonDocument doc;
            try
            {
                doc = JsonDocument.Parse(File.ReadAllBytes(file));
            }
            catch (Exception ex)
            {
                RecordWarning("编辑器偏好文件损坏，已回退默认值：" + ex.Message);
                return;
            }

            using (doc)
            {
                var root = doc.RootElement;
                if (root.ValueKind != JsonValueKind.Object)
                {
                    RecordWarning("编辑器偏好文件根必须为 JSON 对象，已回退默认值");
                    return;
                }
                if (!root.TryGetProperty("schemaVersion", out var versionEl) ||
                    versionEl.ValueKind != JsonValueKind.Number ||
                    !versionEl.TryGetInt32(out int version) || version != EditorPreferencesData.CurrentSchemaVersion)
                {
                    string shown = root.TryGetProperty("schemaVersion", out var raw) ? raw.GetRawText() : "缺失";
                    RecordWarning($"编辑器偏好文件 schemaVersion 不受支持（{shown}），已回退默认值");
                    return;
                }

                var loaded = new EditorPreferencesData();
                var issues = new List<string>();
                bool ReadBool(string name, ref bool field)
                {
                    if (!root.TryGetProperty(name, out var el)) return true;
                    if (el.ValueKind == JsonValueKind.True) { field = true; return true; }
                    if (el.ValueKind == JsonValueKind.False) { field = false; return true; }
                    issues.Add($"{name} 必须为布尔值，已使用默认值");
                    return false;
                }
                ReadBool("snapEnabled", ref loaded.SnapEnabled);
                if (root.TryGetProperty("snapPresetIndex", out var presetEl))
                {
                    if (presetEl.ValueKind == JsonValueKind.Number && presetEl.TryGetInt32(out int preset))
                        loaded.SnapPresetIndex = preset;
                    else
                        issues.Add("snapPresetIndex 必须为整数，已使用默认值");
                }
                if (root.TryGetProperty("sceneCameraSpeed", out var speedEl))
                {
                    if (speedEl.ValueKind == JsonValueKind.Number && speedEl.TryGetDouble(out double speed))
                    {
                        if (!double.IsFinite(speed))
                        {
                            issues.Add("sceneCameraSpeed 非有限数值，已回退默认值 1.0");
                            loaded.SceneCameraSpeed = EditorPreferencesData.DefaultCameraSpeed;
                        }
                        else if (speed < EditorPreferencesData.MinCameraSpeed || speed > EditorPreferencesData.MaxCameraSpeed)
                        {
                            issues.Add($"sceneCameraSpeed 越界（{speed.ToString("0.###", CultureInfo.InvariantCulture)}），已裁剪至合法范围");
                            loaded.SceneCameraSpeed = (float)Math.Clamp(speed, EditorPreferencesData.MinCameraSpeed, EditorPreferencesData.MaxCameraSpeed);
                        }
                        else
                        {
                            loaded.SceneCameraSpeed = (float)speed;
                        }
                    }
                    else
                    {
                        issues.Add("sceneCameraSpeed 必须为数值，已回退默认值 1.0");
                        loaded.SceneCameraSpeed = EditorPreferencesData.DefaultCameraSpeed;
                    }
                }
                ReadBool("consoleShowInfo", ref loaded.ConsoleShowInfo);
                ReadBool("consoleShowWarn", ref loaded.ConsoleShowWarn);
                ReadBool("consoleShowError", ref loaded.ConsoleShowError);
                ReadBool("consoleCollapse", ref loaded.ConsoleCollapse);
                if (root.TryGetProperty("consoleFilter", out var filterEl))
                {
                    if (filterEl.ValueKind == JsonValueKind.String)
                        loaded.ConsoleFilter = filterEl.GetString() ?? string.Empty;
                    else
                        issues.Add("consoleFilter 必须为字符串，已使用默认值");
                }
                ReadBool("keepWorldOnReparent", ref loaded.KeepWorldOnReparent);
                ReadBool("showSceneView", ref loaded.ShowSceneView);
                ReadBool("showGameView", ref loaded.ShowGameView);
                ReadBool("showHierarchy", ref loaded.ShowHierarchy);
                ReadBool("showInspector", ref loaded.ShowInspector);
                ReadBool("showAssetBrowser", ref loaded.ShowAssetBrowser);
                ReadBool("showConsole", ref loaded.ShowConsole);
                ReadBool("debugDrawEnabled", ref loaded.DebugDrawEnabled);
                ReadBool("debugDrawShowGrid", ref loaded.DebugDrawShowGrid);
                ReadBool("debugDrawShowLights", ref loaded.DebugDrawShowLights);
                ReadBool("debugDrawShowColliders", ref loaded.DebugDrawShowColliders);
                ReadBool("debugDrawShowCameras", ref loaded.DebugDrawShowCameras);
                ReadBool("debugDrawShowSkeletons", ref loaded.DebugDrawShowSkeletons);

                // Clamp numeric fields even when type-valid but out-of-range.
                var clampIssues = loaded.Sanitize();
                foreach (string issue in clampIssues)
                {
                    if (!issues.Contains(issue)) issues.Add(issue);
                }
                // Avoid duplicate issue for speed already reported above.
                var uniqueIssues = new List<string>();
                foreach (string issue in issues)
                {
                    if (!uniqueIssues.Contains(issue)) uniqueIssues.Add(issue);
                }
                foreach (string issue in uniqueIssues) RecordWarning(issue);
                Current = loaded;
                persisted = loaded.Clone();
                Dirty = false;
            }
        }

        /// <summary>
        /// Applies a complete preference snapshot. Only actual differences from the persisted snapshot set dirty.
        /// Returns true when the snapshot changed and is pending write.
        /// </summary>
        internal bool Update(EditorPreferencesData data, long? nowMs = null)
        {
            if (Disabled) return false;
            var next = data?.Clone() ?? new EditorPreferencesData();
            next.Sanitize();
            Current = next;
            if (persisted != null && next.ValueEquals(persisted))
            {
                Dirty = false;
                return false;
            }
            Dirty = true;
            lastDirtyMs = nowMs ?? Environment.TickCount64;
            return true;
        }

        internal bool Tick(long nowMs)
        {
            if (Disabled || !Dirty) return false;
            if (nowMs < lastDirtyMs || nowMs - lastDirtyMs < DebounceMilliseconds)
                return false;
            return SaveNow(nowMs);
        }

        internal bool Flush()
        {
            if (Disabled) return false;
            if (!Dirty) return true;
            return SaveNow(Environment.TickCount64);
        }

        internal bool SaveNow(long nowMs)
        {
            LastError = string.Empty;
            if (Disabled) return false;
            if (!Dirty) return true;
            if (!TryResolveProjectRoot(ProjectRoot, out string root, out string rootError))
            {
                LastError = rootError ?? "工程根目录不可用";
                RecordWarning(LastError);
                return false;
            }
            string prefsDir = Path.Combine(root, ".cascaded");
            string target = Path.Combine(prefsDir, "editor_prefs.json");
            string temp = Path.Combine(prefsDir, TempFileName);
            if (AssetArtifactPaths.HasReparsePointBelow(root, ".cascaded") ||
                AssetArtifactPaths.HasReparsePointBelow(root, RelativePrefsPath) ||
                AssetArtifactPaths.IsReparsePoint(target) ||
                AssetArtifactPaths.IsReparsePoint(temp))
            {
                LastError = "编辑器偏好路径包含符号链接/Junction，已拒绝写入";
                RecordWarning(LastError);
                return false;
            }
            try
            {
                Directory.CreateDirectory(prefsDir);
                if (AssetArtifactPaths.HasReparsePointBelow(root, ".cascaded"))
                {
                    LastError = "编辑器偏好目录在创建后变为符号链接/Junction，已拒绝写入";
                    RecordWarning(LastError);
                    return false;
                }
                if (AssetArtifactPaths.IsReparsePoint(target) || AssetArtifactPaths.IsReparsePoint(temp))
                {
                    LastError = "编辑器偏好文件为符号链接/Junction，已拒绝写入";
                    RecordWarning(LastError);
                    return false;
                }
                byte[] bytes = Serialize(Current);
                File.WriteAllBytes(temp, bytes);
                File.Move(temp, target, overwrite: true);
                persisted = Current.Clone();
                Dirty = false;
                warnings.Clear();
                LastWarning = string.Empty;
                return true;
            }
            catch (Exception ex)
            {
                LastError = "写入编辑器偏好失败：" + ex.Message;
                RecordWarning(LastError);
                try
                {
                    if (File.Exists(temp) && !AssetArtifactPaths.IsReparsePoint(temp))
                        File.Delete(temp);
                }
                catch (Exception)
                {
                }
                return false;
            }
        }

        internal static byte[] Serialize(EditorPreferencesData data)
        {
            var value = (data ?? new EditorPreferencesData()).Clone();
            value.Sanitize();
            using var ms = new MemoryStream();
            using (var writer = new Utf8JsonWriter(ms, new JsonWriterOptions
            {
                Indented = false,
                Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
            }))
            {
                writer.WriteStartObject();
                writer.WriteNumber("schemaVersion", EditorPreferencesData.CurrentSchemaVersion);
                writer.WriteBoolean("snapEnabled", value.SnapEnabled);
                writer.WriteNumber("snapPresetIndex", value.SnapPresetIndex);
                writer.WriteNumber("sceneCameraSpeed", value.SceneCameraSpeed);
                writer.WriteBoolean("consoleShowInfo", value.ConsoleShowInfo);
                writer.WriteBoolean("consoleShowWarn", value.ConsoleShowWarn);
                writer.WriteBoolean("consoleShowError", value.ConsoleShowError);
                writer.WriteBoolean("consoleCollapse", value.ConsoleCollapse);
                writer.WriteString("consoleFilter", value.ConsoleFilter ?? string.Empty);
                writer.WriteBoolean("keepWorldOnReparent", value.KeepWorldOnReparent);
                writer.WriteBoolean("showSceneView", value.ShowSceneView);
                writer.WriteBoolean("showGameView", value.ShowGameView);
                writer.WriteBoolean("showHierarchy", value.ShowHierarchy);
                writer.WriteBoolean("showInspector", value.ShowInspector);
                writer.WriteBoolean("showAssetBrowser", value.ShowAssetBrowser);
                writer.WriteBoolean("showConsole", value.ShowConsole);
                writer.WriteBoolean("debugDrawEnabled", value.DebugDrawEnabled);
                writer.WriteBoolean("debugDrawShowGrid", value.DebugDrawShowGrid);
                writer.WriteBoolean("debugDrawShowLights", value.DebugDrawShowLights);
                writer.WriteBoolean("debugDrawShowColliders", value.DebugDrawShowColliders);
                writer.WriteBoolean("debugDrawShowCameras", value.DebugDrawShowCameras);
                writer.WriteBoolean("debugDrawShowSkeletons", value.DebugDrawShowSkeletons);
                writer.WriteEndObject();
            }
            // Pure LF canonical text: compact JSON contains no line breaks; terminate with a single '\n'.
            byte[] payload = ms.ToArray();
            byte[] result = new byte[payload.Length + 1];
            Buffer.BlockCopy(payload, 0, result, 0, payload.Length);
            result[payload.Length] = (byte)'\n';
            return result;
        }
    }
}
