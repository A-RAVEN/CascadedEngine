using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.ImguiDisplay;

namespace Scripting.Managed.Editor
{
    internal static unsafe class ProjectManagerShell
    {
        internal const string HostWindowTitle = "Cascaded Project Manager";
        private static readonly char[] IllegalNameChars = { '\\', '/', ':', '*', '?', '"', '<', '>', '|' };

        private sealed class ManagerUI : ImGuiUIBase
        {
            public override void OnFrame() => Draw();
        }

        internal static bool Enabled =>
            Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_MANAGER") == "1";

        internal static bool Active => s_active;
        internal static string LastError => s_error;

        private static bool s_initialized;
        private static bool s_active;
        private static string s_error = string.Empty;
        private static IImGui s_imgui;
        private static ManagerUI s_uiImpl;
        private static ulong s_uiHandle;

        private static int s_tab; // 0 = 最近工程, 1 = 新建工程
        private static List<RecentProjectEntry> s_recent = new();
        private static int s_selectedRecent = -1;
        private static string s_searchFilter = string.Empty;
        private static string s_openExistingPath = string.Empty;

        private static string s_newName = "MyGame";
        private static string s_newParentDir = DefaultProjectsDirectory();
        private static string s_template = "3d";
        private static bool s_pkgMath3D = true;
        private static bool s_pkgRendering = true;
        private static bool s_pkgAnimation;
        private static bool s_pkgJolt;
        private static bool s_pkgAudio;
        private static bool s_pkgRuntimeUI;

        private static int s_creating;
        private static int s_pickingFolder;
        private static int s_handoffPid;
        private static string s_statusText = "就绪";
        private static readonly ConcurrentQueue<Action> s_mainThreadQueue = new();
        private static readonly object s_procLock = new();
        private static CancellationTokenSource s_createCts;
        private static Process s_activeToolProcess;

        private static ItemRect? s_recentTabRect;
        private static ItemRect? s_createTabRect;
        private static ItemRect? s_nameInputRect;
        private static ItemRect? s_dirInputRect;
        private static ItemRect? s_templateEmptyRect;
        private static ItemRect? s_template2dRect;
        private static ItemRect? s_template3dRect;
        private static ItemRect? s_createOpenBtnRect;
        private static ItemRect? s_openSelectedRect;
        private static ItemRect? s_firstRecentRect;

        internal static string CurrentBackend =>
            string.Equals(Environment.GetEnvironmentVariable("CASCADED_EDITOR_BACKEND"), "d3d12", StringComparison.OrdinalIgnoreCase)
                ? "d3d12"
                : "vulkan";

        private static bool NativeDialogsAllowed =>
            Environment.GetEnvironmentVariable("CASCADED_EDITOR_HEADLESS") != "1" &&
            Environment.GetEnvironmentVariable("CASCADED_EDITOR_AGENT") != "1" &&
            Environment.GetEnvironmentVariable("CASCADED_DISABLE_NATIVE_DIALOGS") != "1";

        private static string DefaultProjectsDirectory()
        {
            string docs = Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
            if (!string.IsNullOrWhiteSpace(docs))
                return Path.Combine(docs, "CascadedProjects");
            return Path.Combine(Path.GetTempPath(), "CascadedProjects");
        }

        internal static void Start()
        {
            if (!Enabled || s_initialized) return;
            s_initialized = true;
            try
            {
                EngineApiMirror* api = Host.EngineApi();
                if (api == null)
                {
                    s_error = "E_PM_API：引擎函数表未就绪";
                    return;
                }
                BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiInterfaceId, "IImGui",
                    table => IImGuiBindings.Bind(table), out void* imguiInstance);
                s_imgui = new IImGui(new IImGuiLease { Self = imguiInstance });
                BindInterface(api, EngineApiBindings.ImguiDisplay__ImGuiUIInterfaceId, "IImGuiUI",
                    table => IImGuiUIBindings.Bind(table), out _);
                s_uiImpl = new ManagerUI();
                s_uiHandle = IImGuiUIBindings.Create(s_uiImpl);
                ReloadRecentList();
                s_active = true;
                Environment.SetEnvironmentVariable("CASCADED_EDITOR_UI_HANDLE",
                    s_uiHandle.ToString(CultureInfo.InvariantCulture));
                Host.LogFromEditor($"[工程管理器] 已启动（backend={CurrentBackend}, recent={s_recent.Count}, handle={s_uiHandle}）");
            }
            catch (Exception ex)
            {
                s_error = "E_PM_START：" + ex.Message;
                Host.LogFromEditor("[工程管理器] " + s_error);
            }
        }

