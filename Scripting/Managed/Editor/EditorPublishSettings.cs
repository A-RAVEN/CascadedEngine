using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Editor
{
    /// <summary>
    /// PKG-02 纯托管工程发布配置模型：
    /// 负责 EditorProject.json 可选 "publish" 节的加载、安全校验、保留既有键的原子写回，
    /// 以及向 Tools/export_standalone.py 组装完整 CLI 参数列表（零 C++ 绑定耦合）。
    /// 校验规则与 Python 端 export_standalone.py 保持一致。
    /// </summary>
    internal sealed class EditorPublishSettings
    {
        internal const int MinWindowWidth = 320;
        internal const int MaxWindowWidth = 7680;
        internal const int MinWindowHeight = 240;
        internal const int MaxWindowHeight = 4320;
        internal static readonly string[] AllowedBackends = { "vulkan", "d3d12", "all" };
        internal static readonly string[] AllowedProfiles = { "release", "development" };
        private static readonly string[] ForbiddenEditorSubstrings =
        {
            "cascadededitor", "scripting.editor", "cefwebview", "libcef", "imgui",
            "webview2", "editorshaders", "gpubackendtester", "shaderlibrarycompiler",
            "shadercompilerslang", "slang-compiler", "slang-glslang", "libclang", "codegen",
        };
        private static readonly HashSet<string> CoreProtectedAssemblies = new(StringComparer.OrdinalIgnoreCase)
        {
            "Scripting.Managed", "GameScripts",
        };
        private static readonly HashSet<string> CoreProtectedNativeModules = new(StringComparer.OrdinalIgnoreCase)
        {
            "CascadedPlayer", "ThreadManager", "WindowSystem", "IOManager_FS",
            "CAGeneralReourceSystem", "CSharpHost", "VulkanRenderBackend",
            "D3D12RenderBackend", "ProfilerRuntime",
        };
        private static readonly HashSet<string> DiagnosticOnlyModules = new(StringComparer.OrdinalIgnoreCase)
        {
            "Profiler_Builtin",
        };
        private static readonly HashSet<string> ProtectedOutputNames = new(StringComparer.OrdinalIgnoreCase)
        {
            "CAResources", "CAAssets", "CAAssets.shader-manifests", "Scripting", "obj", "bin", ".cascaded",
        };

        public string Title { get; set; } = string.Empty;
        public string DefaultScene { get; set; } = string.Empty;
        public List<string> IncludedScenes { get; set; } = new();
        public List<string> AlwaysInclude { get; set; } = new();
        public string Backends { get; set; } = "all";
        public string DefaultBackend { get; set; } = "vulkan";
        public int WindowWidth { get; set; } = 1280;
        public int WindowHeight { get; set; } = 720;
        public bool Fullscreen { get; set; }
        public string OutputDir { get; set; } = string.Empty;
        public bool PruneAssets { get; set; }
        public string Profile { get; set; } = "release";
        public List<string> ExcludeAssemblies { get; set; } = new();
        public List<string> IncludeModules { get; set; } = new();
        public List<string> ExcludeModules { get; set; } = new();

        /// <summary>加载 EditorProject.json 的 "publish" 节；文件缺失时返回默认值（error 为空）。</summary>
        internal static EditorPublishSettings Load(string projectRoot, out string error)
        {
            error = string.Empty;
            var settings = new EditorPublishSettings();
            if (string.IsNullOrWhiteSpace(projectRoot))
            {
                error = "工程根目录为空";
                return settings;
            }
            string rootFull;
            try { rootFull = NormalizeProjectPath(projectRoot); }
            catch (Exception ex) { error = "工程根目录非法：" + ex.Message; return settings; }
            string fallbackName = Path.GetFileName(Path.TrimEndingDirectorySeparator(rootFull));
            if (string.IsNullOrWhiteSpace(fallbackName)) fallbackName = rootFull;
            settings.Title = fallbackName;
            settings.OutputDir = "Export/" + fallbackName;

            string manifestPath = Path.Combine(rootFull, "EditorProject.json");
            if (!File.Exists(manifestPath)) return settings;
            if (AssetArtifactPaths.HasReparsePointBelow(rootFull, "EditorProject.json"))
            {
                error = "EditorProject.json 不能是符号链接/重解析点";
                return settings;
            }
            JsonDocument doc;
            try { doc = JsonDocument.Parse(File.ReadAllBytes(manifestPath)); }
            catch (Exception ex) { error = "EditorProject.json 不是合法 JSON：" + ex.Message; return settings; }

            using (doc)
            {
                var root = doc.RootElement;
                if (root.ValueKind != JsonValueKind.Object)
                {
                    error = "EditorProject.json 根必须为 JSON 对象";
                    return settings;
                }
                if (root.TryGetProperty("name", out var nameEl) && nameEl.ValueKind == JsonValueKind.String)
                {
                    string name = nameEl.GetString()?.Trim();
                    if (!string.IsNullOrEmpty(name)) settings.Title = name;
                }
                if (root.TryGetProperty("defaultScene", out var sceneEl) && sceneEl.ValueKind == JsonValueKind.String)
                    settings.DefaultScene = sceneEl.GetString()?.Trim() ?? string.Empty;
                if (!root.TryGetProperty("publish", out var publishEl)) return settings;
                if (publishEl.ValueKind != JsonValueKind.Object)
                {
                    error = "EditorProject.json 的 publish 节必须为 JSON 对象";
                    return settings;
                }
                var errors = new List<string>();
                foreach (var prop in publishEl.EnumerateObject())
                {
                    switch (prop.Name)
                    {
                        case "title":
                            if (prop.Value.ValueKind == JsonValueKind.String)
                            {
                                string text = prop.Value.GetString()?.Trim() ?? string.Empty;
                                if (text.Length > 0) settings.Title = text;
                            }
                            else errors.Add("publish.title 必须为字符串");
                            break;
                        case "defaultScene":
                            if (prop.Value.ValueKind == JsonValueKind.String)
                                settings.DefaultScene = prop.Value.GetString()?.Trim() ?? string.Empty;
                            else errors.Add("publish.defaultScene 必须为字符串");
                            break;
                        case "includedScenes":
                            if (TryReadStringArray(prop.Value, errors, "publish.includedScenes", out var included))
                                settings.IncludedScenes = included;
                            break;
                        case "alwaysInclude":
                            if (TryReadStringArray(prop.Value, errors, "publish.alwaysInclude", out var always))
                                settings.AlwaysInclude = always;
                            break;
                        case "backends":
                            if (prop.Value.ValueKind == JsonValueKind.String)
                                settings.Backends = prop.Value.GetString()?.Trim() ?? string.Empty;
                            else errors.Add("publish.backends 必须为字符串");
                            break;
                        case "defaultBackend":
                            if (prop.Value.ValueKind == JsonValueKind.String)
                                settings.DefaultBackend = prop.Value.GetString()?.Trim() ?? string.Empty;
                            else errors.Add("publish.defaultBackend 必须为字符串");
                            break;
                        case "windowWidth":
                            if (TryReadInt(prop.Value, out int width)) settings.WindowWidth = width;
                            else errors.Add("publish.windowWidth 必须为整数");
                            break;
                        case "windowHeight":
                            if (TryReadInt(prop.Value, out int height)) settings.WindowHeight = height;
                            else errors.Add("publish.windowHeight 必须为整数");
                            break;
                        case "fullscreen":
                            if (prop.Value.ValueKind == JsonValueKind.True || prop.Value.ValueKind == JsonValueKind.False)
                                settings.Fullscreen = prop.Value.GetBoolean();
                            else errors.Add("publish.fullscreen 必须为 JSON 布尔");
                            break;
                        case "pruneAssets":
                            if (prop.Value.ValueKind == JsonValueKind.True || prop.Value.ValueKind == JsonValueKind.False)
                                settings.PruneAssets = prop.Value.GetBoolean();
                            else errors.Add("publish.pruneAssets 必须为 JSON 布尔");
                            break;
                        case "outputDir":
                            if (prop.Value.ValueKind == JsonValueKind.String)
                                settings.OutputDir = prop.Value.GetString()?.Trim() ?? string.Empty;
                            else errors.Add("publish.outputDir 必须为字符串");
                            break;
                        case "profile":
                            if (prop.Value.ValueKind == JsonValueKind.String)
                                settings.Profile = prop.Value.GetString()?.Trim() ?? string.Empty;
                            else errors.Add("publish.profile 必须为字符串");
                            break;
                        case "excludeAssemblies":
                            if (TryReadStringArray(prop.Value, errors, "publish.excludeAssemblies", out var exclAsm))
                                settings.ExcludeAssemblies = exclAsm;
                            break;
                        case "includeModules":
                            if (TryReadStringArray(prop.Value, errors, "publish.includeModules", out var inclMod))
                                settings.IncludeModules = inclMod;
                            break;
                        case "excludeModules":
                            if (TryReadStringArray(prop.Value, errors, "publish.excludeModules", out var exclMod))
                                settings.ExcludeModules = exclMod;
                            break;
                        default:
                            break; // unknown keys are preserved on save
                    }
                }
                if (!publishEl.TryGetProperty("defaultBackend", out _) && settings.Backends is "vulkan" or "d3d12")
                    settings.DefaultBackend = settings.Backends;
                if (errors.Count > 0) error = string.Join("\n", errors);
            }
            return settings;
        }

        /// <summary>校验当前发布设置；返回 null/空串表示合法，否则返回逐行诊断。</summary>
        internal string Validate(string projectRoot)
        {
            var errors = new List<string>();
            if (string.IsNullOrWhiteSpace(projectRoot)) return "工程根目录为空";
            string rootFull;
            try { rootFull = NormalizeProjectPath(projectRoot); }
            catch (Exception ex) { return "工程根目录非法：" + ex.Message; }
            if (!Directory.Exists(rootFull)) return "工程根目录不存在：" + rootFull;
            if (AssetArtifactPaths.HasReparsePointInPath(Path.Combine(rootFull, "EditorProject.json")))
                errors.Add("EditorProject.json 不能是符号链接/重解析点");

            string assetsRoot = Path.Combine(rootFull, "CAAssets");
            bool hasAssetsRoot = Directory.Exists(assetsRoot);
            if (!hasAssetsRoot) errors.Add("工程缺少 CAAssets/ 运行资产根目录");

            if (!string.IsNullOrEmpty(Title) && Title.Any(ch => ch < 0x20 || ch == 0x7F))
                errors.Add("窗口标题不能包含控制字符");

            string backends = Backends ?? string.Empty;
            if (Array.IndexOf(AllowedBackends, backends) < 0)
                errors.Add($"backends 必须为 vulkan、d3d12 或 all（当前 '{Backends}'）");
            string defaultBackend = DefaultBackend ?? string.Empty;
            if (defaultBackend != "vulkan" && defaultBackend != "d3d12")
                errors.Add($"defaultBackend 必须为 vulkan 或 d3d12（当前 '{DefaultBackend}'）");
            else if ((backends == "vulkan" || backends == "d3d12") && defaultBackend != backends)
                errors.Add($"defaultBackend '{defaultBackend}' 不属于 backends '{backends}'");
            if (WindowWidth < MinWindowWidth || WindowWidth > MaxWindowWidth)
                errors.Add($"windowWidth 超出范围 [320, 7680]：{WindowWidth}");
            if (WindowHeight < MinWindowHeight || WindowHeight > MaxWindowHeight)
                errors.Add($"windowHeight 超出范围 [240, 4320]：{WindowHeight}");

            if (hasAssetsRoot)
            {
                string scene = (DefaultScene ?? string.Empty).Trim();
                if (scene.Length == 0)
                {
                    if (PruneAssets) errors.Add("启用引用闭包裁剪时 defaultScene 不能为空");
                }
                else
                {
                    ValidateAssetPath(assetsRoot, scene, "defaultScene", requireScene: true, allowDirPrefix: false, errors);
                }
                foreach (string item in IncludedScenes ?? new List<string>())
                    ValidateAssetPath(assetsRoot, item, "includedScenes", requireScene: true, allowDirPrefix: false, errors);
                foreach (string item in AlwaysInclude ?? new List<string>())
                    ValidateAssetPath(assetsRoot, item, "alwaysInclude", requireScene: false, allowDirPrefix: true, errors);
            }

            ValidateOutputDir(rootFull, OutputDir, errors);
            ValidateAssemblyAndModuleRules(rootFull, errors);
            return errors.Count == 0 ? null : string.Join("\n", errors);
        }

        /// <summary>原子保存 "publish" 节：保留 EditorProject.json 全部既有与未知键。</summary>
        internal void Save(string projectRoot)
        {
            string rootFull = NormalizeProjectPath(projectRoot);
            string validation = Validate(rootFull);
            if (!string.IsNullOrEmpty(validation))
                throw new InvalidOperationException("发布设置校验失败：" + validation.Replace("\n", "；"));
            string manifestPath = Path.Combine(rootFull, "EditorProject.json");
            if (AssetArtifactPaths.HasReparsePointInPath(manifestPath))
                throw new InvalidOperationException("EditorProject.json 不能是符号链接/重解析点");

            JsonObject rootObj;
            if (File.Exists(manifestPath))
            {
                string text = File.ReadAllText(manifestPath, Encoding.UTF8);
                JsonNode parsed;
                try { parsed = JsonNode.Parse(text); }
                catch (Exception ex) { throw new InvalidOperationException("EditorProject.json 不是合法 JSON：" + ex.Message); }
                if (parsed is not JsonObject existing)
                    throw new InvalidOperationException("EditorProject.json 根必须为 JSON 对象");
                rootObj = existing;
            }
            else
            {
                rootObj = new JsonObject();
            }
            var publishObj = rootObj["publish"] as JsonObject ?? new JsonObject();
            WritePublishFields(publishObj);
            rootObj["publish"] = publishObj;
            byte[] jsonBytes;
            using (var ms = new MemoryStream())
            {
                using (var writer = new Utf8JsonWriter(ms, new JsonWriterOptions
                {
                    Indented = true,
                    Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
                }))
                {
                    rootObj.WriteTo(writer);
                }
                string normalized = Encoding.UTF8.GetString(ms.ToArray()).Replace("\r\n", "\n") + "\n";
                jsonBytes = new UTF8Encoding(false).GetBytes(normalized);
            }
            string tempFile = manifestPath + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                File.WriteAllBytes(tempFile, jsonBytes);
                File.Move(tempFile, manifestPath, overwrite: true);
            }
            finally
            {
                try { if (File.Exists(tempFile)) File.Delete(tempFile); }
                catch (IOException) { }
            }
        }

        /// <summary>解析当前设置的绝对输出目录（空 OutputDir 回退到 &lt;project&gt;/Export/&lt;name&gt;）。</summary>
        internal string ResolveOutputDir(string projectRoot)
        {
            string rootFull = NormalizeProjectPath(projectRoot);
            string raw = (OutputDir ?? string.Empty).Trim();
            if (raw.Length == 0)
            {
                string fallbackName = Path.GetFileName(Path.TrimEndingDirectorySeparator(rootFull));
                if (string.IsNullOrWhiteSpace(fallbackName)) fallbackName = rootFull;
                return Path.GetFullPath(Path.Combine(rootFull, "Export", fallbackName));
            }
            string text = raw.Replace('\\', '/');
            return Path.GetFullPath(Path.Combine(rootFull, text.Replace('/', Path.DirectorySeparatorChar)));
        }

        /// <summary>组装传给 Tools/export_standalone.py 的完整参数列表（CLI 覆盖优先由调用方传参实现）。</summary>
        internal List<string> BuildExportArguments(
            string projectRoot,
            string outputDirOverride = null,
            string backendOverride = null,
            string buildDir = null,
            string engineSdk = null)
        {
            string rootFull = NormalizeProjectPath(projectRoot);
            var args = new List<string> { "--project", rootFull };
            string output = string.IsNullOrWhiteSpace(outputDirOverride)
                ? ResolveOutputDir(rootFull)
                : Path.GetFullPath(outputDirOverride);
            args.Add("--output");
            args.Add(output);
            string backend = string.IsNullOrWhiteSpace(backendOverride) ? (Backends ?? "all") : backendOverride;
            args.Add("--backend");
            args.Add(backend);
            string defaultBackend = DefaultBackend ?? "vulkan";
            if (backend != "all" && defaultBackend != backend) defaultBackend = backend;
            args.Add("--default-backend");
            args.Add(defaultBackend);
            args.Add("--width");
            args.Add(WindowWidth.ToString(CultureInfo.InvariantCulture));
            args.Add("--height");
            args.Add(WindowHeight.ToString(CultureInfo.InvariantCulture));
            if (!string.IsNullOrWhiteSpace(DefaultScene))
            {
                args.Add("--scene");
                args.Add(DefaultScene.Trim());
            }
            foreach (string scene in IncludedScenes ?? new List<string>())
            {
                if (string.IsNullOrWhiteSpace(scene)) continue;
                args.Add("--include-scene");
                args.Add(scene.Trim());
            }
            foreach (string item in AlwaysInclude ?? new List<string>())
            {
                if (string.IsNullOrWhiteSpace(item)) continue;
                args.Add("--always-include");
                args.Add(item.Trim());
            }
            args.Add(PruneAssets ? "--prune-assets" : "--no-prune-assets");
            if (Fullscreen) args.Add("--fullscreen");
            string profile = string.IsNullOrWhiteSpace(Profile) ? "release" : Profile.Trim();
            args.Add("--profile");
            args.Add(profile);
            foreach (string item in ExcludeAssemblies ?? new List<string>())
            {
                if (string.IsNullOrWhiteSpace(item)) continue;
                args.Add("--exclude-assembly");
                args.Add(item.Trim());
            }
            foreach (string item in IncludeModules ?? new List<string>())
            {
                if (string.IsNullOrWhiteSpace(item)) continue;
                args.Add("--include-module");
                args.Add(item.Trim());
            }
            foreach (string item in ExcludeModules ?? new List<string>())
            {
                if (string.IsNullOrWhiteSpace(item)) continue;
                args.Add("--exclude-module");
                args.Add(item.Trim());
            }
            if (!string.IsNullOrWhiteSpace(Title))
            {
                args.Add("--title");
                args.Add(Title.Trim());
            }
            if (!string.IsNullOrWhiteSpace(engineSdk))
            {
                args.Add("--engine-sdk");
                args.Add(engineSdk);
            }
            if (!string.IsNullOrWhiteSpace(buildDir))
            {
                args.Add("--build-dir");
                args.Add(buildDir);
            }
            return args;
        }

        /// <summary>解析 `EXPORT_PROGRESS &lt;step&gt;/&lt;total&gt; &lt;message&gt;` 协议行。</summary>
        internal static bool TryParseExportProgress(string line, out int step, out int total, out string message)
        {
            step = 0;
            total = 0;
            message = string.Empty;
            if (string.IsNullOrEmpty(line)) return false;
            string trimmed = line.TrimEnd('\r', '\n');
            const string prefix = "EXPORT_PROGRESS ";
            if (!trimmed.StartsWith(prefix, StringComparison.Ordinal)) return false;
            string rest = trimmed.Substring(prefix.Length);
            int spaceIndex = rest.IndexOf(' ');
            string ratio = spaceIndex >= 0 ? rest.Substring(0, spaceIndex) : rest;
            string text = spaceIndex >= 0 ? rest.Substring(spaceIndex + 1).Trim() : string.Empty;
            int slash = ratio.IndexOf('/');
            if (slash <= 0 || slash >= ratio.Length - 1) return false;
            string first = ratio.Substring(0, slash);
            string second = ratio.Substring(slash + 1);
            if (!int.TryParse(first, NumberStyles.None, CultureInfo.InvariantCulture, out int parsedStep)) return false;
            if (!int.TryParse(second, NumberStyles.None, CultureInfo.InvariantCulture, out int parsedTotal)) return false;
            if (parsedTotal <= 0 || parsedStep < 1 || parsedStep > parsedTotal) return false;
            step = parsedStep;
            total = parsedTotal;
            message = text;
            return true;
        }

        private void WritePublishFields(JsonObject target)
        {
            var included = new JsonArray();
            foreach (string item in IncludedScenes ?? new List<string>()) included.Add(item ?? string.Empty);
            var always = new JsonArray();
            foreach (string item in AlwaysInclude ?? new List<string>()) always.Add(item ?? string.Empty);
            target["title"] = Title ?? string.Empty;
            target["defaultScene"] = DefaultScene ?? string.Empty;
            target["includedScenes"] = included;
            target["alwaysInclude"] = always;
            target["backends"] = Backends ?? "all";
            target["defaultBackend"] = DefaultBackend ?? "vulkan";
            target["windowWidth"] = WindowWidth;
            target["windowHeight"] = WindowHeight;
            target["fullscreen"] = Fullscreen;
            var exclAsm = new JsonArray();
            foreach (string item in ExcludeAssemblies ?? new List<string>()) exclAsm.Add(item ?? string.Empty);
            var inclMod = new JsonArray();
            foreach (string item in IncludeModules ?? new List<string>()) inclMod.Add(item ?? string.Empty);
            var exclMod = new JsonArray();
            foreach (string item in ExcludeModules ?? new List<string>()) exclMod.Add(item ?? string.Empty);
            target["outputDir"] = OutputDir ?? string.Empty;
            target["pruneAssets"] = PruneAssets;
            target["profile"] = string.IsNullOrWhiteSpace(Profile) ? "release" : Profile.Trim();
            target["excludeAssemblies"] = exclAsm;
            target["includeModules"] = inclMod;
            target["excludeModules"] = exclMod;
        }

        private void ValidateAssemblyAndModuleRules(string rootFull, List<string> errors)
        {
            string profile = (Profile ?? string.Empty).Trim();
            if (Array.IndexOf(AllowedProfiles, profile) < 0)
                errors.Add($"profile 必须为 release 或 development（当前 '{Profile}'）");

            var protectedAssemblies = new HashSet<string>(CoreProtectedAssemblies, StringComparer.OrdinalIgnoreCase);
            string manifestPath = Path.Combine(rootFull, "EditorProject.json");
            if (File.Exists(manifestPath))
            {
                try
                {
                    using var doc = JsonDocument.Parse(File.ReadAllBytes(manifestPath));
                    if (doc.RootElement.ValueKind == JsonValueKind.Object &&
                        doc.RootElement.TryGetProperty("gameAssembly", out var ga) &&
                        ga.ValueKind == JsonValueKind.String)
                    {
                        string stem = Path.GetFileNameWithoutExtension(ga.GetString()?.Trim() ?? string.Empty);
                        if (!string.IsNullOrWhiteSpace(stem)) protectedAssemblies.Add(stem);
                    }
                }
                catch (Exception) { }
            }

            foreach (string raw in ExcludeAssemblies ?? new List<string>())
            {
                if (!ValidateRuleEntry(raw, "excludeAssemblies", allowWildcard: true, errors)) continue;
                string pat = raw.Trim();
                foreach (string core in protectedAssemblies)
                {
                    if (MatchesAssemblyPattern(core, pat))
                        errors.Add($"excludeAssemblies 规则 '{pat}' 禁止排除核心运行时 '{core}'");
                }
            }

            var incStems = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (string raw in IncludeModules ?? new List<string>())
            {
                if (!ValidateRuleEntry(raw, "includeModules", allowWildcard: false, errors)) continue;
                string stem = NormalizeModuleStem(raw);
                if (IsForbiddenEditorName(stem) || IsForbiddenEditorName(raw))
                {
                    errors.Add($"includeModules 禁止包含编辑器模块 '{raw.Trim()}'");
                    continue;
                }
                if (string.Equals(profile, "release", StringComparison.Ordinal) && DiagnosticOnlyModules.Contains(stem))
                {
                    errors.Add($"诊断模块 '{raw.Trim()}' 仅允许在 development 配置中包含");
                    continue;
                }
                incStems.Add(stem);
            }

            var excStems = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (string raw in ExcludeModules ?? new List<string>())
            {
                if (!ValidateRuleEntry(raw, "excludeModules", allowWildcard: false, errors)) continue;
                string stem = NormalizeModuleStem(raw);
                if (CoreProtectedNativeModules.Contains(stem) || protectedAssemblies.Contains(stem))
                {
                    errors.Add($"excludeModules 禁止排除核心运行时模块 '{raw.Trim()}'");
                    continue;
                }
                excStems.Add(stem);
            }

            foreach (string conflict in incStems)
            {
                if (excStems.Contains(conflict))
                    errors.Add($"模块 '{conflict}' 同时出现在 includeModules 与 excludeModules 中存在冲突");
            }
        }

        private static bool ValidateRuleEntry(string raw, string label, bool allowWildcard, List<string> errors)
        {
            string text = (raw ?? string.Empty).Trim();
            if (text.Length == 0)
            {
                errors.Add($"{label} 条目不能为空");
                return false;
            }
            if (text.Any(ch => ch < 0x20 || ch == 0x7F))
            {
                errors.Add($"{label} '{text}' 不能包含控制字符");
                return false;
            }
            if (text.Contains('/') || text.Contains('\\') || text.Contains(':') || text.Contains("..", StringComparison.Ordinal))
            {
                errors.Add($"{label} '{text}' 不能包含路径字符");
                return false;
            }
            if (text.IndexOfAny(new[] { '<', '>', '"', '|', '?', '[', ']' }) >= 0)
            {
                errors.Add($"{label} '{text}' 包含非法字符");
                return false;
            }
            if (!allowWildcard && text.Contains('*'))
            {
                errors.Add($"{label} '{text}' 不支持通配符");
                return false;
            }
            if (allowWildcard && text.Replace("*", string.Empty, StringComparison.Ordinal).Replace(".", string.Empty, StringComparison.Ordinal).Length == 0)
            {
                errors.Add($"{label} '{text}' 规则过于宽泛");
                return false;
            }
            return true;
        }

        private static string NormalizeModuleStem(string name)
        {
            string text = (name ?? string.Empty).Trim();
            if (text.EndsWith(".dll", StringComparison.OrdinalIgnoreCase))
                text = text.Substring(0, text.Length - 4);
            return text;
        }

        private static bool IsForbiddenEditorName(string name)
        {
            string low = (name ?? string.Empty).Trim().ToLowerInvariant();
            foreach (string bad in ForbiddenEditorSubstrings)
            {
                if (low.Contains(bad, StringComparison.Ordinal)) return true;
            }
            return false;
        }

        private static bool MatchesAssemblyPattern(string candidateName, string pattern)
        {
            string cand = (candidateName ?? string.Empty).Trim().ToLowerInvariant();
            string pat = (pattern ?? string.Empty).Trim().ToLowerInvariant();
            if (cand.Length == 0 || pat.Length == 0) return false;
            string candStem = cand.EndsWith(".dll", StringComparison.Ordinal) ? cand.Substring(0, cand.Length - 4) : cand;
            string patStem = pat.EndsWith(".dll", StringComparison.Ordinal) ? pat.Substring(0, pat.Length - 4) : pat;
            return WildcardMatch(candStem, patStem) || WildcardMatch(cand, pat);
        }

        private static bool WildcardMatch(string text, string pattern)
        {
            int ti = 0, pi = 0, starIdx = -1, matchIdx = 0;
            while (ti < text.Length)
            {
                if (pi < pattern.Length && pattern[pi] == text[ti])
                {
                    ++ti;
                    ++pi;
                }
                else if (pi < pattern.Length && pattern[pi] == '*')
                {
                    starIdx = pi++;
                    matchIdx = ti;
                }
                else if (starIdx != -1)
                {
                    pi = starIdx + 1;
                    ti = ++matchIdx;
                }
                else
                {
                    return false;
                }
            }
            while (pi < pattern.Length && pattern[pi] == '*') ++pi;
            return pi == pattern.Length;
        }

        private static void ValidateAssetPath(
            string assetsRoot,
            string raw,
            string label,
            bool requireScene,
            bool allowDirPrefix,
            List<string> errors)
        {
            if (string.IsNullOrWhiteSpace(raw))
            {
                errors.Add($"{label} 不能为空");
                return;
            }
            if (!TryNormalizeRelative(raw, out string normalized, out bool isDir, out string err))
            {
                errors.Add($"{label} '{raw}' 非法：{err}");
                return;
            }
            if (isDir && !allowDirPrefix)
            {
                errors.Add($"{label} '{raw}' 必须为文件路径");
                return;
            }
            if (AssetArtifactPaths.HasReparsePointBelow(assetsRoot, normalized))
            {
                errors.Add($"{label} '{raw}' 穿越符号链接/重解析点");
                return;
            }
            string full = Path.Combine(assetsRoot, normalized.Replace('/', Path.DirectorySeparatorChar));
            if (requireScene)
            {
                if (isDir || !normalized.EndsWith(".scene", StringComparison.OrdinalIgnoreCase))
                {
                    errors.Add($"{label} '{raw}' 必须是 CAAssets/ 内的 .scene 路径");
                    return;
                }
                if (!File.Exists(full)) errors.Add($"{label} '{raw}' 在 CAAssets/ 中不存在");
                return;
            }
            if (isDir || Directory.Exists(full))
            {
                if (!Directory.Exists(full))
                    errors.Add($"{label} '{raw}' 目录在 CAAssets/ 中不存在");
                return;
            }
            if (!File.Exists(full)) errors.Add($"{label} '{raw}' 在 CAAssets/ 中不存在");
        }

        private static void ValidateOutputDir(string rootFull, string outputDir, List<string> errors)
        {
            string fallbackName = Path.GetFileName(Path.TrimEndingDirectorySeparator(rootFull));
            if (string.IsNullOrWhiteSpace(fallbackName)) fallbackName = rootFull;
            string raw = (outputDir ?? string.Empty).Trim();
            string effective = raw.Length == 0 ? "Export/" + fallbackName : raw;
            if (Path.IsPathRooted(effective) || effective.Contains(':') ||
                effective.StartsWith("/", StringComparison.Ordinal) || effective.StartsWith("\\", StringComparison.Ordinal))
            {
                errors.Add($"outputDir '{effective}' 必须是工程内相对路径（禁止绝对路径）");
                return;
            }
            if (!TryNormalizeRelative(effective, out string normalized, out _, out string err))
            {
                errors.Add($"outputDir '{effective}' 非法：{err}");
                return;
            }
            string first = normalized.Split('/')[0];
            if (ProtectedOutputNames.Contains(first))
            {
                errors.Add($"outputDir '{effective}' 不得指向受保护目录 {first}/");
                return;
            }
            string candidate = Path.GetFullPath(Path.Combine(rootFull, normalized.Replace('/', Path.DirectorySeparatorChar)));
            if (AssetArtifactPaths.HasReparsePointInPath(candidate))
            {
                errors.Add($"outputDir '{effective}' 穿越符号链接/重解析点");
                return;
            }
            string sdkRoot = GameScriptCompiler.ResolveEngineSdkRoot();
            if (!string.IsNullOrEmpty(sdkRoot) &&
                AssetArtifactPaths.IsInsideOrEqual(candidate, sdkRoot) &&
                !AssetArtifactPaths.IsInsideOrEqual(rootFull, sdkRoot))
            {
                errors.Add($"outputDir '{effective}' 不得写入只读 Engine SDK");
                return;
            }
            if (File.Exists(candidate))
            {
                errors.Add($"outputDir '{effective}' 指向已存在的文件");
                return;
            }
            if (Directory.Exists(candidate))
            {
                bool nonEmpty;
                try { nonEmpty = Directory.EnumerateFileSystemEntries(candidate).Any(); }
                catch (Exception ex)
                {
                    errors.Add($"outputDir '{effective}' 无法读取：{ex.Message}");
                    return;
                }
                if (nonEmpty)
                {
                    bool isExport = File.Exists(Path.Combine(candidate, "PlayerManifest.json")) ||
                                    File.Exists(Path.Combine(candidate, "CascadedPlayer.exe"));
                    if (!isExport)
                        errors.Add($"outputDir '{effective}' 指向非空且非既有导出目录，拒绝覆盖清理");
                }
            }
        }

        private static bool TryNormalizeRelative(string raw, out string normalized, out bool isDir, out string error)
        {
            normalized = string.Empty;
            isDir = false;
            error = string.Empty;
            string text = (raw ?? string.Empty).Trim().Replace('\\', '/');
            if (text.Length == 0)
            {
                error = "路径为空";
                return false;
            }
            if (text.StartsWith("/", StringComparison.Ordinal) || text.Contains(':') || Path.IsPathRooted(text))
            {
                error = "禁止绝对路径或盘符";
                return false;
            }
            isDir = text.EndsWith("/", StringComparison.Ordinal);
            string trimmed = text.TrimEnd('/');
            if (trimmed.Length == 0)
            {
                error = "路径为空";
                return false;
            }
            foreach (string seg in trimmed.Split('/'))
            {
                if (seg.Length == 0 || seg == "." || seg == "..")
                {
                    error = $"含非法路径段 '{seg}'";
                    return false;
                }
                if (seg.EndsWith(".", StringComparison.Ordinal) || seg.EndsWith(" ", StringComparison.Ordinal))
                {
                    error = $"路径段 '{seg}' 不能以点或空格结尾";
                    return false;
                }
                if (seg.IndexOfAny(AssetArtifactPaths.InvalidSegmentChars) >= 0)
                {
                    error = $"路径段 '{seg}' 含非法字符";
                    return false;
                }
            }
            normalized = trimmed;
            return true;
        }

        private static bool TryReadStringArray(JsonElement element, List<string> errors, string label, out List<string> values)
        {
            values = new List<string>();
            if (element.ValueKind != JsonValueKind.Array)
            {
                errors.Add(label + " 必须为字符串数组");
                return false;
            }
            foreach (var item in element.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.String)
                {
                    errors.Add(label + " 只能包含字符串");
                    continue;
                }
                values.Add(item.GetString()?.Trim() ?? string.Empty);
            }
            return true;
        }

        private static bool TryReadInt(JsonElement element, out int value)
        {
            value = 0;
            if (element.ValueKind != JsonValueKind.Number) return false;
            return element.TryGetInt32(out value);
        }

        private static string NormalizeProjectPath(string projectRoot)
        {
            string full = Path.GetFullPath(projectRoot.Trim());
            string root = Path.GetPathRoot(full);
            if (!string.Equals(full, root, StringComparison.OrdinalIgnoreCase))
                full = Path.TrimEndingDirectorySeparator(full);
            return full;
        }
    }
}
