using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Scripting.Managed.Editor
{
    internal sealed class RecentProjectEntry
    {
        [JsonPropertyName("name")]
        public string Name { get; set; } = string.Empty;

        [JsonPropertyName("path")]
        public string Path { get; set; } = string.Empty;

        [JsonPropertyName("defaultScene")]
        public string DefaultScene { get; set; } = string.Empty;

        [JsonPropertyName("lastOpenedUtc")]
        public string LastOpenedUtc { get; set; } = string.Empty;

        [JsonIgnore]
        public bool ExistsOnDisk => ProjectManagerStore.IsValidProjectDirectory(Path);
    }

    internal static class ProjectManagerStore
    {
        internal const string StorePathEnvVariable = "CASCADED_RECENT_PROJECTS_FILE";
        internal const int MaxEntries = 32;

        private static readonly string[] HandoffWhitelist =
        {
            "CASCADED_ENGINE_SDK",
            StorePathEnvVariable,
            "CASCADED_TMP_DIR",
            "CASCADED_EDITOR_AGENT",
        };

        private sealed class RecentProjectsFile
        {
            [JsonPropertyName("schemaVersion")]
            public int SchemaVersion { get; set; } = 1;

            [JsonPropertyName("projects")]
            public List<RecentProjectEntry> Projects { get; set; } = new();
        }

        private static readonly JsonSerializerOptions JsonOptions = new()
        {
            WriteIndented = true,
            PropertyNameCaseInsensitive = true,
        };

        internal static string ResolveStorePath(string pathOverride = null)
        {
            if (!string.IsNullOrWhiteSpace(pathOverride))
                return Path.GetFullPath(pathOverride.Trim());
            string env = Environment.GetEnvironmentVariable(StorePathEnvVariable);
            if (!string.IsNullOrWhiteSpace(env))
                return Path.GetFullPath(env.Trim());
            string appData = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
            if (string.IsNullOrWhiteSpace(appData))
                appData = Path.GetTempPath();
            return Path.Combine(appData, "CascadedEngine", "recent_projects.json");
        }

        internal static string NormalizeProjectPath(string projectPath)
        {
            if (string.IsNullOrWhiteSpace(projectPath)) return string.Empty;
            string full = Path.GetFullPath(projectPath.Trim());
            string root = Path.GetPathRoot(full);
            if (!string.Equals(full, root, StringComparison.OrdinalIgnoreCase))
                full = Path.TrimEndingDirectorySeparator(full);
            return full;
        }

        /// <summary>
        /// 统一工程目录合法性判定（ASSET-06 D4，与 Editor/Main.cpp、Tools/cascaded_project.py、EditorService 同口径）：
        /// 普通工程需含 CAResources/；稀疏无源工程允许缺 CAResources/，但必须同时存在 CAAssets/ 与合法的
        /// EditorProject.json 或 AssetArtifacts.json；空目录/残缺目录一律拒绝。
        /// </summary>
        internal static bool IsValidProjectDirectory(string projectDir)
        {
            if (string.IsNullOrWhiteSpace(projectDir)) return false;
            string norm;
            try { norm = NormalizeProjectPath(projectDir); }
            catch (Exception) { return false; }
            if (!Directory.Exists(norm)) return false;
            if (Directory.Exists(Path.Combine(norm, "CAResources"))) return true;
            if (!Directory.Exists(Path.Combine(norm, "CAAssets"))) return false;

            string projManifest = Path.Combine(norm, "EditorProject.json");
            if (File.Exists(projManifest) && IsValidProjectJson(projManifest))
                return true;

            string artManifest = Path.Combine(norm, Assets.AssetArtifactManifest.FileName);
            if (File.Exists(artManifest) && Assets.AssetArtifactManifest.TryLoad(norm, out _, out _, out _))
                return true;

            return false;
        }

        internal static bool IsValidProjectJson(string manifestPath)
        {
            try
            {
                using var doc = JsonDocument.Parse(File.ReadAllBytes(manifestPath));
                if (doc.RootElement.ValueKind != JsonValueKind.Object) return false;
                if (doc.RootElement.TryGetProperty("schemaVersion", out var ver) &&
                    (ver.ValueKind != JsonValueKind.Number || !ver.TryGetInt32(out int v) || v < 1 || v > 2))
                    return false;
                return true;
            }
            catch (Exception)
            {
                return false;
            }
        }

        internal static (List<RecentProjectEntry> Entries, string Warning) Load(string pathOverride = null)
        {
            try
            {
                string file = ResolveStorePath(pathOverride);
                if (!File.Exists(file))
                    return (new List<RecentProjectEntry>(), string.Empty);

                string raw = File.ReadAllText(file, Encoding.UTF8);
                var doc = JsonSerializer.Deserialize<RecentProjectsFile>(raw, JsonOptions);
                if (doc == null || doc.Projects == null)
                    return (new List<RecentProjectEntry>(), $"最近工程列表格式为空，已重置：{file}");
                return (NormalizeAndSort(doc.Projects), string.Empty);
            }
            catch (Exception ex)
            {
                return (new List<RecentProjectEntry>(), $"最近工程列表读取失败（已安全回退空列表）：{ex.Message}");
            }
        }

        internal static void Save(IReadOnlyList<RecentProjectEntry> entries, string pathOverride = null)
        {
            string file = ResolveStorePath(pathOverride);
            string dir = Path.GetDirectoryName(file);
            if (!string.IsNullOrEmpty(dir))
                Directory.CreateDirectory(dir);

            var normalized = NormalizeAndSort(entries);
            var payload = new RecentProjectsFile
            {
                SchemaVersion = 1,
                Projects = normalized,
            };
            string json = JsonSerializer.Serialize(payload, JsonOptions) + "\n";
            string tempFile = file + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                File.WriteAllText(tempFile, json, new UTF8Encoding(false));
                File.Move(tempFile, file, overwrite: true);
            }
            finally
            {
                try { if (File.Exists(tempFile)) File.Delete(tempFile); }
                catch (IOException) { }
            }
        }

        internal static List<RecentProjectEntry> RecordOpened(string projectRoot, string pathOverride = null)
        {
            string norm = NormalizeProjectPath(projectRoot);
            if (string.IsNullOrEmpty(norm))
                return Load(pathOverride).Entries;

            var (entries, _) = Load(pathOverride);
            var (name, defaultScene) = ReadProjectSummary(norm);
            var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
            entries.RemoveAll(e => string.Equals(NormalizeProjectPath(e.Path), norm, cmp));
            entries.Insert(0, new RecentProjectEntry
            {
                Name = name,
                Path = norm,
                DefaultScene = defaultScene,
                LastOpenedUtc = DateTime.UtcNow.ToString("O", CultureInfo.InvariantCulture),
            });
            var sorted = NormalizeAndSort(entries);
            Save(sorted, pathOverride);
            return sorted;
        }

        internal static List<RecentProjectEntry> Remove(string projectPath, string pathOverride = null)
        {
            string norm = NormalizeProjectPath(projectPath);
            var (entries, _) = Load(pathOverride);
            var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
            entries.RemoveAll(e => string.Equals(NormalizeProjectPath(e.Path), norm, cmp));
            Save(entries, pathOverride);
            return entries;
        }

        internal static List<RecentProjectEntry> PruneMissing(string pathOverride = null)
        {
            var (entries, _) = Load(pathOverride);
            entries.RemoveAll(e => !e.ExistsOnDisk);
            Save(entries, pathOverride);
            return entries;
        }

        internal static (string Name, string DefaultScene) ReadProjectSummary(string projectRoot)
        {
            string norm = NormalizeProjectPath(projectRoot);
            string fallbackName = Path.GetFileName(norm);
            if (string.IsNullOrWhiteSpace(fallbackName)) fallbackName = norm;
            string defaultScene = string.Empty;

            string manifestPath = Path.Combine(norm, "EditorProject.json");
            if (!File.Exists(manifestPath))
                return (fallbackName, defaultScene);

            try
            {
                using var doc = JsonDocument.Parse(File.ReadAllBytes(manifestPath));
                if (doc.RootElement.ValueKind == JsonValueKind.Object)
                {
                    if (doc.RootElement.TryGetProperty("name", out var n) && n.ValueKind == JsonValueKind.String)
                    {
                        string val = n.GetString()?.Trim();
                        if (!string.IsNullOrEmpty(val)) fallbackName = val;
                    }
                    if (doc.RootElement.TryGetProperty("defaultScene", out var s) && s.ValueKind == JsonValueKind.String)
                    {
                        defaultScene = s.GetString()?.Trim() ?? string.Empty;
                    }
                }
            }
            catch (Exception)
            {
                // Ignore malformed manifest when reading summary for recent list display.
            }
            return (fallbackName, defaultScene);
        }

        internal static Dictionary<string, string> BuildCleanHandoffEnvironment(IDictionary source = null)
        {
            source ??= Environment.GetEnvironmentVariables();
            var result = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            var whitelist = new HashSet<string>(HandoffWhitelist, StringComparer.OrdinalIgnoreCase);

            foreach (DictionaryEntry pair in source)
            {
                if (pair.Key is not string key || string.IsNullOrEmpty(key)) continue;
                string value = pair.Value as string ?? string.Empty;
                if (key.StartsWith("CASCADED_", StringComparison.OrdinalIgnoreCase))
                {
                    if (whitelist.Contains(key) && !string.IsNullOrEmpty(value))
                        result[key] = value;
                }
                else
                {
                    result[key] = value;
                }
            }
            return result;
        }

        internal static string ResolveEditorExecutablePath()
        {
            string proc = Environment.ProcessPath;
            if (!string.IsNullOrEmpty(proc) && File.Exists(proc) &&
                Path.GetFileName(proc).Equals("CascadedEditor.exe", StringComparison.OrdinalIgnoreCase))
            {
                return proc;
            }
            string asmDir = Path.GetDirectoryName(typeof(ProjectManagerStore).Assembly.Location) ?? string.Empty;
            string sibling = Path.Combine(asmDir, "CascadedEditor.exe");
            if (File.Exists(sibling)) return sibling;
            return proc ?? sibling;
        }

        internal static bool LaunchEditorForProject(string projectDir, string backend, out int childPid, out string error)
        {
            string norm = NormalizeProjectPath(projectDir);
            string bkn = string.Equals(backend, "d3d12", StringComparison.OrdinalIgnoreCase) ? "d3d12" : "vulkan";
            return LaunchEditorWithArgs(new[] { "--project", norm, "--backend", bkn }, norm, out childPid, out error);
        }

        internal static bool LaunchProjectManager(string backend, out int childPid, out string error)
        {
            string bkn = string.Equals(backend, "d3d12", StringComparison.OrdinalIgnoreCase) ? "d3d12" : "vulkan";
            string workDir = Path.GetDirectoryName(ResolveEditorExecutablePath()) ?? Environment.CurrentDirectory;
            return LaunchEditorWithArgs(new[] { "--project-manager", "--backend", bkn }, workDir, out childPid, out error);
        }

        private static bool LaunchEditorWithArgs(string[] args, string workingDir, out int childPid, out string error)
        {
            childPid = 0;
            error = string.Empty;
            string exe = ResolveEditorExecutablePath();
            if (string.IsNullOrWhiteSpace(exe) || !File.Exists(exe))
            {
                error = $"无法定位 CascadedEditor.exe：{exe}";
                return false;
            }
            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = exe,
                    WorkingDirectory = Directory.Exists(workingDir) ? workingDir : Path.GetDirectoryName(exe),
                    UseShellExecute = false,
                };
                foreach (string arg in args)
                    psi.ArgumentList.Add(arg);
                psi.Environment.Clear();
                foreach (var kv in BuildCleanHandoffEnvironment())
                    psi.Environment[kv.Key] = kv.Value;

                using var proc = Process.Start(psi);
                if (proc == null)
                {
                    error = "拉起 CascadedEditor.exe 失败（Process.Start 返回 null）";
                    return false;
                }
                childPid = proc.Id;
                return true;
            }
            catch (Exception ex)
            {
                error = $"拉起 CascadedEditor.exe 异常：{ex.Message}";
                return false;
            }
        }

        private static List<RecentProjectEntry> NormalizeAndSort(IEnumerable<RecentProjectEntry> raw)
        {
            var cmp = OperatingSystem.IsWindows() ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal;
            var map = new Dictionary<string, RecentProjectEntry>(cmp);
            foreach (var item in raw ?? Enumerable.Empty<RecentProjectEntry>())
            {
                if (item == null || string.IsNullOrWhiteSpace(item.Path)) continue;
                string norm;
                try { norm = NormalizeProjectPath(item.Path); }
                catch (Exception) { continue; }
                var clean = new RecentProjectEntry
                {
                    Name = string.IsNullOrWhiteSpace(item.Name) ? Path.GetFileName(norm) : item.Name.Trim(),
                    Path = norm,
                    DefaultScene = item.DefaultScene?.Trim() ?? string.Empty,
                    LastOpenedUtc = NormalizeTimestamp(item.LastOpenedUtc),
                };
                if (!map.TryGetValue(norm, out var existing) ||
                    CompareUtc(clean.LastOpenedUtc, existing.LastOpenedUtc) > 0)
                {
                    map[norm] = clean;
                }
            }
            return map.Values
                .OrderByDescending(e => ParseUtcOrMin(e.LastOpenedUtc))
                .ThenBy(e => e.Name, StringComparer.OrdinalIgnoreCase)
                .Take(MaxEntries)
                .ToList();
        }

        private static string NormalizeTimestamp(string raw)
        {
            if (DateTime.TryParse(raw, CultureInfo.InvariantCulture,
                DateTimeStyles.AdjustToUniversal | DateTimeStyles.AssumeUniversal, out var dt))
            {
                return dt.ToUniversalTime().ToString("O", CultureInfo.InvariantCulture);
            }
            return DateTime.UnixEpoch.ToString("O", CultureInfo.InvariantCulture);
        }

        private static DateTime ParseUtcOrMin(string raw) =>
            DateTime.TryParse(raw, CultureInfo.InvariantCulture,
                DateTimeStyles.AdjustToUniversal | DateTimeStyles.AssumeUniversal, out var dt)
                ? dt.ToUniversalTime()
                : DateTime.MinValue;

        private static int CompareUtc(string a, string b) =>
            ParseUtcOrMin(a).CompareTo(ParseUtcOrMin(b));
    }
}