        internal static void Tick()
        {
            if (!s_active) return;
            while (s_mainThreadQueue.TryDequeue(out var action))
            {
                try { action(); }
                catch (Exception ex) { s_statusText = "错误：" + ex.Message; }
            }
        }

        internal static void Shutdown()
        {
            if (!s_initialized) return;
            s_active = false;
            s_initialized = false;
            CancelActiveCreateProcess();
            Environment.SetEnvironmentVariable("CASCADED_EDITOR_UI_HANDLE", null);
            s_imgui = null;
            s_uiImpl = null;
            s_uiHandle = 0;
        }

        private static void CancelActiveCreateProcess()
        {
            lock (s_procLock)
            {
                try { s_createCts?.Cancel(); } catch (ObjectDisposedException) { }
                try
                {
                    if (s_activeToolProcess != null && !s_activeToolProcess.HasExited)
                        s_activeToolProcess.Kill(entireProcessTree: true);
                }
                catch (Exception) { }
            }
        }

        private static void ReloadRecentList()
        {
            var (entries, warning) = ProjectManagerStore.Load();
            s_recent = entries;
            if (s_selectedRecent >= s_recent.Count)
                s_selectedRecent = s_recent.Count > 0 ? 0 : -1;
            else if (s_selectedRecent < 0 && s_recent.Count > 0)
                s_selectedRecent = 0;
            if (!string.IsNullOrEmpty(warning))
                s_statusText = warning;
        }

        private static void Draw()
        {
            if (!s_active || s_imgui == null) return;
            Tick();

            s_recentTabRect = null;
            s_createTabRect = null;
            s_nameInputRect = null;
            s_dirInputRect = null;
            s_templateEmptyRect = null;
            s_template2dRect = null;
            s_template3dRect = null;
            s_createOpenBtnRect = null;
            s_openSelectedRect = null;
            s_firstRecentRect = null;

            bool open = s_imgui.Begin(HostWindowTitle, 0);
            if (open)
            {
                string sdk = GameScriptCompiler.ResolveEngineSdkRoot() ?? "(未定位)";
                s_imgui.Text($"CascadedEngine 工程管理器  |  后端：{CurrentBackend}");
                s_imgui.TextWrapped($"Engine SDK：{sdk}");
                s_imgui.Separator();

                bool busy = Volatile.Read(ref s_creating) != 0;
                s_imgui.BeginDisabled(busy);

                if (s_imgui.Button(s_tab == 0 ? "[最近工程]" : "最近工程"))
                    s_tab = 0;
                s_recentTabRect = s_imgui.LastItemRect();

                s_imgui.SameLine();
                if (s_imgui.Button(s_tab == 1 ? "[新建工程]" : "新建工程"))
                    s_tab = 1;
                s_createTabRect = s_imgui.LastItemRect();

                s_imgui.SameLine();
                if (s_imgui.Button("刷新列表"))
                {
                    ReloadRecentList();
                    s_statusText = $"已刷新列表（共 {s_recent.Count} 个工程）";
                }

                s_imgui.EndDisabled();
                s_imgui.Separator();

                if (s_tab == 0)
                    DrawRecentTab(busy);
                else
                    DrawCreateTab(busy);

                s_imgui.Separator();
                s_imgui.TextWrapped("状态：" + s_statusText);
            }
            s_imgui.End();
        }

        private static void DrawRecentTab(bool busy)
        {
            s_imgui.SeparatorText("最近打开的工程");
            if (s_imgui.InputText("搜索过滤##RecentFilter", s_searchFilter))
                s_searchFilter = s_imgui.AcceptedText();

            string filter = s_searchFilter?.Trim() ?? string.Empty;
            int shown = 0;
            for (int i = 0; i < s_recent.Count; ++i)
            {
                var item = s_recent[i];
                if (!string.IsNullOrEmpty(filter) &&
                    !item.Name.Contains(filter, StringComparison.OrdinalIgnoreCase) &&
                    !item.Path.Contains(filter, StringComparison.OrdinalIgnoreCase))
                {
                    continue;
                }
                bool exists = item.ExistsOnDisk;
                string badge = exists ? string.Empty : " [路径不存在]";
                string label = $"{item.Name}{badge}  -  {item.Path}##recent_{i}";
                if (s_imgui.Selectable(label, s_selectedRecent == i))
                    s_selectedRecent = i;
                if (shown == 0)
                    s_firstRecentRect = s_imgui.LastItemRect();
                shown++;
            }
            if (shown == 0)
            {
                s_imgui.Text(s_recent.Count == 0 ? "暂无最近工程，可切换「新建工程」或下方打开已有目录。" : "没有匹配的工程记录。");
            }

            s_imgui.Separator();
            RecentProjectEntry selected = (s_selectedRecent >= 0 && s_selectedRecent < s_recent.Count)
                ? s_recent[s_selectedRecent]
                : null;
            bool canOpenSelected = !busy && selected != null && selected.ExistsOnDisk;

            s_imgui.BeginDisabled(!canOpenSelected);
            if (s_imgui.Button("打开选中工程"))
                OpenProjectAndExit(selected.Path);
            s_openSelectedRect = s_imgui.LastItemRect();
            s_imgui.EndDisabled();

            s_imgui.SameLine();
            s_imgui.BeginDisabled(busy || selected == null || !selected.ExistsOnDisk);
            if (s_imgui.Button("在资源管理器显示"))
                RevealInExplorer(selected.Path);
            s_imgui.EndDisabled();

            s_imgui.SameLine();
            s_imgui.BeginDisabled(busy || selected == null);
            if (s_imgui.Button("移除记录"))
            {
                s_recent = ProjectManagerStore.Remove(selected.Path);
                s_selectedRecent = s_recent.Count > 0 ? Math.Min(s_selectedRecent, s_recent.Count - 1) : -1;
                s_statusText = "已移除选中记录";
            }
            s_imgui.EndDisabled();

            s_imgui.SameLine();
            s_imgui.BeginDisabled(busy || s_recent.Count == 0);
            if (s_imgui.Button("清理失效项"))
            {
                s_recent = ProjectManagerStore.PruneMissing();
                s_selectedRecent = s_recent.Count > 0 ? 0 : -1;
                s_statusText = "已清理失效工程记录";
            }
            s_imgui.EndDisabled();

            s_imgui.SeparatorText("打开已有工程");
            if (s_imgui.InputText("工程目录##OpenExistingPath", s_openExistingPath))
                s_openExistingPath = s_imgui.AcceptedText();

            s_imgui.BeginDisabled(busy);
            if (s_imgui.Button("打开路径"))
                TryOpenExistingPath(s_openExistingPath);
            if (NativeDialogsAllowed)
            {
                s_imgui.SameLine();
                s_imgui.BeginDisabled(Volatile.Read(ref s_pickingFolder) != 0);
                if (s_imgui.Button("浏览目录...##BrowseOpen"))
                {
                    StartFolderPickerAsync("选择已有 CascadedEngine 工程目录", s_openExistingPath, picked =>
                    {
                        s_openExistingPath = picked;
                        s_statusText = "已选择目录：" + picked;
                    });
                }
                s_imgui.EndDisabled();
            }
            s_imgui.EndDisabled();
        }

        private static void DrawCreateTab(bool busy)
        {
            s_imgui.SeparatorText("新建外部工程");
            s_imgui.BeginDisabled(busy);

            if (s_imgui.InputText("工程名称##NewProjectName", s_newName))
                s_newName = s_imgui.AcceptedText();
            s_nameInputRect = s_imgui.LastItemRect();

            if (s_imgui.InputText("父目录##NewProjectDir", s_newParentDir))
                s_newParentDir = s_imgui.AcceptedText();
            s_dirInputRect = s_imgui.LastItemRect();

            if (NativeDialogsAllowed)
            {
                s_imgui.SameLine();
                s_imgui.BeginDisabled(Volatile.Read(ref s_pickingFolder) != 0);
                if (s_imgui.Button("浏览...##BrowseCreate"))
                {
                    StartFolderPickerAsync("选择新工程父目录", s_newParentDir, picked =>
                    {
                        s_newParentDir = picked;
                        s_statusText = "已选择父目录：" + picked;
                    });
                }
                s_imgui.EndDisabled();
            }

            s_imgui.SeparatorText("工程模板");
            if (s_imgui.Button(s_template == "empty" ? "[Empty 空工程]" : "Empty 空工程"))
                SelectTemplate("empty");
            s_templateEmptyRect = s_imgui.LastItemRect();

            s_imgui.SameLine();
            if (s_imgui.Button(s_template == "2d" ? "[2D 模板]" : "2D 模板"))
                SelectTemplate("2d");
            s_template2dRect = s_imgui.LastItemRect();

            s_imgui.SameLine();
            if (s_imgui.Button(s_template == "3d" ? "[3D 模板]" : "3D 模板"))
                SelectTemplate("3d");
            s_template3dRect = s_imgui.LastItemRect();

            s_imgui.SeparatorText("可选包");
            bool math3dRequired = s_template == "3d" || s_pkgJolt;
            if (math3dRequired) s_pkgMath3D = true;
            s_imgui.BeginDisabled(math3dRequired);
            bool nextMath3D = s_imgui.Checkbox(
                math3dRequired ? "Math3D（3D 数学与相机，必选）" : "Math3D（3D 数学与相机）",
                s_pkgMath3D);
            s_imgui.EndDisabled();
            s_pkgMath3D = math3dRequired || nextMath3D;
            s_imgui.SameLine();
            bool renderingRequired = s_template == "3d";
            if (renderingRequired) s_pkgRendering = true;
            s_imgui.BeginDisabled(renderingRequired);
            bool nextRendering = s_imgui.Checkbox(
                renderingRequired ? "Rendering（前向 PBR 渲染与阴影，必选）" : "Rendering（前向 PBR 渲染与阴影）",
                s_pkgRendering);
            s_imgui.EndDisabled();
            s_pkgRendering = renderingRequired || nextRendering;

            bool nextJolt = s_imgui.Checkbox("Jolt（物理模拟）", s_pkgJolt);
            if (nextJolt && !s_pkgJolt) s_pkgMath3D = true;
            s_pkgJolt = nextJolt;
            s_imgui.SameLine();
            s_pkgAnimation = s_imgui.Checkbox("Animation（骨骼动画与状态机）", s_pkgAnimation);

            s_pkgAudio = s_imgui.Checkbox("Audio（音效引擎）", s_pkgAudio);
            s_imgui.SameLine();
            s_pkgRuntimeUI = s_imgui.Checkbox("RuntimeUI（运行时界面）", s_pkgRuntimeUI);

            string targetPreview = ComputeTargetProjectDir(s_newParentDir, s_newName);
            s_imgui.TextWrapped("目标路径：" + (string.IsNullOrEmpty(targetPreview) ? "(请输入有效工程名与父目录)" : targetPreview));

            s_imgui.Separator();
            if (s_imgui.Button(busy ? "正在创建与构建..." : "创建并打开"))
                StartCreateAndOpenProject();
            s_createOpenBtnRect = s_imgui.LastItemRect();

            s_imgui.EndDisabled();
        }

        private static void SelectTemplate(string tmpl)
        {
            s_template = tmpl;
            if (tmpl == "3d")
            {
                s_pkgMath3D = true;
                s_pkgRendering = true;
                s_pkgAnimation = false;
                s_pkgJolt = false;
                s_pkgAudio = false;
                s_pkgRuntimeUI = false;
            }
            else
            {
                s_pkgMath3D = false;
                s_pkgRendering = false;
                s_pkgAnimation = false;
                s_pkgJolt = false;
                s_pkgAudio = false;
                s_pkgRuntimeUI = false;
            }
        }

        internal static bool ValidateCreateRequest(string name, string parentDir, out string targetDir, out string error)
        {
            targetDir = string.Empty;
            error = string.Empty;
            string trimmedName = (name ?? string.Empty).Trim();
            if (string.IsNullOrEmpty(trimmedName))
            {
                error = "工程名称不能为空";
                return false;
            }
            if (trimmedName is "." or ".." || trimmedName.StartsWith('.') || trimmedName.EndsWith('.') ||
                trimmedName.IndexOfAny(IllegalNameChars) >= 0 || trimmedName.Any(char.IsControl))
            {
                error = $"工程名称包含非法字符：{trimmedName}";
                return false;
            }
            string trimmedParent = (parentDir ?? string.Empty).Trim();
            if (string.IsNullOrEmpty(trimmedParent))
            {
                error = "父目录不能为空";
                return false;
            }
            try
            {
                string fullParent = Path.GetFullPath(trimmedParent);
                targetDir = Path.GetFullPath(Path.Combine(fullParent, trimmedName));
            }
            catch (Exception ex)
            {
                error = $"目标路径非法：{ex.Message}";
                return false;
            }
            if (Directory.Exists(targetDir) && Directory.EnumerateFileSystemEntries(targetDir).Any())
            {
                error = $"目标目录非空，请更换名称或选择空目录：{targetDir}";
                return false;
            }
            return true;
        }

        private static string ComputeTargetProjectDir(string parentDir, string name)
        {
            if (string.IsNullOrWhiteSpace(parentDir) || string.IsNullOrWhiteSpace(name))
                return string.Empty;
            try { return Path.GetFullPath(Path.Combine(parentDir.Trim(), name.Trim())); }
            catch (Exception) { return string.Empty; }
        }

        private static void TryOpenExistingPath(string rawPath)
        {
            if (string.IsNullOrWhiteSpace(rawPath))
            {
                s_statusText = "错误：请输入工程目录路径";
                return;
            }
            string norm;
            try { norm = ProjectManagerStore.NormalizeProjectPath(rawPath); }
            catch (Exception ex)
            {
                s_statusText = $"错误：路径无效（{ex.Message}）";
                return;
            }
            if (!ProjectManagerStore.IsValidProjectDirectory(norm))
            {
                s_statusText = $"错误：目录不是有效 CascadedEngine 工程（缺少 CAResources 或无源 CAAssets + 工程/产物清单）：{norm}";
                return;
            }
            OpenProjectAndExit(norm);
        }

        private static void OpenProjectAndExit(string projectDir)
        {
            string norm = ProjectManagerStore.NormalizeProjectPath(projectDir);
            if (!ProjectManagerStore.IsValidProjectDirectory(norm))
            {
                s_statusText = $"错误：工程目录不存在或结构不合法：{norm}";
                return;
            }
            ProjectManagerStore.RecordOpened(norm);
            if (ProjectManagerStore.LaunchEditorForProject(norm, CurrentBackend, out int childPid, out string err))
            {
                s_handoffPid = childPid;
                s_statusText = $"已拉起编辑器进程（PID {childPid}），正在退出工程管理器...";
                Host.LogFromEditor($"[工程管理器] 进程移交成功：project={norm}, childPid={childPid}, backend={CurrentBackend}");
                Environment.SetEnvironmentVariable("CASCADED_EDITOR_EXIT_REQUEST", "1");
            }
            else
            {
                s_statusText = "打开失败：" + err;
                Host.LogFromEditor("[工程管理器] " + s_statusText);
            }
        }

        private static void StartCreateAndOpenProject()
        {
            if (!ValidateCreateRequest(s_newName, s_newParentDir, out string targetDir, out string validationError))
            {
                s_statusText = "校验失败：" + validationError;
                return;
            }

            string sdkRoot = GameScriptCompiler.ResolveEngineSdkRoot();
            string toolPath = FindProjectCliScript(sdkRoot);
            if (string.IsNullOrEmpty(toolPath))
            {
                s_statusText = "错误：未找到 tools/cascaded_project.py";
                return;
            }
            if (Interlocked.CompareExchange(ref s_creating, 1, 0) != 0)
                return;

            string name = s_newName.Trim();
            string template = s_template;
            string backend = CurrentBackend;
            var pkgs = new List<string>();
            if (template == "3d" || s_pkgMath3D || s_pkgJolt) pkgs.Add("Math3D");
            if (template == "3d" || s_pkgRendering) pkgs.Add("Rendering");
            if (s_pkgAnimation) pkgs.Add("Animation");
            if (s_pkgJolt) pkgs.Add("Jolt");
            if (s_pkgAudio) pkgs.Add("Audio");
            if (s_pkgRuntimeUI) pkgs.Add("RuntimeUI");

            s_statusText = $"正在创建工程 {name}（{template}）...";
            var cts = new CancellationTokenSource();
            lock (s_procLock)
            {
                s_createCts?.Dispose();
                s_createCts = cts;
            }
            CancellationToken ct = cts.Token;

            _ = Task.Run(() =>
            {
                try
                {
                    ct.ThrowIfCancellationRequested();
                    var newArgs = new List<string>
                    {
                        "-B", toolPath, "new", targetDir,
                        "--name", name,
                        "--template", template,
                    };
                    if (pkgs.Count > 0)
                    {
                        newArgs.Add("--packages");
                        newArgs.Add(string.Join(",", pkgs));
                    }
                    else
                    {
                        newArgs.Add("--packages");
                        newArgs.Add("");
                    }
                    if (!string.IsNullOrEmpty(sdkRoot))
                    {
                        newArgs.Add("--engine-sdk");
                        newArgs.Add(sdkRoot);
                    }
                    var (newRc, newOut) = RunPythonTool(newArgs, Path.GetDirectoryName(targetDir), sdkRoot, ct);
                    if (ct.IsCancellationRequested) return;
                    if (newRc != 0)
                    {
                        s_mainThreadQueue.Enqueue(() => s_statusText = $"创建失败（rc={newRc}）：{newOut}");
                        return;
                    }

                    s_mainThreadQueue.Enqueue(() => s_statusText = $"正在编译工程脚本与着色器：{name}...");
                    var buildArgs = new List<string>
                    {
                        "-B", toolPath, "build", targetDir,
                        "--backend", backend,
                    };
                    if (!string.IsNullOrEmpty(sdkRoot))
                    {
                        buildArgs.Add("--engine-sdk");
                        buildArgs.Add(sdkRoot);
                    }
                    var (buildRc, buildOut) = RunPythonTool(buildArgs, targetDir, sdkRoot, ct);
                    if (ct.IsCancellationRequested) return;
                    if (buildRc != 0)
                    {
                        s_mainThreadQueue.Enqueue(() => s_statusText = $"构建失败（rc={buildRc}）：{buildOut}");
                        return;
                    }

                    s_mainThreadQueue.Enqueue(() => OpenProjectAndExit(targetDir));
                }
                catch (OperationCanceledException)
                {
                    // Project Manager closed while creation/build was running; child process already terminated.
                }
                catch (Exception ex)
                {
                    s_mainThreadQueue.Enqueue(() => s_statusText = "创建异常：" + ex.Message);
                }
                finally
                {
                    Volatile.Write(ref s_creating, 0);
                }
            }, ct);
        }

        private static string FindProjectCliScript(string sdkRoot)
        {
            if (!string.IsNullOrEmpty(sdkRoot))
            {
                foreach (string dir in new[] { "tools", "Tools" })
                {
                    string cand = Path.Combine(sdkRoot, dir, "cascaded_project.py");
                    if (File.Exists(cand)) return cand;
                }
            }
            string asmDir = Path.GetDirectoryName(typeof(ProjectManagerShell).Assembly.Location) ?? string.Empty;
            for (var cur = new DirectoryInfo(asmDir); cur != null; cur = cur.Parent)
            {
                foreach (string dir in new[] { "tools", "Tools" })
                {
                    string cand = Path.Combine(cur.FullName, dir, "cascaded_project.py");
                    if (File.Exists(cand)) return cand;
                }
            }
            return null;
        }

        private static (int ExitCode, string Output) RunPythonTool(List<string> args, string workDir, string sdkRoot, CancellationToken ct)
        {
            ct.ThrowIfCancellationRequested();
            var psi = new ProcessStartInfo
            {
                FileName = "python",
                WorkingDirectory = !string.IsNullOrEmpty(workDir) && Directory.Exists(workDir)
                    ? workDir
                    : Environment.CurrentDirectory,
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true,
            };
            foreach (string a in args) psi.ArgumentList.Add(a);
            if (!string.IsNullOrEmpty(sdkRoot))
                psi.Environment["CASCADED_ENGINE_SDK"] = sdkRoot;

            using var proc = Process.Start(psi) ?? throw new InvalidOperationException("无法启动 python");
            lock (s_procLock)
            {
                s_activeToolProcess = proc;
                if (ct.IsCancellationRequested)
                {
                    try { proc.Kill(entireProcessTree: true); } catch (Exception) { }
                    ct.ThrowIfCancellationRequested();
                }
            }
            try
            {
                var errTask = proc.StandardError.ReadToEndAsync();
                string stdout = proc.StandardOutput.ReadToEnd();
                string stderr = errTask.GetAwaiter().GetResult();
                proc.WaitForExit();
                string combined = string.IsNullOrWhiteSpace(stderr) ? stdout : (stderr + "\n" + stdout);
                return (proc.ExitCode, combined.Trim());
            }
            finally
            {
                lock (s_procLock)
                {
                    if (ReferenceEquals(s_activeToolProcess, proc))
                        s_activeToolProcess = null;
                }
            }
        }

        private static void RevealInExplorer(string path)
        {
            if (!Directory.Exists(path)) return;
            try
            {
                Process.Start(new ProcessStartInfo
                {
                    FileName = "explorer.exe",
                    Arguments = $"\"{path}\"",
                    UseShellExecute = true,
                });
            }
            catch (Exception ex)
            {
                s_statusText = "无法打开资源管理器：" + ex.Message;
            }
        }

        private static void StartFolderPickerAsync(string title, string initialDir, Action<string> onPicked)
        {
            if (!NativeDialogsAllowed) return;
            if (Interlocked.CompareExchange(ref s_pickingFolder, 1, 0) != 0) return;
            var thread = new Thread(() =>
            {
                try
                {
                    string selected = RunPowerShellFolderPicker(title, initialDir);
                    if (!string.IsNullOrWhiteSpace(selected))
                    {
                        s_mainThreadQueue.Enqueue(() => onPicked(selected));
                    }
                }
                catch (Exception ex)
                {
                    s_mainThreadQueue.Enqueue(() => s_statusText = "文件夹选择器失败：" + ex.Message);
                }
                finally
                {
                    Volatile.Write(ref s_pickingFolder, 0);
                }
            });
            thread.IsBackground = true;
            if (OperatingSystem.IsWindows())
                thread.SetApartmentState(ApartmentState.STA);
            thread.Start();
        }

        private static string RunPowerShellFolderPicker(string title, string initialDir)
        {
            string safeTitle = string.IsNullOrWhiteSpace(title) ? "选择文件夹" : title;
            string safeInit = (!string.IsNullOrWhiteSpace(initialDir) && Directory.Exists(initialDir))
                ? initialDir
                : string.Empty;
            const string script =
                "Add-Type -AssemblyName System.Windows.Forms; " +
                "$d = New-Object System.Windows.Forms.FolderBrowserDialog; " +
                "$d.Description = $env:PM_PICK_TITLE; " +
                "$d.UseDescriptionForTitle = $true; " +
                "if ($env:PM_PICK_INIT) { $d.SelectedPath = $env:PM_PICK_INIT }; " +
                "if ($d.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) { Write-Output $d.SelectedPath }";

            var psi = new ProcessStartInfo
            {
                FileName = "powershell",
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true,
            };
            psi.Environment["PM_PICK_TITLE"] = safeTitle;
            psi.Environment["PM_PICK_INIT"] = safeInit;
            psi.ArgumentList.Add("-NoProfile");
            psi.ArgumentList.Add("-STA");
            psi.ArgumentList.Add("-Command");
            psi.ArgumentList.Add(script);
            using var proc = Process.Start(psi);
            if (proc == null) return null;
            var errTask = proc.StandardError.ReadToEndAsync();
            string stdout = proc.StandardOutput.ReadToEnd();
            _ = errTask.GetAwaiter().GetResult();
            proc.WaitForExit();
            return proc.ExitCode == 0 ? stdout.Trim() : null;
        }

        private static string RectText(ItemRect? rect)
        {
            if (rect is not { } r) return "-";
            return string.Format(CultureInfo.InvariantCulture, "{0:F2},{1:F2},{2:F2},{3:F2}",
                r.x, r.y, r.width, r.height);
        }

        internal static Dictionary<string, object> AgentShellSnapshot() => new()
        {
            ["pm_active"] = s_active ? 1 : 0,
            ["pm_tab"] = s_tab,
            ["pm_recent_count"] = s_recent.Count,
            ["pm_creating"] = Volatile.Read(ref s_creating),
            ["pm_handoff_pid"] = s_handoffPid,
            ["pm_status"] = s_statusText ?? string.Empty,
            ["pm_new_name"] = s_newName ?? string.Empty,
            ["pm_new_dir"] = s_newParentDir ?? string.Empty,
            ["pm_template"] = s_template ?? string.Empty,
            ["pm_recent_tab_rect"] = RectText(s_recentTabRect),
            ["pm_create_tab_rect"] = RectText(s_createTabRect),
            ["pm_name_input_rect"] = RectText(s_nameInputRect),
            ["pm_dir_input_rect"] = RectText(s_dirInputRect),
            ["pm_template_empty_rect"] = RectText(s_templateEmptyRect),
            ["pm_template_2d_rect"] = RectText(s_template2dRect),
            ["pm_template_3d_rect"] = RectText(s_template3dRect),
            ["pm_create_open_btn_rect"] = RectText(s_createOpenBtnRect),
            ["pm_open_selected_rect"] = RectText(s_openSelectedRect),
            ["pm_first_recent_rect"] = RectText(s_firstRecentRect),
        };

        private delegate void BindTableDelegate(byte* table);

        private static void BindInterface(EngineApiMirror* api, uint interfaceId, string name, BindTableDelegate bind,
            out void* instance)
        {
            instance = null;
            uint size = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, 0, null, null);
            if (size == 0)
                throw new InvalidOperationException($"取 {name} 函数表失败：编号 {interfaceId} 未登记");
            byte* table = stackalloc byte[(int)size];
            void* instanceLocal = null;
            uint written = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, size, table, &instanceLocal);
            instance = instanceLocal;
            if (written != size || (name == "IImGui" && instance == null))
                throw new InvalidOperationException($"取 {name} 函数表失败：写入 {written}/{size} 字节");
            bind(table);
        }
    }
}
