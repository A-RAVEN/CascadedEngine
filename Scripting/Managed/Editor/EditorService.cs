// editor-window-panel 任务 1.2 / 1.3 / 1.5 / 1.6：编辑器服务（D1 / D3 / D4 / D5 / D6 / D2）。
//
// 线程模型（D1）：
//   - **一个后台监听线程**：HttpListener 接收（静态文件 + /ws 升级）、WebSocket 收帧、JSON 形状校验、
//     入 ConcurrentQueue；发送也在这个线程（只发，不碰引擎）。该线程**不调用任何引擎绑定 API**。
//   - **引擎调用全部在引擎主线程的 Host.Tick**：drain 队列 → 执行命令（经生成绑定表面）→ 结果/事件写回
//     各客户端发送队列。窗口尺寸/关闭回调也在主线程触发，同样只改队列与服务自己的状态。
//   - **Host.Shutdown**：停监听、断客户端、join 监听线程、关闭 WebView2 控制器与窗口，全部先于
//     hostfxr_close（Host.Shutdown 里第一步调本类的 Shutdown）。
//
// 门控：CASCADED_EDITOR=1。默认不设时 Tick 直接返回：不建线程、不建窗口、不占端口、不打日志。
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.WebSockets;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Scripting.Generated.Bindings.Cawindow;
using Scripting.Generated.Bindings.CsScript;

namespace Scripting.Managed.Editor
{
    // Network markers, CEF and the frame callback share one diagnostics file.
    // Keep a block intact and never replay a write that may already have started.
    internal static class EditorReadings
    {
        private static readonly object Gate = new();

        internal static void Append(string path, string text)
        {
            byte[] bytes = Encoding.UTF8.GetBytes(text);
            lock (Gate)
            {
                FileStream file;
                for (int attempt = 0; ; ++attempt)
                {
                    try
                    {
                        file = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.Read);
                        break;
                    }
                    catch (IOException ex) when ((ex.HResult & 0xffff) == 32 && attempt < 6)
                    {
                        Thread.Sleep(1 << attempt);
                    }
                }
                using (file) file.Write(bytes);
            }
        }
    }

    /// <summary>一个已升级的 WebSocket 客户端。发送队列由监听线程消费；主线程只入队。</summary>
    internal sealed class EditorClient
    {
        internal int Id;
        internal WebSocket Socket;
        internal string Remote = string.Empty;
        internal readonly ConcurrentQueue<string> SendQueue = new ConcurrentQueue<string>();
        internal Task<WebSocketReceiveResult> ReceiveTask;
        internal Task SendTask;
        internal readonly byte[] Buffer = new byte[8192];
        internal readonly MemoryStream ReceiveBuffer = new MemoryStream();
        internal bool Handshaken;
        internal int AssetSequence;
        internal long LastGesture;
        internal volatile bool CloseAfterSend;
        internal volatile bool Closed;
    }

    internal sealed class UndoRecord
    {
        internal string Command = string.Empty; // set-title / set-size
        internal string Title = string.Empty;
        internal int Width;
        internal int Height;
    }

    internal sealed class EditorObject
    {
        internal int Id;
        internal IWindow Window;
        internal UndoRecord Undo;
    }

    internal static class EditorService
    {
        internal const int DefaultPort = 18390;
        internal const int DefaultPanelWidth = 320;
        // 底部资产浏览器 dock 的默认高（design D9 / 照 DefaultPanelWidth 先例）：配置项默认值，
        // CASCADED_EDITOR_DOCK_HEIGHT 可配（范围 1..客户区高-1，上界在 ApplyLayout 校验并越界禁用）。
        // 240 的依据：够显资产表头 + 5 行预置资产（VulkanShaderLibrary.shLib / D3D12ShaderLibrary.shLib /
        // CSharpProbe/*.res 三行探针残留），且给场景视口留下 720-240=480 的高度。
        internal const int DefaultDockHeight = 240;
        // 窗口初始尺寸：布局默认值（不是配置项、不是上下限；够放面板与视口，测试与人工目检都用它）。
        private const int InitialWindowWidth = 1280;
        private const int InitialWindowHeight = 720;

        // 状态：0 未启动；1 监听已起（下一帧建窗）；2 运行；3 失败禁用；4 已关闭
        private static int s_state;
        private static bool s_started;
        private static int s_port;
        /// <summary>当前监听端口（未启动时为 0）；供编辑器只读拓扑页入口拼 URL。</summary>
        internal static int ListeningPort => s_port;
        private static int s_panelWidth;
        private static int s_dockHeight;
        private static int s_tick;
        private static string s_error = string.Empty;
        private static string s_dataFolder = string.Empty;
        private static string s_readingsPath = string.Empty;

        private static IWindowSystem s_system;
        private static HttpListener s_listener;
        private static Thread s_listenerThread;
        private static volatile bool s_listenerStop;
        private static readonly List<EditorClient> s_clients = new List<EditorClient>();
        private static readonly object s_clientsLock = new object();
        private static int s_nextClientId = 1;

        private static readonly ConcurrentQueue<EditorInbound> s_inbound = new ConcurrentQueue<EditorInbound>();
        private static readonly Dictionary<int, EditorObject> s_objects = new Dictionary<int, EditorObject>();
        private static readonly HashSet<int> s_invalidated = new HashSet<int>();
        private static int s_nextObjectId = 1;
        private static int s_invalidatedCount;

        private static EditorWindow s_window;
        private static EditorSceneView s_scene;
        // 渲染原型窗（spike 模式专用；与三分区的 s_window 二选一）。
        private static SpikeWindow s_spikeWindow;
        // 抓窗钩子的进度游标（5.4 加固）：帧转发数/对账数一变化就主动补抓一张，避免只靠 0.5s 周期
        // 而抓到"导航后、第一帧到达前"的空 canvas（实测 Vulkan 侧两次抓窗都是空帧）。
        private static int s_spikeCaptureFrames;
        private static int s_spikeCaptureMatched;
        private static bool s_shellClosed;
        private static long s_windowSelf;
        private static int s_lastLayoutWidth = -1;
        private static int s_lastLayoutHeight = -1;

        // 原生调用计数：s_nativeCalls 是服务全部引擎调用；s_cmdCalls 只统计"最近一条命令执行期间"的调用，
        // 供 3.2 ③④ 断言"未知/失效编号零原生调用"（渲染每帧都会调用引擎，不能用总数做增量判据）。
        private static int s_nativeCalls;
        private static int s_cmdCalls;
        private static bool s_inCommand;
        private static int s_lastCommandRequest;
        private static string s_lastCommandName = string.Empty;
        // 已执行命令的累计条数（asset-browser-v2 3.1：测试用它证明「刷新确实重发了 list-assets」——
        // cmdRequest 是各客户端自己的 requestId，跨连接不可比较大小）。
        private static long s_commandCount;

        private static bool s_staticErrorLogged;
        private static bool s_staticRootLogged;
        // dock 页面缺失只写一行日志（与上面的面板资源缺失分开记，两类缺失的原因与处置不同）。
        private static bool s_dockStaticErrorLogged;
        // 渲染原型页面缺失同样只写一行（editor-web-render-spike 1.2）。
        private static bool s_spikeStaticErrorLogged;
        // RENDER-02：动画拓扑页（anim-graph.html）缺失诊断日志只写一行。
        private static bool s_animGraphStaticErrorLogged;

        // 资产浏览（editor-asset-browser）：上次成功枚举的条目路径快照（null = 还没成功枚举过）。
        // 每次成功枚举与它比对，有增删就广播 assets-changed（design D5：v1 不轮询，差异靠枚举发现）。
        private static HashSet<string> s_lastAssetPaths;
        private static HashSet<string> s_lastAssetDirectories;
        private static int s_listedAssetCount, s_listedVisibleCount, s_listedOutsideShaders;
        // asset-browser-v2 1.2：每库模块数读数（提取链读数，测试用它对照 DOM 子行数；键见下）。
        private static readonly Dictionary<string, string> s_assetModuleReadoutKeys =
            new Dictionary<string, string>(StringComparer.Ordinal)
            {
                [EditorSourceDisplay.VulkanShaderLibraryPath] = "asset_modules_vulkan",
                [EditorSourceDisplay.D3D12ShaderLibraryPath] = "asset_modules_d3d12",
            };
        private static readonly Dictionary<string, int> s_assetModuleCounts =
            new Dictionary<string, int>(StringComparer.Ordinal);

        // ---- agent 三命令（editor-agent-control 1.1 / PROTOCOL.md 2.8）----
        // 这三条不能在本 tick 同步完成：捕获 / 注入 / C++ 读数都在 C++ 侧，而 C++ 的帧要等本 tick 的
        // `Host.Tick` 返回之后才跑。所以命令先经 `AgentChannel` 写一条请求，应答在**下一个 tick** 收齐后
        // 再把 result 发回该 requestId（协议语义不变：result 仍按 requestId 配对）。
        private sealed class PendingAgentCommand
        {
            internal int RequestId;
            internal EditorClient Client;
            internal string Command = string.Empty;
            internal string Window = string.Empty;
            internal int ChannelId;
            internal DateTime Deadline;
            /// <summary>ui-query 的 shell 组：受理命令那个 tick 的快照（应答晚一 tick 也不混新状态）。</summary>
            internal Dictionary<string, object> Shell = new Dictionary<string, object>(StringComparer.Ordinal);
        }

        private static readonly List<PendingAgentCommand> s_pendingAgent = new List<PendingAgentCommand>();
        // 应答超时：6000 ms 取既有先例（`Test/GPUBackendTester/Main.cpp` 的 6000ms 帧等待、
        // PROTOCOL.md 7.4 的 E_WEBCANVAS_NOLINE 同值）—— C++ 侧正常下一帧就应答，6000 ms 留足慢路径。
        private const int AgentResponseTimeoutMs = 6000;
        // 上一次 ui-query 的应答（`selftest=stale-query` 的红态：原样回上一次缓存，tick 落后）。
        private static int s_lastQueryTick = -1;
        private static Dictionary<string, object> s_lastQueryCpp;
        private static Dictionary<string, object> s_lastQueryShell;
        private static Dictionary<string, object> s_lastQueryPage;

        internal static bool Enabled => Environment.GetEnvironmentVariable("CASCADED_EDITOR") == "1";
        internal static bool Running => s_state == 2;
        // The ImGui host selects this once per session. Startup and shutdown signals
        // share the readings file with frame diagnostics and must remain unconditional.
        internal static bool FrameDiagnostics { get; private set; } = true;
        internal static bool FrameReadingsDue { get; private set; } = true;
        private static bool s_perFrameReadings = true;
        private static long nextReadings;
        private static GameScriptCompiler compiler;
        private static string compilerError;
        internal static string ScriptStatus => compiler?.Status ?? compilerError ?? "游戏脚本 · 启动版本";
        private static ProjectShaderSession shaderSession;
        internal static GameScriptCompiler Compiler => compiler;
        private static EditorAssetReimporter assetReimporter;
        internal static EditorAssetReimporter AssetReimporter => assetReimporter;
        internal static bool AdvanceScripts()
        {
            bool reloaded = compiler != null && shaderSession.Tick(compiler);
            if (reloaded)
            {
                // Newly loaded game assembly may register optional package reimporters (e.g. AudioAutoReimporter).
                assetReimporter?.RequestFullRescan();
            }
            return reloaded;
        }

        // ---- 仅后端模式（imgui-asset-browser 1.1 / design D1）----
        // 门控 `CASCADED_EDITOR_SHELL=off`（默认 on）：HTTP/WS 监听、`list-assets`/`assets-changed` 协议、
        // 源显示注册全部照常，只是**不建 WebView2 壳窗与控制器**。给「服务只供数、界面由别处承载」的
        // 用法（本 change 的 ImGui 资产浏览器探针就是这种）用；off 时状态机仍走到运行态并有正读数。
        //
        // editor-imgui-shell 1.1 / design D2：`CASCADED_EDITOR_UI=imgui` 时**强制**仅后端（不建 WebView2
        // 编辑器壳窗，界面由 C++ 帧宿主 + C# `ImGuiEditorShell` 承载）—— 即使显式设了 SHELL=on 也不建窗；
        // 读数里的 `shell=off` 如实反映这次强制。
        internal static bool ImGuiShellEnabled => ImGuiEditorShell.Enabled;

        /// <summary>
        /// 校验 `CASCADED_EDITOR_UI`（editor-imgui-shell 1.1 / design D2）：不设 = webview 默认；
        /// 只认 `webview` / `imgui`（不区分大小写），其余值明确禁用 —— 不静默当 webview。
        /// </summary>
        private static bool TryReadUiMode(out string error)
        {
            error = string.Empty;
            string text = Environment.GetEnvironmentVariable(ImGuiEditorShell.UiVariable);
            if (string.IsNullOrEmpty(text))
            {
                return true;
            }
            if (string.Equals(text, "webview", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(text, "imgui", StringComparison.OrdinalIgnoreCase))
            {
                return true;
            }
            error = ImGuiEditorShell.UiVariable + "=\"" + text + "\" 非法（只认 webview / imgui）";
            return false;
        }

        internal static bool ShellEnabled =>
            !ImGuiShellEnabled &&
            !string.Equals(Environment.GetEnvironmentVariable("CASCADED_EDITOR_SHELL"), "off",
                StringComparison.OrdinalIgnoreCase);

        /// <summary>
        /// 仅后端门控的红态构造器（默认空 = 零行为）。两个值只服务于「1.1 的判据能变红」：
        ///   * `ignore-off`：ShellEnabled=off 时仍建壳（模拟「门控没生效」的回归）→ 窗口枚举判红；
        ///   * `stay-starting`：就绪读数退回旧判据（窗非空才算 running）→ off 时读数停在 starting，判红。
        /// 与 `CASCADED_EDITOR_SELFTEST` 同一口径：只在测试显式设置时生效，生产路径不受影响。
        /// </summary>
        internal static string ShellSelftest =>
            Environment.GetEnvironmentVariable("CASCADED_EDITOR_SHELL_SELFTEST") ?? string.Empty;

        /// <summary>这一帧允许建壳窗（正常 = 门控 on；`ignore-off` 自检下 off 也建，用于构造红态）。
        /// UI=imgui 时永远不建 WebView2 壳窗（强制仅后端，界面由 ImGui 壳承载）。</summary>
        private static bool CreateWindowAllowed =>
            !ImGuiShellEnabled && (ShellEnabled || ShellSelftest == "ignore-off");

        // ---- 渲染原型（editor-web-render-spike 2.2）----
        // 原型门控默认关：`CASCADED_EDITOR_SPIKE=web-render` 时服务起"全客户区单控制器"原型窗，
        // 加载 spike.html；不设时走既有三分区编辑器，行为一行不变。
        internal static bool SpikeEnabled =>
            Environment.GetEnvironmentVariable("CASCADED_EDITOR_SPIKE") == "web-render";
        internal static string SpikeSelftest =>
            Environment.GetEnvironmentVariable("CASCADED_EDITOR_SPIKE_SELFTEST") ?? string.Empty;
        // 原型独立端口 18393：避开 18390（默认）/18391（TestEditorWindowPanel）/18392（TestEditorAssetBrowser）。
        internal const int SpikeDefaultPort = 18393;

        /// <summary>引擎调用计数（EditWindow / 服务内部每个绑定表面调用后都记一次）。</summary>
        internal static void NoteNativeCall()
        {
            ++s_nativeCalls;
            if (s_inCommand)
            {
                ++s_cmdCalls;
            }
        }

        internal static void NoteCommandCall()
        {
            ++s_cmdCalls;
        }

        /// <summary>每帧由 Host.Tick（主线程）调用。绑定完成后的第一帧起监听，第二帧建窗。</summary>
        internal static void Tick(IWindowSystem system, ScriptRenderBackend backend, bool renderBound)
        {
            // M11：测试跑完主动停服务（不依赖清环境变量），隔离后续用例。放在门控判断之前 ——
            // 测试通常先清 CASCADED_EDITOR 再置 STOP=1，此时 Enabled 已经是 false。
            if (Environment.GetEnvironmentVariable("CASCADED_EDITOR_STOP") == "1")
            {
                Stop("测试请求停止（CASCADED_EDITOR_STOP=1）");
                return;
            }
            if (!Enabled || s_state == 3 || s_state == 4)
            {
                return;
            }
            s_system = system;
            ++s_tick;

            if (s_state == 0)
            {
                s_state = 1;
                StartService();
                return;
            }
            if (s_state == 1)
            {
                s_state = 2;
                if (ProjectManagerShell.Enabled)
                {
                    ProjectManagerShell.Start();
                    if (!ProjectManagerShell.Active)
                    {
                        Disable("工程管理器启动失败：" + ProjectManagerShell.LastError);
                        return;
                    }
                    Host.LogFromEditor("[编辑器] 工程管理器模式（CASCADED_EDITOR_PROJECT_MANAGER=1）：仅启动内置 ImGui 工程管理器（零 CEF/项目脚本耦合）");
                    EmitReadings();
                }
                else if (CreateWindowAllowed)
                {
                    CreateEditorWindow(backend, renderBound);
                }
                else if (ImGuiShellEnabled)
                {
                    // editor-imgui-shell 1.1 / D2：UI=imgui ⇒ 仅后端供数 + 启 C# ImGui 壳（不建 WebView2 壳窗）。
                    // 壳要渲 SceneView 外部纹理，渲染后端必须已绑定；缺后端时**就地按需绑定**（与既有渲染探针
                    // 同一入口 `Host.DockingRenderBackend`），仍拿不到就明确禁用，不造空壳。
                    ScriptRenderBackend shellBackend = renderBound && backend != null ? backend : Host.DockingRenderBackend();
                    if (shellBackend == null)
                    {
                        Disable("UI=imgui 需要渲染后端表面（SceneView 外部纹理），渲染后端未绑定");
                        return;
                    }
                    ImGuiEditorShell.Start(shellBackend);
                    if (!ImGuiEditorShell.Active)
                    {
                        Disable("ImGui 壳启动失败：" + ImGuiEditorShell.LastError);
                        return;
                    }
                    string openedProject = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT");
                    if (!string.IsNullOrWhiteSpace(openedProject) &&
                        Environment.GetEnvironmentVariable("CASCADED_EDITOR_HEADLESS") != "1")
                    {
                        try { ProjectManagerStore.RecordOpened(openedProject); }
                        catch (Exception ex) { Host.LogFromEditor("[工程管理器] 记录最近工程失败：" + ex.Message); }
                    }
                    // ASSET-06 D4：拆分 ProjectShaderSession / GameScriptCompiler / EditorAssetReimporter 为独立异常隔离块，
                    // 无源稀疏工程下互不阻断，确保 EditorAssetReimporter 在无 CAResources/ 时也能正常启动并执行启动期水合。
                    if (TryResolveContentRoot(out var resRoot, out var content, out compilerError))
                    {
                        string effAssetRoot = ResolveEffectiveAssetRoot(resRoot, content, out _);
                        string projRoot = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(content)) ?? string.Empty;
                        try
                        {
                            shaderSession = new ProjectShaderSession(content, shellBackend.Native);
                        }
                        catch (Exception sex)
                        {
                            Host.LogFromEditor("[着色器会话] 初始化失败（不阻断资源热重载）：" + sex.Message);
                        }
                        try
                        {
                            compiler = new GameScriptCompiler(
                                content,
                                shaderSession?.Targets ?? Array.Empty<string>(),
                                ShouldSkipInitialScriptBuild());
                        }
                        catch (Exception cex)
                        {
                            compilerError = cex.Message;
                            Host.LogFromEditor("[脚本编译器] 初始化跳过/失败（不阻断资产浏览与水合）：" + cex.Message);
                        }
                        try
                        {
                            assetReimporter?.Dispose();
                            assetReimporter = new EditorAssetReimporter(
                                content,
                                effAssetRoot,
                                projectRootOverride: projRoot);
                        }
                        catch (Exception rex)
                        {
                            Host.LogFromEditor("[资产热重载] 启动双根监听/水合失败：" + rex.Message);
                        }
                    }
                    Host.LogFromEditor("[编辑器] ImGui 壳模式（CASCADED_EDITOR_UI=imgui）：仅后端供数（不建 WebView2 " +
                                       "壳窗）+ C# ImGuiEditorShell 已启动（SceneView/资产浏览器/Hierarchy/Console/Inspector）");
                    EmitReadings();
                }
                else
                {
                    // 仅后端模式（1.1）：不建壳窗/控制器，但状态机进入运行态 —— 下一帧起照常 drain 命令、
                    // 供 list-assets，并写正就绪读数（state=running + shell=off）。禁止停在 starting
                    // 与「还没建好」同形（design D1）。
                    Host.LogFromEditor("[编辑器] 仅后端模式（CASCADED_EDITOR_SHELL=off）：跳过 WebView2 壳窗，" +
                                       "HTTP/WS 监听与 list-assets/assets-changed 协议照常");
                    EmitReadings();
                }
                return;
            }
            if (s_state == 2)
            {
                // Keep a live snapshot for interactive inspection without polling CDP or writing every frame.
                long now = Environment.TickCount64;
                FrameReadingsDue = s_perFrameReadings || now >= nextReadings;
                if (FrameReadingsDue && !s_perFrameReadings) nextReadings = now + 1000;
                // agent 三命令（PROTOCOL.md 2.8）：把本 tick 的壳帧号写给 C++（ui-query 应答时原样回填，
                // 作为「同 tick 对账」的锚），再收上一条请求的应答。
                using (Profiler.Scope("Editor.ServiceEvents"))
                {
                    AgentChannel.PublishTick(s_tick);
                    PumpWindow();
                    DrainInbound();
                    PumpAgentChannel();
                }
                // editor-imgui-shell 3.1：ImGui 壳的每帧推进（捕获间隔配置重读等）。资产面板的推进仍由
                // `Host.Tick` 里更早那次 `AssetBrowserProbe.Tick` 完成（嵌入模式），不在这里重复泵。
                if (ProjectManagerShell.Enabled)
                {
                    ProjectManagerShell.Tick();
                }
                else if (ImGuiShellEnabled)
                {
                    if (assetReimporter != null)
                    {
                        assetReimporter.FlushMainThread(
                            playBusy: ImGuiEditorShell.IsPlayBusy,
                            onBrowserDirty: RefreshAssetBrowserIfConnected,
                            reloadGameAsset: ImGuiEditorShell.TryReloadExternalGameAsset,
                            reloadBinaryAsset: ReloadBinaryAssetIfRegistered,
                            canDeleteProductAndRelease: ImGuiEditorShell.CanDeleteMirrorProductAndRelease);
                    }
                    ImGuiEditorShell.Tick();
                }
                // 渲染原型：6000ms 没收到同帧回传 → E_WEBCANVAS_NOLINE（断链/缺回传判红）。
                if (SpikeEnabled)
                {
                    SpikeChannel.TickTimeout();
                }
                CheckObjectHealth();
                if (s_state == 2)
                {
                    RenderFrame();
                }
                if (FrameReadingsDue || s_state != 2) EmitReadings();
            }
        }

        // ------------------------------------------------------------------------------------
        // 启动 / 关闭
        // ------------------------------------------------------------------------------------

        private static bool ShouldSkipInitialScriptBuild()
        {
            if (!GameAssembly.Loaded) return false;
            if (!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("CASCADED_PROJECT_SHADER_STATUS"))) return false;
            string[] forceVars =
            {
                "CASCADED_FORCE_INITIAL_COMPILE",
                "CASCADED_SHADER_EDITOR_CASE",
                "CASCADED_RELOAD_ACCEPTANCE",
                "CASCADED_GAME_MODULE_EDITOR",
                "CASCADED_MESH_VIEWS",
                "CASCADED_VIEWPORT_RELOAD",
            };
            foreach (string key in forceVars)
            {
                string val = Environment.GetEnvironmentVariable(key);
                if (!string.IsNullOrEmpty(val) && val != "0") return false;
            }
            return true;
        }

        private static void StartService()
        {
            s_started = true;
            // 读数落盘（不依赖 --headless 的 stdout 重定向）：测试给一个文件路径，每帧追加一行。
            // 可见窗口模式（不带 --headless）也能读到读数行；未设置时只走宿主日志。
            s_readingsPath = Environment.GetEnvironmentVariable("CASCADED_EDITOR_READINGS_FILE") ?? string.Empty;
            bool explicitDiagnostics = Environment.GetEnvironmentVariable("CASCADED_EDITOR_FRAME_DIAGNOSTICS") == "1";
            bool cdpOptIn = explicitDiagnostics ||
                !string.IsNullOrEmpty(Environment.GetEnvironmentVariable(CefPanelHost.CdpPortVariable));
            FrameDiagnostics = !ImGuiShellEnabled || cdpOptIn;
            s_perFrameReadings = !ImGuiShellEnabled || explicitDiagnostics;
            FrameReadingsDue = true;
            nextReadings = Environment.TickCount64 + 1000;
            // 渲染原型通道（PROTOCOL.md §7）：只有门控开着才识别那三类消息；关着时它们按未知类型回
            // E_BAD_MESSAGE，既有面板行为不变。每次启动清一次通道状态。
            EditorProtocol.SpikeMessagesEnabled = SpikeEnabled;
            SpikeChannel.Reset();
            s_spikeCaptureFrames = 0;
            s_spikeCaptureMatched = 0;
            // 1.11：记录程序集位置与 BaseDirectory，供"静态根为什么解析成这个绝对路径"核对
            //（hostfxr 宿主下 BaseDirectory 实测为空字符串，静态根改由程序集目录解析）。
            Host.LogFromEditor("[编辑器] 程序集位置：" + typeof(EditorService).Assembly.Location +
                               "；AppContext.BaseDirectory=\"" + AppContext.BaseDirectory + "\"");
            // temp-dirs-to-workspace 1.3 读数键：托管侧统一临时根（惰性解析并缓存）。仓库外运行时解析抛
            // `InvalidOperationException`（文案含「找不到仓库根，请设 CASCADED_TMP_DIR」）→ 显式禁用并点名原因，
            // 不静默退回系统临时目录。
            string tmpRootManaged;
            try
            {
                tmpRootManaged = CascadedTemp.Root;
            }
            catch (Exception ex)
            {
                Disable("临时根解析失败：" + ex.Message);
                return;
            }
            LogServiceMarker("[编辑器] tmp_root_managed=" + tmpRootManaged);
            if (!TryReadPort(out string configError))
            {
                Disable("配置非法：" + configError);
                return;
            }
            if (!TryReadPanelWidth(out configError))
            {
                Disable("配置非法：" + configError);
                return;
            }
            if (!TryReadDockHeight(out configError))
            {
                Disable("配置非法：" + configError);
                return;
            }
            // editor-imgui-shell 1.1：UI 载体门控（webview 默认 / imgui）；写错明确禁用，不静默当 webview。
            if (!TryReadUiMode(out configError))
            {
                Disable("配置非法：" + configError);
                return;
            }
            // editor-code-source-display D1：源显示的**生产注册点**（钉死真实 shLib 路径 + 注册 C# 显示资源）。
            // 门控 `CASCADED_EDITOR_SOURCE_DISPLAY` 默认 on；off 时这里什么都不注册（内容根源文件叶子照旧枚举）。
            // unified-content-resource-model D4：注册的 C# 显示资源是**游戏程序集** `GameScripts.dll`。
            // 用 LogServiceMarker：注册事实同时进读数文件，C++ 用例（TestCodeSourceDisplay）不依赖 stdout 重定向。
            if (ProjectManagerShell.Enabled)
            {
                LogServiceMarker("[编辑器] 工程管理器模式跳过源显示提供者注册");
            }
            else if (EditorSourceDisplay.EnsureRegistered())
            {
                LogServiceMarker("[编辑器] 源显示已注册：(shader-library, " +
                                 EditorSourceDisplay.VulkanShaderLibraryPath + ") / (shader-library, " +
                                 EditorSourceDisplay.D3D12ShaderLibraryPath + ") / (csharp-script, " +
                                 EditorSourceDisplay.CSharpAssemblyPath + ")");
            }
            else
            {
                LogServiceMarker("[编辑器] 源显示关闭（CASCADED_EDITOR_SOURCE_DISPLAY=off）：不注册源显示提供者");
            }
            s_dataFolder = Environment.GetEnvironmentVariable("CASCADED_EDITOR_WEBVIEW2_DATA");
            if (string.IsNullOrEmpty(s_dataFolder))
            {
                // 渲染原型用独立数据目录（D1：避开默认统一临时根下的 cascaded-editor-webview2，两个进程不抢锁）。
                s_dataFolder = Path.Combine(CascadedTemp.Root,
                    SpikeEnabled ? "cascaded-editor-webview2-spike" : "cascaded-editor-webview2");
            }
            if (ShellEnabled)
            {
                try
                {
                    Directory.CreateDirectory(s_dataFolder);
                }
                catch (Exception ex)
                {
                    Disable("WebView2 用户数据目录创建失败：" + ex.Message);
                    return;
                }
            }
            // 仅后端模式（1.1）：只记路径、**不创建**用户数据目录 —— 仅后端不需要 WebView2，目录失败也不该
            // 拖垮只供数的服务。`CASCADED_EDITOR_SHELL_SELFTEST=ignore-off` 的红态若走到建壳，WebView2
            // 会自己创建这个目录（所以路径必须仍然有值）。
            try
            {
                s_listener = new HttpListener();
                // 只绑 localhost（D3：不对外网）。
                s_listener.Prefixes.Add("http://localhost:" + s_port + "/");
                s_listener.Start();
            }
            catch (Exception ex)
            {
                Disable("HttpListener 启动失败（端口 " + s_port + "）：" + ex.GetType().Name + ":" + ex.Message);
                return;
            }
            s_listenerThread = new Thread(ListenerLoop)
            {
                IsBackground = true,
                Name = "编辑器监听线程",
            };
            s_listenerThread.Start();
            Host.LogFromEditor("[编辑器] 监听线程已启动：http://localhost:" + s_port + "/（面板宽 " +
                               s_panelWidth + "，dock 高 " + s_dockHeight + "，仅本机；门控 CASCADED_EDITOR=1）");
        }

        /// <summary>主动停服务（M11）：停监听、断客户端、join、关控制器与窗口；幂等。</summary>
        internal static void Stop(string reason)
        {
            Shutdown(reason);
        }

        /// <summary>Host.Shutdown 的第一步：停监听、断客户端、join 线程、关控制器与窗口（先于 hostfxr_close）。</summary>
        internal static void Shutdown(string reason)
        {
            if (!s_started || s_state == 4)
            {
                return; // 门控未开 / 已经关过：零行为、幂等
            }
            s_listenerStop = true;
            assetReimporter?.Dispose();
            assetReimporter = null;
            compiler?.Dispose();
            compiler = null;
            shaderSession = null;
            compilerError = null;
            try
            {
                s_listener?.Stop();
                s_listener?.Close();
            }
            catch (Exception)
            {
                // 关闭路径的异常不影响后续清理；下面 join 仍会执行。
            }
            lock (s_clientsLock)
            {
                foreach (EditorClient client in s_clients)
                {
                    try
                    {
                        client.Socket.Abort();
                    }
                    catch (Exception)
                    {
                    }
                }
                s_clients.Clear();
            }
            if (s_listenerThread != null && s_listenerThread.IsAlive)
            {
                s_listenerThread.Join(2000);
            }
            // editor-imgui-shell 3.1 / D7：ImGui 壳的关停落点 —— 资产面板控制器 Close + UDF 残留检查，
            // 场景外部纹理先放；先于引擎窗口与后端表面销毁（Host.Shutdown 也是先调本方法）。
            ImGuiEditorShell.Shutdown();
            ProjectManagerShell.Shutdown();
            if (s_scene != null)
            {
                s_scene.Dispose();
                s_scene = null;
            }
            if (s_window != null)
            {
                s_window.Close();
                try
                {
                    s_window.Window.CloseWindow();
                    s_window.Window.Dispose();
                }
                catch (Exception)
                {
                }
                s_window = null;
            }
            // 渲染原型窗：控制器关闭同样先于 hostfxr_close（Host.Shutdown 第一步调到这里）。
            if (s_spikeWindow != null)
            {
                s_spikeWindow.Close();
                try
                {
                    s_spikeWindow.Window.CloseWindow();
                    s_spikeWindow.Window.Dispose();
                }
                catch (Exception)
                {
                }
                s_spikeWindow = null;
            }
            s_shellClosed = false;
            s_objects.Clear();
            s_invalidated.Clear();
            s_lastAssetPaths = null;
            s_lastAssetDirectories = null;
            s_listedAssetCount = s_listedVisibleCount = s_listedOutsideShaders = 0;
            AssetThumbnails.ClearCache();
            s_sourceRootCache = null;
            s_assetRootCache = null;
            ContentRootCache = null;
            // 原型通道：服务关了就不再接受 spike 消息；读数状态清零（同一进程不会重复跑，但不留脏状态）。
            EditorProtocol.SpikeMessagesEnabled = false;
            SpikeChannel.Reset();
            s_state = 4;
            LogServiceMarker("[编辑器] 已关闭（" + reason + "）：监听已停、客户端已断、WebView2 控制器已关闭");
        }

        private static void Disable(string reason)
        {
            int stateBefore = s_state;
            s_error = reason;
            LogServiceMarker("[编辑器] 禁用：" + reason);
            Shutdown("失败禁用");
            s_state = 3;
            // 启动阶段的禁用（配置非法 / 监听失败 / 建窗失败）发生时，读数泵（state==2 才跑）还没跑过 ——
            // 用例与客户端只能在日志标记里看到原因，机器可读读数通道的 error 字段是空的。这里补发一行：
            // 判据要的是"原因点名"（如 CASCADED_EDITOR_DOCK_HEIGHT=0 非法 / 超出范围），不该取决于
            // 失败发生在哪一帧。state==2 的失败（dock 控制器/导航）那一帧本来就会发一行，不重复发。
            if (stateBefore < 2)
            {
                EmitReadings();
            }
        }

        /// <summary>
        /// 服务级标记行（入队/禁用/关闭）：除宿主日志外，门控开了读数文件时也追加进去 ——
        /// 这样可见窗口模式（不带 --headless、stdout 不重定向）下 C++ 用例仍能读到这些标记。
        /// </summary>
        internal static void LogServiceMarker(string text)
        {
            Host.LogFromEditor(text);
            if (s_readingsPath.Length != 0)
            {
                try
                {
                    EditorReadings.Append(s_readingsPath, text + "\n");
                }
                catch (Exception)
                {
                }
            }
        }

        private static bool TryReadPort(out string error)
        {
            error = string.Empty;
            string text = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PORT");
            if (string.IsNullOrEmpty(text))
            {
                s_port = SpikeEnabled ? SpikeDefaultPort : DefaultPort;
                return true;
            }
            if (!int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out s_port) ||
                s_port < 1 || s_port > 65535)
            {
                error = "CASCADED_EDITOR_PORT=\"" + text + "\" 非法（要求 1-65535 的整数）";
                return false;
            }
            return true;
        }

        private static bool TryReadPanelWidth(out string error)
        {
            error = string.Empty;
            string text = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PANEL_WIDTH");
            if (string.IsNullOrEmpty(text))
            {
                s_panelWidth = DefaultPanelWidth;
                return true;
            }
            if (!int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out s_panelWidth) ||
                s_panelWidth < 1)
            {
                error = "CASCADED_EDITOR_PANEL_WIDTH=\"" + text + "\" 非法（要求正整数像素）";
                return false;
            }
            return true;
        }

        /// <summary>
        /// 读 dock 高（design D9）：默认 DefaultDockHeight=240，CASCADED_EDITOR_DOCK_HEIGHT 可配。
        /// 这里只校"是不是正整数"（与 TryReadPanelWidth 同口径）；上界 1..客户区高-1 在
        /// EditorWindow.ApplyLayout 里按真实客户区校验并越界禁用（不 clamp）。
        /// </summary>
        private static bool TryReadDockHeight(out string error)
        {
            error = string.Empty;
            string text = Environment.GetEnvironmentVariable("CASCADED_EDITOR_DOCK_HEIGHT");
            if (string.IsNullOrEmpty(text))
            {
                s_dockHeight = DefaultDockHeight;
                return true;
            }
            if (!int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out s_dockHeight) ||
                s_dockHeight < 1)
            {
                error = "CASCADED_EDITOR_DOCK_HEIGHT=\"" + text + "\" 非法（要求正整数像素）";
                return false;
            }
            return true;
        }

        // ------------------------------------------------------------------------------------
        // 建窗（1.6）
        // ------------------------------------------------------------------------------------

        private static void CreateEditorWindow(ScriptRenderBackend backend, bool renderBound)
        {
            if (s_system == null)
            {
                Disable("IWindowSystem 表面未绑定");
                return;
            }
            // 渲染原型（spike 模式）：单全窗 WebView2 控制器，不需要托管侧渲染后端（渲染在 C++ 侧）。
            if (SpikeEnabled)
            {
                CreateSpikeWindow();
                return;
            }
            if (!renderBound || backend == null)
            {
                // D11：渲染后端表面未绑定/不可用 ⇒ 明确报错并禁用，不静默降级、不造空壳 scene view。
                Disable("渲染后端表面未绑定（D11：编辑器禁用，不出现空壳 scene view）");
                return;
            }
            string navigationTarget = "http://localhost:" + s_port + "/";
            // 底部 dock 的独立页面（editor-asset-browser 3.1 / D6）：与右面板 index.html 分离。
            string dockNavigationTarget = "http://localhost:" + s_port + "/assets.html";
            EditorWindow window = EditorWindow.Create(s_system, InitialWindowWidth, InitialWindowHeight,
                s_panelWidth, s_dockHeight, navigationTarget, dockNavigationTarget, s_dataFolder, out string error);
            if (window == null)
            {
                Disable("创建编辑器窗口失败：" + error);
                return;
            }
            s_window = window;
            s_windowSelf = (long)window.Window.NativeSelf;
            RegisterWindowCallbacks();
            RegisterObject(window.Window);
            s_scene = new EditorSceneView(backend, window.Window);
            // D9：初始建图就按三分区的视口高（客户区高 − dock 高），不靠尺寸回调补。
            if (!s_scene.Build(window.ViewportWidth, window.ViewportHeight))
            {
                Disable("scene view 建图失败：" + s_scene.LastError);
                return;
            }
            s_lastLayoutWidth = window.ViewportWidth;
            s_lastLayoutHeight = window.ClientHeight;
            Host.LogFromEditor("[编辑器] 窗口已创建（单窗口三分区：视口 " + window.ViewportWidth + "x" +
                               window.ViewportHeight + " + 检查器 " + window.PanelWidth + "x" +
                               window.ViewportHeight + " + dock " + window.ClientWidth + "x" + window.DockHeight +
                               "，模式 main-thread，hwnd=0x" + ((long)window.Hwnd).ToString("X") +
                               "，windowSelf=0x" + s_windowSelf.ToString("X") + "）");
        }

        /// <summary>
        /// 渲染原型窗（spike 模式）：全客户区单 WebView2 控制器加载 spike.html。页面自检模式经 URL 查询串
        /// 传给网页（hide-canvas / local-red / no-line）；skip-native-render 是 C++ 侧开关，不传给网页。
        /// </summary>
        private static void CreateSpikeWindow()
        {
            string navigationTarget = "http://localhost:" + s_port + "/spike.html" + SpikeSelftestQuery();
            string capturePath = Environment.GetEnvironmentVariable("CASCADED_EDITOR_SPIKE_CAPTURE") ?? string.Empty;
            SpikeWindow window = SpikeWindow.Create(s_system, InitialWindowWidth, InitialWindowHeight,
                navigationTarget, s_dataFolder, capturePath, out string error);
            if (window == null)
            {
                Disable("创建渲染原型窗口失败：" + error);
                return;
            }
            s_spikeWindow = window;
            s_windowSelf = (long)window.Window.NativeSelf;
            Host.LogFromEditor("[渲染原型] 窗口已创建（全客户区单控制器 " + window.ClientWidth + "x" +
                               window.ClientHeight + "，hwnd=0x" + ((long)window.Hwnd).ToString("X") +
                               "，目标 " + navigationTarget + "，自检 " +
                               (SpikeSelftest.Length == 0 ? "-" : SpikeSelftest) + "）");
        }

        /// <summary>网页侧自检模式 → URL 查询串（只认三个网页侧模式；空/其它值不带查询串）。</summary>
        private static string SpikeSelftestQuery()
        {
            string mode = SpikeSelftest;
            if (mode == "hide-canvas" || mode == "local-red" || mode == "no-line")
            {
                return "?selftest=" + mode;
            }
            return string.Empty;
        }

        private static void RegisterWindowCallbacks()
        {
            if (s_system == null)
            {
                return;
            }
            try
            {
                s_system.SetWindowCloseCallback(OnWindowCloseCallback);
                NoteNativeCall();
                s_system.SetWindowSizeCallback(OnWindowSizeCallback);
                NoteNativeCall();
            }
            catch (Exception ex)
            {
                Disable("注册窗口回调失败：" + ex.GetType().Name + ":" + ex.Message);
            }
        }

        private static void OnWindowCloseCallback(IWindow window)
        {
            if (window == null || s_window == null || s_windowSelf == 0)
            {
                return;
            }
            if ((long)window.NativeSelf != s_windowSelf)
            {
                return;
            }
            EditorObject target = FindObjectByWindowSelf(s_windowSelf);
            if (target != null)
            {
                Invalidate(target, "目标窗口 close 回调");
            }
        }

        private static void OnWindowSizeCallback(IWindow window, float width, float height)
        {
            if (window == null || s_window == null || s_windowSelf == 0)
            {
                return;
            }
            if ((long)window.NativeSelf != s_windowSelf)
            {
                return;
            }
            SyncLayout((int)width, (int)height, "窗口尺寸回调");
        }

        private static void PumpWindow()
        {
            // 渲染原型：单控制器全窗（没有 dock 的第二控制器，也没有 scene view）。
            if (SpikeEnabled)
            {
                if (s_spikeWindow == null || s_shellClosed)
                {
                    return;
                }
                s_spikeWindow.Pump();
                if (s_spikeWindow.Error.Length != 0)
                {
                    Disable("渲染原型 WebView2 失败：" + s_spikeWindow.Error);
                }
                // 5.4 抓窗可靠性：不靠 0.5s 周期"撞"帧到达 —— 帧转发数与同源对账数只要推进，就主动排一次
                // 抓窗（SpikeWindow 内部延迟几帧再抓，保证合成器已经把 putImageData 的画面提上来）。
                // 覆盖写同一个 PNG：最后一次（三帧对账之后）留下的就是含特征图案的画面。
                if (s_spikeWindow.NavigationDone)
                {
                    if (SpikeChannel.FramesRelayed > s_spikeCaptureFrames)
                    {
                        s_spikeCaptureFrames = SpikeChannel.FramesRelayed;
                        s_spikeWindow.RequestCapture();
                    }
                    if (SpikeChannel.Matched > s_spikeCaptureMatched)
                    {
                        s_spikeCaptureMatched = SpikeChannel.Matched;
                        s_spikeWindow.RequestCapture();
                    }
                }
                return;
            }
            if (s_window == null || s_shellClosed)
            {
                return;
            }
            s_window.Pump();
            if (s_window.Error.Length != 0)
            {
                Disable("WebView2 贴附失败：" + s_window.Error);
                return;
            }
            // D9：第二控制器（资产浏览器 dock）有独立的错误通道 —— 第一控制器绿不等于整体绿。
            if (s_window.DockError.Length != 0)
            {
                Disable("资产浏览器 dock 失败：" + s_window.DockError);
            }
        }

        /// <summary>每帧提交 scene view（D11：编辑器开启期间每帧 SubmitGraph + WaitIdle）。</summary>
        private static void RenderFrame()
        {
            if (s_scene == null || s_shellClosed)
            {
                return;
            }
            if (!s_scene.RenderFrame())
            {
                Disable("scene view 渲染失败：" + s_scene.LastError);
            }
        }

        // ------------------------------------------------------------------------------------
        // 对象表（1.3 / 1.5）
        // ------------------------------------------------------------------------------------

        private static void RegisterObject(IWindow window)
        {
            int id = s_nextObjectId++;
            s_objects[id] = new EditorObject { Id = id, Window = window };
            Host.LogFromEditor("[编辑器] 登记对象 " + id + "（kind=window）");
        }

        private static EditorObject FindObjectByWindowSelf(long windowSelf)
        {
            foreach (EditorObject candidate in s_objects.Values)
            {
                try
                {
                    if ((long)candidate.Window.NativeSelf == windowSelf)
                    {
                        return candidate;
                    }
                }
                catch (Exception)
                {
                    // 表面已释放：交给 CheckObjectHealth 的失效路径处理。
                }
            }
            return null;
        }

        private static void CheckObjectHealth()
        {
            if (s_objects.Count == 0)
            {
                return;
            }
            var ids = new List<int>(s_objects.Keys);
            foreach (int id in ids)
            {
                if (!s_objects.TryGetValue(id, out EditorObject obj))
                {
                    continue;
                }
                bool shouldClose;
                try
                {
                    shouldClose = obj.Window.WindowShouldClose();
                    NoteNativeCall();
                }
                catch (ObjectDisposedException)
                {
                    Invalidate(obj, "表面已释放");
                    continue;
                }
                catch (IWindowException ex)
                {
                    Invalidate(obj, "绑定报告失效：错误码 " + ex.Code);
                    continue;
                }
                catch (Exception ex)
                {
                    Invalidate(obj, "读取关闭标志失败：" + ex.GetType().Name);
                    continue;
                }
                if (shouldClose)
                {
                    // 引擎 CloseWindow 不触发 GLFW close 回调（只置 should-close），所以这里每帧补一次检查；
                    // 用户点 X 的路径由 close 回调覆盖。两条路都走同一个失效函数。
                    Invalidate(obj, "目标窗口已请求关闭");
                }
            }
        }

        private static void Invalidate(EditorObject obj, string reason)
        {
            if (obj == null || !s_objects.Remove(obj.Id))
            {
                return;
            }
            s_invalidated.Add(obj.Id);
            ++s_invalidatedCount;
            if (s_window != null && obj.Window == s_window.Window)
            {
                // 单窗口单关闭路径（D2）：控制器与 scene view 随目标窗口一起结束。监听线程**继续运行** ——
                // 规范场景要求失效后客户端仍能拿到 E_OBJECT_INVALIDATED（不是连接被断开）。
                s_shellClosed = true;
                s_window.Close();
                if (s_scene != null)
                {
                    s_scene.Dispose();
                    s_scene = null;
                }
            }
            try
            {
                obj.Window.Dispose();
            }
            catch (Exception)
            {
            }
            Broadcast(EditorProtocol.BuildInvalidatedEvent(obj.Id));
            Host.LogFromEditor("[编辑器] 对象 " + obj.Id + " 已失效：" + Sanitize(reason));
        }

        private static void SyncLayout(int width, int height, string source)
        {
            if (s_window == null || width <= 0 || height <= 0)
            {
                return;
            }
            s_window.ApplyLayout(width, height);
            if (s_window.Error.Length != 0)
            {
                Disable("布局同步失败（" + source + "）：" + s_window.Error);
                return;
            }
            // D9：场景视口高 = 客户区高 − dock 高（ApplyLayout 已重算两个控制器的 Bounds）。
            if (s_scene != null && !s_shellClosed &&
                !s_scene.Resize(s_window.ViewportWidth, s_window.ViewportHeight))
            {
                Disable("scene view 改尺寸重建失败：" + s_scene.LastError);
                return;
            }
            if (width == s_lastLayoutWidth && height == s_lastLayoutHeight)
            {
                return;
            }
            s_lastLayoutWidth = width;
            s_lastLayoutHeight = height;
            // 外部改尺寸也要广播给面板（事件来源：窗口尺寸回调，D2）。
            EditorObject target = FindObjectByWindowSelf(s_windowSelf);
            if (target != null)
            {
                Broadcast(EditorProtocol.BuildChangedEvent(target.Id, new Dictionary<string, object>
                {
                    ["width"] = s_window.ClientWidth,
                    ["height"] = s_window.ClientHeight,
                }));
            }
        }

        // ------------------------------------------------------------------------------------
        // 命令执行（只在主线程）
        // ------------------------------------------------------------------------------------

        private static void DrainInbound()
        {
            while (s_inbound.TryDequeue(out EditorInbound inbound))
            {
                if (inbound.Kind == EditorInboundKind.Hello)
                {
                    SendWelcome(inbound.Client);
                }
                else if (inbound.Kind == EditorInboundKind.SpikeHello)
                {
                    // 原型页就绪：记录 spikePage=1，C++ 驱动据此开始推帧。
                    SpikeChannel.AcceptHello(inbound.Webgpu);
                }
                else if (inbound.Kind == EditorInboundKind.SpikeFrame)
                {
                    // C++ → C# → 原型页：登记待对账帧（含 6000ms 截止时间），再把原始 JSON 转发给其它客户端。
                    SpikeChannel.AcceptFrame(inbound.Frame);
                    BroadcastExcept(inbound.Client, inbound.Frame.RawJson);
                }
                else if (inbound.Kind == EditorInboundKind.SpikeReport)
                {
                    SpikeChannel.AcceptReport(inbound.Report);
                }
                else if (inbound.Command != null)
                {
                    ExecuteCommand(inbound.Client, inbound.Command);
                }
            }
        }

        private static void SendWelcome(EditorClient client)
        {
            var snapshots = new List<EditorObjectSnapshot>();
            foreach (EditorObject obj in s_objects.Values)
            {
                if (TrySnapshot(obj, out EditorObjectSnapshot snapshot, out _, out _))
                {
                    snapshots.Add(snapshot);
                }
            }
            Enqueue(client, EditorProtocol.BuildWelcome(snapshots));
        }

        private static void ExecuteCommand(EditorClient client, EditorCommand command)
        {
            s_cmdCalls = 0;
            ++s_commandCount;
            s_lastCommandRequest = command.RequestId;
            s_lastCommandName = command.Name;
            s_inCommand = true;
            try
            {
                if (command.Name == "list-objects")
                {
                    var snapshots = new List<EditorObjectSnapshot>();
                    foreach (EditorObject obj in s_objects.Values)
                    {
                        if (TrySnapshot(obj, out EditorObjectSnapshot snapshot, out _, out _))
                        {
                            snapshots.Add(snapshot);
                        }
                    }
                    Enqueue(client, EditorProtocol.BuildObjectsResult(command.RequestId, snapshots));
                    return;
                }

                if (command.Name == "list-assets")
                {
                    // 非对象作用域命令（PROTOCOL.md 2.3）：不查对象表，直接在**主线程命令执行内**枚举
                    // 资产根（design D3）。监听线程绝不碰这些门面 / 文件系统调用。
                    ExecuteListAssets(client, command);
                    return;
                }

                if (command.Name == "asset-authoring")
                {
                    try
                    {
                        if (!ImGuiEditorShell.Active) throw new InvalidOperationException("资产创作未启用");
                        if (!TryResolveContentRoot(out string resourceRoot, out string sourceRoot, out string problem))
                            throw new InvalidOperationException(problem);
                        string assetRoot = ResolveEffectiveAssetRoot(resourceRoot, sourceRoot, out bool splitRoots);
                        if (command.Directory != null && IsRestrictedAssetPath(command.Directory))
                            throw new InvalidOperationException("不能在构建或虚拟目录新建资产");
                        if (command.AssetAction == "create")
                        {
                            var creator = Assets.AssetTypeCapabilities.Find(command.TypeId, out _);
                            bool creatingDir = creator?.Descriptor.IsDirectory == true;
                            if ((creatingDir && IsRestrictedAssetPath(command.LeafName)) ||
                                (!creatingDir && command.LeafName != null &&
                                 command.LeafName.EndsWith(".shlib", StringComparison.OrdinalIgnoreCase)))
                                throw new InvalidOperationException("目标名称不能为构建或虚拟目录名");
                        }
                        if ((command.AssetAction == "rename" || command.AssetAction == "move" ||
                             command.AssetAction == "delete" || command.AssetAction == "reveal") &&
                            IsRestrictedAssetPath(command.DetailPath))
                            throw new InvalidOperationException("不能操作构建或虚拟目录中的条目");
                        if (command.AssetAction == "rename")
                        {
                            string owner = splitRoots
                                ? ResolveOwningRoot(assetRoot, sourceRoot, command.DetailPath, preferAssets: true)
                                : sourceRoot;
                            string candidatePath = Path.Combine(owner, (command.DetailPath ?? string.Empty).Replace('/', Path.DirectorySeparatorChar));
                            bool renamingDir = Directory.Exists(candidatePath);
                            if ((renamingDir && IsRestrictedAssetPath(command.NewName)) ||
                                (!renamingDir && command.NewName != null &&
                                 command.NewName.EndsWith(".shlib", StringComparison.OrdinalIgnoreCase)))
                                throw new InvalidOperationException("目标名称不能为构建或虚拟目录名");
                        }
                        var result = AssetAuthoring.Execute(client, command, assetRoot, sourceRoot, splitRoots);
                        Enqueue(client, EditorProtocol.BuildAuthoringResult(command.RequestId, result));
                    }
                    catch (Exception ex)
                    {
                        Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorAssetAuthoring, ex.Message));
                    }
                    return;
                }
                if (command.Name == "scene-asset-action")
                {
                    try
                    {
                        if (!ImGuiEditorShell.Active) throw new InvalidOperationException("场景编辑器未启用");
                        if (!TryResolveContentRoot(out string resourceRoot, out string sourceRoot, out string problem))
                            throw new InvalidOperationException(problem);
                        string assetRoot = ResolveEffectiveAssetRoot(resourceRoot, sourceRoot, out bool splitRoots);
                        bool isObj = command.DetailPath != null && command.DetailPath.EndsWith(".obj", StringComparison.OrdinalIgnoreCase);
                        bool isMesh = command.DetailPath != null && command.DetailPath.EndsWith(".mesh", StringComparison.OrdinalIgnoreCase);
                        string targetRoot = splitRoots
                            ? (isMesh ? assetRoot : (isObj ? sourceRoot : ResolveOwningRoot(assetRoot, sourceRoot, command.DetailPath, preferAssets: true)))
                            : sourceRoot;
                        var message = ImGuiEditorShell.ApplySceneAction(command.SceneGeneration, command.SceneAction,
                            targetRoot, command.DetailPath);
                        Enqueue(client, EditorProtocol.BuildSceneResult(command.RequestId, message));
                    }
                    catch (Exception ex)
                    {
                        Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorSceneEdit,
                            command.DetailPath + "：" + ex.Message));
                    }
                    return;
                }
                if (command.Name == "asset-details")
                {
                    // 非对象作用域命令（PROTOCOL.md 2.3 / 2.7）：详情按 kind 路由到显示提供者，同样只在
                    // 主线程命令执行内做（提供者要 stat / 查内容根）。
                    ExecuteAssetDetails(client, command);
                    return;
                }

                if (command.Name == "set-cef-mode")
                {
                    // RENDER-02 D3：单实例 CEF 面板模式切换（assets / anim-graph），单一真相源在 CefPanelHost。
                    if (command.CefMode == CefPanelHost.AnimGraphModeKey)
                    {
                        ImGuiEditorShell.EnsureAssetPanelVisible();
                        CefPanelHost.SetMode(CefPanelHost.PanelMode.AnimGraph);
                    }
                    else
                    {
                        CefPanelHost.SetMode(CefPanelHost.PanelMode.AssetBrowser);
                    }
                    Enqueue(client, EditorProtocol.BuildSetCefModeResult(command.RequestId, CefPanelHost.CurrentModeKey));
                    return;
                }

                if (command.Name == "anim-inspect")
                {
                    // ANIM-03 US4：只读动画拓扑自省（非对象作用域），主线程分发到 CLI 只读命令 anim.inspect。
                    ExecuteAnimInspect(client, command);
                    return;
                }

                if (command.Name == "ui-screenshot" || command.Name == "ui-action" || command.Name == "ui-query")
                {
                    // agent 三命令（editor-agent-control 1.1 / PROTOCOL.md 2.8）：门控关时零原生调用直接拒。
                    ExecuteAgentCommand(client, command);
                    return;
                }

                if (!TryResolve(command.ObjectId, out EditorObject target, out string errorCode,
                        out string errorMessage))
                {
                    Enqueue(client, EditorProtocol.BuildError(command.RequestId, errorCode, errorMessage));
                    return;
                }

                switch (command.Name)
                {
                    case "get-object":
                    {
                        if (!TrySnapshot(target, out EditorObjectSnapshot snapshot, out errorCode, out errorMessage))
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId, errorCode, errorMessage));
                            return;
                        }
                        Enqueue(client, EditorProtocol.BuildObjectResult(command.RequestId, snapshot));
                        return;
                    }
                    case "set-title":
                    {
                        if (!TryReadTitle(target, out string oldTitle, out errorCode, out errorMessage))
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId, errorCode, errorMessage));
                            return;
                        }
                        SetTitleCore(target, command.Title);
                        target.Undo = new UndoRecord { Command = "set-title", Title = oldTitle };
                        if (!TrySnapshot(target, out EditorObjectSnapshot snapshot, out errorCode, out errorMessage))
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId, errorCode, errorMessage));
                            return;
                        }
                        Enqueue(client, EditorProtocol.BuildObjectResult(command.RequestId, snapshot));
                        return;
                    }
                    case "set-size":
                    {
                        if (command.Width <= 0 || command.Height <= 0)
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                                EditorProtocol.ErrorInvalidArg, "set-size 的宽高必须 > 0"));
                            return;
                        }
                        // B2（工件修订）：宽度必须**大于面板宽**，否则左侧视口宽 ≤ 0（分栏没有渲染区）。
                        if (s_window != null && command.Width <= s_window.PanelWidth)
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                                EditorProtocol.ErrorInvalidArg, "set-size 的宽度必须大于面板宽 " +
                                                                s_window.PanelWidth + "（否则视口宽 ≤ 0）"));
                            return;
                        }
                        // D9：高度必须**大于 dock 高**，否则场景视口高 = 高 − dock 高 ≤ 0（三分区没有渲染区）。
                        // 这条判据在 EditorSceneView 之前拦下：视口非法会走 Disable（整窗禁用），不是参数错误。
                        if (s_window != null && command.Height <= s_window.DockHeight)
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                                EditorProtocol.ErrorInvalidArg, "set-size 的高度必须大于 dock 高 " +
                                                                s_window.DockHeight + "（否则视口高 ≤ 0）"));
                            return;
                        }
                        if (!TryReadSize(target, out int oldWidth, out int oldHeight, out errorCode,
                                out errorMessage))
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId, errorCode, errorMessage));
                            return;
                        }
                        SetSizeCore(target, command.Width, command.Height);
                        target.Undo = new UndoRecord
                        {
                            Command = "set-size", Width = oldWidth, Height = oldHeight,
                        };
                        if (!TrySnapshot(target, out EditorObjectSnapshot snapshot, out errorCode, out errorMessage))
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId, errorCode, errorMessage));
                            return;
                        }
                        Enqueue(client, EditorProtocol.BuildObjectResult(command.RequestId, snapshot));
                        return;
                    }
                    case "undo":
                    {
                        if (target.Undo == null)
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                                EditorProtocol.ErrorUndoEmpty, "对象 " + target.Id + " 的撤销槽为空"));
                            return;
                        }
                        UndoRecord record = target.Undo;
                        target.Undo = null;
                        if (record.Command == "set-title")
                        {
                            SetTitleCore(target, record.Title);
                        }
                        else if (record.Command == "set-size")
                        {
                            SetSizeCore(target, record.Width, record.Height);
                        }
                        if (!TrySnapshot(target, out EditorObjectSnapshot snapshot, out errorCode, out errorMessage))
                        {
                            Enqueue(client, EditorProtocol.BuildError(command.RequestId, errorCode, errorMessage));
                            return;
                        }
                        Enqueue(client, EditorProtocol.BuildObjectResult(command.RequestId, snapshot));
                        return;
                    }
                    default:
                    {
                        Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                            EditorProtocol.ErrorBadMessage, "未知命令：" + command.Name));
                        return;
                    }
                }
            }
            catch (ObjectDisposedException)
            {
                if (s_objects.TryGetValue(command.ObjectId, out EditorObject disposed))
                {
                    Invalidate(disposed, "命令执行时发现表面已释放");
                }
                Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                    EditorProtocol.ErrorObjectInvalidated, "对象 " + command.ObjectId + " 已失效"));
            }
            catch (IWindowException ex)
            {
                Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                    EditorProtocol.ErrorObjectInvalidated, "对象 " + command.ObjectId + " 的绑定失效（错误码 " +
                    ex.Code + "）"));
            }
            finally
            {
                s_inCommand = false;
            }
        }

        // ------------------------------------------------------------------------------------
        // agent 三命令（editor-agent-control 1.1 / PROTOCOL.md 2.8）
        // ------------------------------------------------------------------------------------

        /// <summary>
        /// 入口：门控 → 能力检查 → 分发。
        /// 门控 `CASCADED_EDITOR_AGENT`（默认关）关着时三命令都回 `E_AGENT_DISABLED`（点名门控名），
        /// 且**零原生调用**（与 E_BAD_MESSAGE 同一条边界判据）。
        /// </summary>
        private static void ExecuteAgentCommand(EditorClient client, EditorCommand command)
        {
            if (!EditorProtocol.AgentGateEnabled())
            {
                Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorAgentDisabled,
                    "agent 门控 CASCADED_EDITOR_AGENT 未开（默认关；测试/验收场景显式设 1）"));
                return;
            }
            // page-eval 只需要 CEF 面板（C# 侧），其余两条要 C++ agent 侧（门控 docking 帧宿主）在线。
            bool needsNativeFrameHost = command.Name != "ui-action" || command.Expression.Length == 0;
            if (needsNativeFrameHost && !AgentChannel.PeerReady)
            {
                Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorAgentDisabled,
                    "该编辑器进程没有 ImGui 门控帧宿主（C++ agent 侧未就绪）：agent 命令只对 " +
                    "CASCADED_EDITOR_UI=imgui 的编辑器壳有效"));
                return;
            }
            if (command.Name == "ui-action" && command.Expression.Length != 0)
            {
                ExecuteAgentPageEval(client, command);
                return;
            }
            if (command.Name == "ui-query" && command.Selftest == EditorProtocol.AgentSelftestStaleQuery &&
                s_lastQueryTick >= 0)
            {
                // 红态（design D5）：原样回上一次缓存 —— 各组值自洽、tick 落后于当前壳帧号，
                // 同 tick 对账（响应 tick == 读数块 agent_tick）因此判红。
                Enqueue(client, EditorProtocol.BuildQueryResult(command.RequestId, s_lastQueryTick, s_lastQueryCpp,
                    s_lastQueryShell, s_lastQueryPage));
                return;
            }

            var pending = new PendingAgentCommand
            {
                RequestId = command.RequestId,
                Client = client,
                Command = command.Name,
                Window = command.Target,
                Deadline = DateTime.UtcNow.AddMilliseconds(AgentResponseTimeoutMs),
            };
            if (command.Name == "ui-query")
            {
                pending.Shell = ProjectManagerShell.Active
                    ? new Dictionary<string, object>(StringComparer.Ordinal)
                    : CefPanelHost.AgentShellSnapshot();
                if (ProjectManagerShell.Active)
                {
                    foreach (KeyValuePair<string, object> pair in ProjectManagerShell.AgentShellSnapshot())
                    {
                        pending.Shell[pair.Key] = pair.Value;
                    }
                }
                else if (ImGuiEditorShell.Active)
                {
                    foreach (KeyValuePair<string, object> pair in ImGuiEditorShell.AgentShellSnapshot())
                    {
                        pending.Shell[pair.Key] = pair.Value;
                    }
                }
            }
            int channelId = AgentChannel.Submit(command.Name, command.Target, command.Selftest, s_tick, out string error);
            if (channelId == 0)
            {
                Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorAgentDisabled,
                    "agent 通道不可用：" + error));
                return;
            }
            pending.ChannelId = channelId;
            s_pendingAgent.Add(pending);
        }

        /// <summary>`ui-action` 的 page-eval：走既有 CDP 链在面板页面里求值，回 JSON 文本结果。</summary>
        private static void ExecuteAgentPageEval(EditorClient client, EditorCommand command)
        {
            if (!CefPanelHost.AgentEvaluate(command.Expression, 5000, out string result, out string error))
            {
                Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorAgentDisabled,
                    "page-eval 失败：" + error));
                return;
            }
            Enqueue(client, EditorProtocol.BuildPageEvalResult(command.RequestId, result));
        }

        /// <summary>
        /// 收 C++ 侧的 agent 应答（每 tick 一次）。超时（6000 ms）时显式回 `E_AGENT_DISABLED` 并清旗标 ——
        /// 不许让客户端静默挂着等一条永不来的 result。
        /// </summary>
        private static void PumpAgentChannel()
        {
            if (s_pendingAgent.Count == 0)
            {
                return;
            }
            for (int index = s_pendingAgent.Count - 1; index >= 0; --index)
            {
                PendingAgentCommand pending = s_pendingAgent[index];
                if (AgentChannel.TryTakeResponse(pending.ChannelId, out Dictionary<string, string> fields))
                {
                    s_pendingAgent.RemoveAt(index);
                    CompleteAgentCommand(pending, fields);
                    continue;
                }
                if (DateTime.UtcNow > pending.Deadline)
                {
                    s_pendingAgent.RemoveAt(index);
                    AgentChannel.Abandon(pending.ChannelId);
                    Enqueue(pending.Client, EditorProtocol.BuildError(pending.RequestId,
                        EditorProtocol.ErrorAgentDisabled,
                        "agent 请求 " + pending.ChannelId + " 在 " + AgentResponseTimeoutMs +
                        " ms 内没有应答（C++ 侧帧循环已停或没有门控 docking 帧）"));
                }
            }
        }

        /// <summary>把 C++ 应答翻译成该命令的 result（失败时用应答里的错误码）。</summary>
        private static void CompleteAgentCommand(PendingAgentCommand pending, Dictionary<string, string> fields)
        {
            string ok = fields.TryGetValue("ok", out string okText) ? okText : "0";
            if (ok != "1")
            {
                string code = fields.TryGetValue("code", out string codeText) && codeText.Length != 0
                    ? codeText
                    : EditorProtocol.ErrorAgentDisabled;
                string message = fields.TryGetValue("message", out string messageText) && messageText.Length != 0
                    ? messageText
                    : "agent 请求失败（C++ 侧未给原因）";
                Enqueue(pending.Client, EditorProtocol.BuildError(pending.RequestId, code, message));
                return;
            }
            if (pending.Command == "ui-screenshot")
            {
                string path = fields.TryGetValue("path", out string pathText) ? pathText : string.Empty;
                int width = ReadAgentInt(fields, "width");
                int height = ReadAgentInt(fields, "height");
                if (path.Length == 0 || width <= 0 || height <= 0)
                {
                    Enqueue(pending.Client, EditorProtocol.BuildError(pending.RequestId,
                        EditorProtocol.ErrorAgentDisabled,
                        "ui-screenshot 应答缺少 path/width/height（应答键：" + string.Join(",", fields.Keys) + "）"));
                    return;
                }
                Enqueue(pending.Client, EditorProtocol.BuildScreenshotResult(pending.RequestId, path, width, height));
                return;
            }
            if (pending.Command == "ui-action")
            {
                string selected = fields.TryGetValue("selected", out string selectedText) ? selectedText : string.Empty;
                Enqueue(pending.Client, EditorProtocol.BuildSelectTabResult(pending.RequestId, pending.Window, selected));
                return;
            }
            // ui-query：cpp 组 = C++ 应答里所有 `shell_*` 键（保留 C++ 读数原命名）；tick = C++ 回填的壳帧号；
            // shell 组 = 受理命令时抓的快照；page 组 = 页面 DOM 摘要（页面不可用时为空对象，不冒充有值）。
            var cpp = new Dictionary<string, object>(StringComparer.Ordinal);
            foreach (KeyValuePair<string, string> pair in fields)
            {
                if (pair.Key.StartsWith("shell_", StringComparison.Ordinal))
                {
                    cpp[pair.Key] = pair.Value;
                }
            }
            int tick = ReadAgentInt(fields, "agent_tick");
            Dictionary<string, object> page = CefPanelHost.AgentPageSnapshot(out Dictionary<string, object> snapshot)
                ? snapshot
                : new Dictionary<string, object>(StringComparer.Ordinal);
            s_lastQueryTick = tick;
            s_lastQueryCpp = cpp;
            s_lastQueryShell = pending.Shell;
            s_lastQueryPage = page;
            Enqueue(pending.Client,
                EditorProtocol.BuildQueryResult(pending.RequestId, tick, cpp, pending.Shell, page));
        }

        private static int ReadAgentInt(Dictionary<string, string> fields, string key)
        {
            return fields.TryGetValue(key, out string text) &&
                   int.TryParse(text, System.Globalization.NumberStyles.Integer,
                       System.Globalization.CultureInfo.InvariantCulture, out int value)
                ? value
                : 0;
        }

        // ------------------------------------------------------------------------------------
        // 资产浏览（editor-asset-browser 2.3 / 2.4）
        // ------------------------------------------------------------------------------------

        /// <summary>
        /// `list-assets`：门面取根 → 递归枚举 → 逐文件扩展名定种类 → 提供者成 {path, kind} 条目 →
        /// 与上次快照比对广播 → 回结果。**全部在主线程命令执行内**；门面调用之后 `NoteNativeCall()`
        ///（计入本命令的 s_cmdCalls，供线程边界运行期归因）。
        ///
        /// 异常面（design D3）：门面未绑 / 根空串 / 目录不存在 / 枚举 IO 错误 /
        /// IResourceRegistryException（门面已绑但底层抛，如注册表缺失 1014）/ ArgumentException（非法
        /// 字符）一律在本方法内转 `E_ASSET_ROOT` 回该 requestId —— **绝不让它穿到 Host.Tick 的外层
        /// catch**（那会把异常吞成 s_lastError，客户端收不到 result 而静默挂起）。
        /// </summary>
        private static void RefreshAssetBrowserIfConnected()
        {
            bool hasClients;
            lock (s_clientsLock) hasClients = s_clients.Count > 0;
            if (!hasClients && s_lastAssetPaths == null) return;
            try
            {
                AssetThumbnails.ClearCache();
                List<AssetEntry> assets = EnumerateAssets(out List<string> directories, out _);
                if (assets != null)
                {
                    ImGuiEditorShell.RefreshReferences();
                    HashSet<string> beforePaths = s_lastAssetPaths;
                    int beforeCount = beforePaths?.Count ?? -1;
                    bool hadDiff = BroadcastAssetsChangedIfNeededWithResult(assets, directories);
                    // 同路径状态变化（如 product-missing → product-only 水合完成或原地重导）也推送 assets-changed(0,0)，
                    // 驱动前端刷新选中详情与缩略图缓存版本（ASSET-06 D5）。
                    if (!hadDiff && hasClients && beforeCount >= 0)
                    {
                        Broadcast(EditorProtocol.BuildAssetsChangedEvent(0, 0));
                    }
                }
            }
            catch (Exception ex)
            {
                Host.LogFromEditor("[资产热重载] 刷新资产浏览器列表失败：" + ex.Message);
            }
        }

        private static void ReloadBinaryAssetIfRegistered(string relativePath)
        {
            var db = Host.GameAssets();
            if (db == null || !db.Registry.HasResource(relativePath)) return;
            db.Load(relativePath);
        }

        private static void ExecuteAnimInspect(EditorClient client, EditorCommand command)
        {
            try
            {
                Scripting.Managed.Commands.AnimInspectCommand.Register();
                var sb = new StringBuilder();
                sb.Append('{');
                bool first = true;
                if (!string.IsNullOrEmpty(command.AnimEntityId))
                {
                    sb.Append("\"entityId\":");
                    sb.Append(JsonSerializer.Serialize(command.AnimEntityId));
                    first = false;
                }
                if (!first) sb.Append(',');
                sb.Append("\"format\":");
                sb.Append(JsonSerializer.Serialize(string.IsNullOrEmpty(command.AnimFormat) ? "json" : command.AnimFormat));
                sb.Append('}');
                EngineCommandResult result = EngineCommands.Execute(
                    Scripting.Managed.Commands.AnimInspectCommand.CommandName, sb.ToString());
                Enqueue(client, EditorProtocol.BuildAnimInspectResult(
                    command.RequestId, result.Ok, result.ResultJson, result.ErrorCode, result.ErrorMessage));
            }
            catch (Exception ex)
            {
                Enqueue(client, EditorProtocol.BuildError(command.RequestId, "E_ANIM_INSPECT", ex.Message));
            }
        }

        private static void ExecuteListAssets(EditorClient client, EditorCommand command)
        {
            try
            {
                List<AssetEntry> assets = EnumerateAssets(out List<string> directories, out string errorMessage);
                if (assets == null)
                {
                    FailListAssets(client, command, errorMessage);
                    return;
                }
                ImGuiEditorShell.RefreshReferences();
                s_listedAssetCount = assets.Count;
                s_listedVisibleCount = s_listedOutsideShaders = 0;
                foreach (var entry in assets)
                {
                    if (entry.Kind == EditorProtocol.AssetKindShaderModule) continue;
                    ++s_listedVisibleCount;
                    if (!entry.Path.StartsWith("Shaders/", StringComparison.Ordinal)) ++s_listedOutsideShaders;
                }
                BroadcastAssetsChangedIfNeeded(assets, directories);
                Enqueue(client, EditorProtocol.BuildAssetsResult(command.RequestId, assets, directories));
            }
            catch (DirectoryNotFoundException ex)
            {
                FailListAssets(client, command, "资产根目录不存在（枚举时）：" + ex.Message);
            }
            catch (UnauthorizedAccessException ex)
            {
                FailListAssets(client, command, "资产根没有访问权限：" + ex.Message);
            }
            catch (IOException ex)
            {
                FailListAssets(client, command, "枚举资产根时 IO 错误：" + ex.Message);
            }
            catch (IResourceRegistryException ex)
            {
                FailListAssets(client, command, "资源注册表门面报错（错误码 " + ex.Code + "）：" + ex.Message);
            }
            catch (ArgumentException ex)
            {
                FailListAssets(client, command, "资产根路径非法：" + ex.Message);
            }
            catch (NotSupportedException ex)
            {
                // 路径格式不受支持（含冒号位置非法等）：同样是"根不可用"，不许穿出去。
                FailListAssets(client, command, "资产根路径格式不受支持：" + ex.Message);
            }
            catch (ObjectDisposedException ex)
            {
                // 防御：门面表面被释放（正常路径不会发生，服务关闭前不释放门面）。
                FailListAssets(client, command, "资源注册表门面已释放：" + ex.Message);
            }
        }

        private static void FailListAssets(EditorClient client, EditorCommand command, string message)
        {
            Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorAssetRoot, message));
            Host.LogFromEditor("[编辑器] list-assets 失败（requestId=" + command.RequestId + "）：" +
                               Sanitize(message));
        }

        /// <summary>
        /// `asset-details`（PROTOCOL.md 2.7 / design D1）：解析内容根 → **按 kind 找注册的显示提供者** →
        /// 转发详情请求 → 形状校验。这里**只做路由**，没有按 kind 分派的字段开关：新增一种资产类型时，
        /// 只要新写一个提供者并注册（`AssetDisplayProviders.Register` / `RegisterDisplayResource`），
        /// 本方法与前端都不用改。提供者返回 null = 无法回答该条目（不存在/非法/不支持）→ `E_ASSET_DETAILS`。
        /// </summary>
        private static void ExecuteAssetDetails(EditorClient client, EditorCommand command)
        {
            try
            {
                if (!TryResolveContentRoot(out string resourceRoot, out string sourceRoot, out string rootError))
                {
                    Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                        EditorProtocol.ErrorAssetDetails, rootError));
                    return;
                }
                string assetRoot = ResolveEffectiveAssetRoot(resourceRoot, sourceRoot, out bool splitRoots);
                string projectRoot = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(sourceRoot)) ?? string.Empty;
                string owningRoot = splitRoots
                    ? ResolveOwningRoot(assetRoot, sourceRoot, command.DetailPath, preferAssets: true)
                    : sourceRoot;
                if (EditorSourceDisplay.Enabled)
                {
                    EditorSourceDisplay.EnsureRegistered();
                }
                IDisplayProvider provider = AssetDisplayProviders.Resolve(command.DetailKind, command.DetailPath);
                var context = new AssetDetailsContext
                {
                    Path = command.DetailPath,
                    Kind = command.DetailKind,
                    ContentRoot = owningRoot,
                    ProjectRoot = projectRoot,
                    SourceRoot = sourceRoot,
                    AssetRoot = assetRoot,
                    ArtifactCacheBackend = assetReimporter?.CacheBackend,
                };
                AssetDetails details = provider.DescribeDetails(context);
                // 形状校验：提供者必须回请求的 path/kind（不为空且逐字回填），否则视为无法回答。
                if (details == null || string.IsNullOrEmpty(details.Path) || details.Path != command.DetailPath ||
                    string.IsNullOrEmpty(details.Kind))
                {
                    Enqueue(client, EditorProtocol.BuildError(command.RequestId,
                        EditorProtocol.ErrorAssetDetails, "没有提供者能回答该条目（path=\"" + command.DetailPath +
                                                          "\"、kind=\"" + command.DetailKind + "\"）"));
                    return;
                }
                Enqueue(client, EditorProtocol.BuildAssetDetailsResult(command.RequestId, details));
            }
            catch (IResourceRegistryException ex)
            {
                Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorAssetDetails,
                    "资源注册表门面报错（错误码 " + ex.Code + "）：" + ex.Message));
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException ||
                                       ex is ArgumentException || ex is NotSupportedException ||
                                       ex is ObjectDisposedException)
            {
                Enqueue(client, EditorProtocol.BuildError(command.RequestId, EditorProtocol.ErrorAssetDetails,
                    "详情查询失败：" + ex.Message));
            }
        }

        /// <summary>
        /// 解析内容根（asset-browser-v2 1.1 抽出，`list-assets` 与 `asset-details` 共用）：门面取资源根 →
        /// 工程根 → 内容根 `CAResources`。任一步失败返回 false 并给点名原因；成功时 `resourceRoot` 是
        /// 资源根（shLib 所在）、`contentRoot` 是枚举/详情根。全部在主线程命令执行内做完。
        /// </summary>
        private static volatile string s_sourceRootCache;
        private static volatile string s_assetRootCache;
        internal static string ContentRootCache { get; private set; }
        internal static string AssetRootCache
        {
            get => s_assetRootCache;
            private set => s_assetRootCache = value;
        }
        internal static string SourceRootCache
        {
            get => s_sourceRootCache;
            private set => s_sourceRootCache = value;
        }

        /// <summary>纯托管线程安全解析当前缩略图双根（严禁在 HTTP 后台线程调用原生 IResourceRegistry）。</summary>
        internal static void ResolveThumbnailRoots(out string sourceRoot, out string assetRoot)
        {
            sourceRoot = s_sourceRootCache;
            assetRoot = s_assetRootCache;
            if (!string.IsNullOrWhiteSpace(sourceRoot) || !string.IsNullOrWhiteSpace(assetRoot))
                return;
            string projectRoot = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT");
            if (string.IsNullOrWhiteSpace(projectRoot))
                projectRoot = Environment.GetEnvironmentVariable("CASCADED_MOUNTED_PROJECT_ROOT");
            if (string.IsNullOrWhiteSpace(projectRoot))
                return;
            try
            {
                string fullProj = Path.GetFullPath(projectRoot);
                string candSource = Path.Combine(fullProj, ContentRootName);
                string candAsset = Path.Combine(fullProj, "CAAssets");
                if (Directory.Exists(candSource)) sourceRoot = candSource;
                if (Directory.Exists(candAsset)) assetRoot = candAsset;
            }
            catch (Exception)
            {
            }
        }

        /// <summary>从原始 URL 查询串提取参数并用 Uri.UnescapeDataString 解码（保留 '+' 原义，避免 QueryString 把 '+' 变为空格）。</summary>
        internal static bool TryExtractRawQueryParam(string rawQuery, string key, out string value)
        {
            value = string.Empty;
            if (string.IsNullOrEmpty(rawQuery) || string.IsNullOrEmpty(key))
                return false;
            ReadOnlySpan<char> span = rawQuery.AsSpan();
            if (span.Length > 0 && span[0] == '?') span = span[1..];
            while (!span.IsEmpty)
            {
                int amp = span.IndexOf('&');
                ReadOnlySpan<char> pair = amp >= 0 ? span[..amp] : span;
                span = amp >= 0 ? span[(amp + 1)..] : ReadOnlySpan<char>.Empty;
                int eq = pair.IndexOf('=');
                if (eq < 0) continue;
                ReadOnlySpan<char> k = pair[..eq];
                if (!k.Equals(key.AsSpan(), StringComparison.Ordinal)) continue;
                try
                {
                    value = Uri.UnescapeDataString(pair[(eq + 1)..].ToString());
                    return true;
                }
                catch (UriFormatException)
                {
                    return false;
                }
            }
            return false;
        }

        internal static bool UsesSplitAssetRoot(string resourceRoot)
        {
            if (string.IsNullOrWhiteSpace(resourceRoot)) return false;
            string leaf = Path.GetFileName(Path.TrimEndingDirectorySeparator(resourceRoot));
            return string.Equals(leaf, "CAAssets", StringComparison.OrdinalIgnoreCase);
        }

        internal static string ResolveEffectiveAssetRoot(string resourceRoot, string sourceRoot, out bool splitRoots)
        {
            splitRoots = UsesSplitAssetRoot(resourceRoot);
            if (!splitRoots) return resourceRoot;
            string sourceProject = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(sourceRoot)) ?? string.Empty;
            string resParent = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(resourceRoot)) ?? string.Empty;
            // Headless launcher mirrors projectRoot/CAAssets into a temp CAAssets folder; use resourceRoot directly there.
            if (string.Equals(sourceProject, resParent, StringComparison.OrdinalIgnoreCase) ||
                Environment.GetEnvironmentVariable("CASCADED_EDITOR_HEADLESS") == "1")
            {
                return resourceRoot;
            }
            // When CASCADED_EDITOR_PROJECT_ROOT overrides to a different project (e.g. emptyProjectRoot test),
            // bind to that project's own CAAssets/ instead of leaking files from another project's resourceRoot.
            return Path.Combine(sourceProject, "CAAssets");
        }

        internal static string ResolveOwningRoot(string assetRoot, string sourceRoot, string relativePath, bool preferAssets = true)
        {
            string norm = (relativePath ?? string.Empty).Trim().Replace('/', Path.DirectorySeparatorChar);
            if (norm.Length > 0 && norm != "." && !Path.IsPathRooted(norm))
            {
                string first = preferAssets ? assetRoot : sourceRoot;
                string second = preferAssets ? sourceRoot : assetRoot;
                if (!string.IsNullOrWhiteSpace(first) && Directory.Exists(first))
                {
                    string p1 = Path.Combine(first, norm);
                    if (File.Exists(p1) || Directory.Exists(p1)) return first;
                }
                if (!string.IsNullOrWhiteSpace(second) && Directory.Exists(second))
                {
                    string p2 = Path.Combine(second, norm);
                    if (File.Exists(p2) || Directory.Exists(p2)) return second;
                }
            }
            return preferAssets && !string.IsNullOrWhiteSpace(assetRoot) ? assetRoot : sourceRoot;
        }

        private static bool TryResolveContentRoot(out string resourceRoot, out string contentRoot,
            out string errorMessage)
        {
            resourceRoot = string.Empty;
            contentRoot = string.Empty;
            errorMessage = string.Empty;
            IResourceRegistry registry = Host.EnsureEditorResourceFacade();
            if (registry == null)
            {
                errorMessage = "资产根不可用：" + Host.EditorResourceFacadeError;
                return false;
            }
            resourceRoot = registry.GetResourceRootPath();
            NoteNativeCall();
            if (string.IsNullOrEmpty(resourceRoot))
            {
                errorMessage = "资产根不可用：资源根为空串（门面 GetResourceRootPath 返回空）";
                return false;
            }
            if (!Directory.Exists(resourceRoot))
            {
                errorMessage = "资产根不可用：目录不存在（\"" + resourceRoot + "\"）";
                return false;
            }
            if (!TryResolveProjectRoot(resourceRoot, out string projectRoot, out errorMessage))
            {
                return false;
            }
            contentRoot = Path.Combine(projectRoot, ContentRootName);
            string effectiveAssets = ResolveEffectiveAssetRoot(resourceRoot, contentRoot, out bool split);
            bool hasSourceRoot = Directory.Exists(contentRoot);
            if (!hasSourceRoot)
            {
                // ASSET-06 D4：合法无源稀疏工程（CAAssets/ 存在且含合法 EditorProject.json 或 AssetArtifacts.json）放行；
                // 空目录 / 残缺无清单目录仍严格拒绝并报 E_ASSET_ROOT（保持 TestCodeSourceDisplay ③ 与 negative_bad_project 判据）。
                if (!(split && Directory.Exists(effectiveAssets) && ProjectManagerStore.IsValidProjectDirectory(projectRoot)))
                {
                    errorMessage = "内容根不可用：目录不存在（\"" + contentRoot + "\"）；内容根是工程根下的 " +
                                   ContentRootName + "（工程根 " + projectRoot + "）";
                    return false;
                }
            }
            SourceRootCache = contentRoot;
            AssetRootCache = split ? effectiveAssets : string.Empty;
            ContentRootCache = split && Directory.Exists(effectiveAssets) ? effectiveAssets : contentRoot;
            return true;
        }

        /// <summary>
        /// 枚举**内容根** `CAResources`（unified-content-resource-model D2 / D5 / D6）：源文件按目录派生树
        /// （前端从扁平表派生）、文件叶子；**产物按 kind 隐藏**（shader-library/script/texture/mesh 不进树，
        /// 不按扩展名白名单丢）；未知扩展名落 kind=file 保留。条目只有 `path` + `kind` 两个字段，
        /// `path` 一律**相对内容根**（单一基准，删「数据型相对资源根 / 源型相对工程根」双基准）。
        ///
        /// 结构（沿用既有体系）：① 内容根文件逐个 `Resolve(kind, relative)`（精确 (kind,path) → 种类默认 →
        /// 默认提供者）；② 注册显示资源（C# 源 / shLib 源映射）逐条引入；③ 按 path 去重（先出现者胜）；
        /// ④ 按 path 序数排序。成功返回条目列表（可能为空数组 = 合法空态）；失败返回 null 并给原因文本
        ///（原因由调用方转 `E_ASSET_ROOT`，这里不抛协议错误）。
        ///
        /// 门面仍然在枚举开头取一次（`GetResourceRootPath`）：它是「资产根不可用」的唯一判据（门面未绑 /
        /// 根空串 / 目录不存在 / 非法字符 / IO 错误都由它分流），也是工程根的默认来源（资源根的上级）。
        /// 门控 `CASCADED_EDITOR_SOURCE_DISPLAY` 每次枚举重读：off 时一律走默认提供者、注册显示资源不引入。
        /// </summary>
        private static List<AssetEntry> EnumerateAssets(out List<string> directories, out string errorMessage)
        {
            directories = new List<string>();
            if (!TryResolveContentRoot(out string resourceRoot, out string contentRoot, out errorMessage))
            {
                return null;
            }
            string effectiveAssetRoot = ResolveEffectiveAssetRoot(resourceRoot, contentRoot, out bool splitRoots);

            var dirSet = new HashSet<string>(StringComparer.Ordinal);
            foreach (string d in CollectContentDirectories(contentRoot)) dirSet.Add(d);
            if (splitRoots && Directory.Exists(effectiveAssetRoot))
            {
                foreach (string d in CollectContentDirectories(effectiveAssetRoot)) dirSet.Add(d);
            }
            directories = new List<string>(dirSet);
            directories.Sort(StringComparer.Ordinal);

            s_assetModuleCounts.Clear();
            bool sourceDisplayEnabled = EditorSourceDisplay.Enabled;
            if (sourceDisplayEnabled)
            {
                EditorSourceDisplay.EnsureRegistered();
            }

            string projectRoot = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(contentRoot)) ?? string.Empty;
            Assets.AssetArtifactManifest artifactManifest = null;
            HashSet<string> manifestProducts = null;
            if (!string.IsNullOrEmpty(projectRoot) && Assets.AssetArtifactManifest.Exists(projectRoot) &&
                Assets.AssetArtifactManifest.TryLoad(projectRoot, out var loadedManifest, out _, out _) &&
                loadedManifest.Entries.Count > 0)
            {
                artifactManifest = loadedManifest;
                manifestProducts = new HashSet<string>(
                    loadedManifest.Entries.Select(e => e.ProductPath),
                    StringComparer.OrdinalIgnoreCase);
            }

            var entries = new List<AssetEntry>();
            void ScanRoot(string rootDir, bool isAssetRoot)
            {
                if (string.IsNullOrEmpty(rootDir) || !Directory.Exists(rootDir)) return;
                foreach (string file in Directory.EnumerateFiles(rootDir, "*", SearchOption.AllDirectories))
                {
                    string relative = Path.GetRelativePath(rootDir, file).Replace('\\', '/');
                    if (relative.Length == 0 || relative == ".") continue;
                    if (IsBuildArtifactPath(relative) || Assets.AssetMeta.IsMetaPath(relative)) continue;
                    // ASSET-06 D5：若该文件已登记在 AssetArtifacts.json 的 productPath，则统一交由下方清单投影决策，
                    // 避免 .aud 在 ScanRoot(assetRoot) 阶段先出现导致无源/有源投影分裂。
                    if (isAssetRoot && manifestProducts != null && manifestProducts.Contains(relative))
                        continue;
                    string kind = AssetDisplayProviders.KindOf(Path.GetExtension(relative));
                    if (AssetDisplayProviders.IsProductKind(kind)) continue;
                    IDisplayProvider provider = sourceDisplayEnabled
                        ? AssetDisplayProviders.Resolve(kind, relative)
                        : DefaultFileDisplayProvider.Shared;
                    var context = new AssetContext
                    {
                        RelativePath = relative,
                        Kind = kind,
                    };
                    IReadOnlyList<AssetEntry> described = provider.Describe(context);
                    if (described != null) entries.AddRange(described);
                }
            }

            // Runtime assets in CAAssets take precedence over CAResources on path deduplication.
            if (splitRoots && Directory.Exists(effectiveAssetRoot))
                ScanRoot(effectiveAssetRoot, isAssetRoot: true);
            ScanRoot(contentRoot, isAssetRoot: false);

            // ASSET-06 D5 + ANIM-01 D5：统一清单投影（含 1:N 多产物默认折叠卡片 + 无源稀疏聚合）：
            // - 1:1 有本地源：保持既有源视图（.tex/.mesh 隐藏，.aud 若在盘保持兼容显示）；
            // - 1:1 稀疏缺源：统一投影只读产物种类（含尚未水合占位条目）并补齐祖先目录；
            // - 1:N 多产物源（如 Characters/Hero.glb）：受管子产物不在平铺根重复列出，聚合挂载为源条目的 subAssets
            //   （有源挂现有源条目，无源稀疏工程聚合为 productOnly=true 的折叠容器条目）。
            if (artifactManifest != null)
            {
                bool dirsAdded = false;
                var managedSubProductPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                var subEntriesBySource = new Dictionary<string, List<Assets.AssetArtifactEntry>>(StringComparer.OrdinalIgnoreCase);

                foreach (var art in artifactManifest.Entries)
                {
                    if (!string.IsNullOrEmpty(art.SubAssetKey))
                    {
                        managedSubProductPaths.Add(art.ProductPath);
                        if (!subEntriesBySource.TryGetValue(art.SourcePath, out var group))
                        {
                            group = new List<Assets.AssetArtifactEntry>();
                            subEntriesBySource[art.SourcePath] = group;
                        }
                        group.Add(art);
                        continue;
                    }

                    bool hasSource = Assets.AssetArtifactManifest.SourceExists(projectRoot, art);
                    if (hasSource)
                    {
                        // 兼容：.aud 在有源工程中既不属 IsProductKind，若盘面存在保留显示；.tex/.mesh 保持隐藏。
                        string rawKind = AssetDisplayProviders.KindOf(Path.GetExtension(art.ProductPath));
                        if (!AssetDisplayProviders.IsProductKind(rawKind) && splitRoots &&
                            File.Exists(Path.Combine(effectiveAssetRoot, art.ProductPath.Replace('/', Path.DirectorySeparatorChar))))
                        {
                            entries.Add(new AssetEntry { Path = art.ProductPath, Kind = rawKind });
                        }
                        continue;
                    }

                    string artifactKind = AssetDisplayProviders.ArtifactKindForExtension(Path.GetExtension(art.ProductPath));
                    entries.Add(new AssetEntry { Path = art.ProductPath, Kind = artifactKind });
                    // 补齐祖先目录到 directories，即使尚未水合落盘也能在文件夹树展开。
                    string cur = art.ProductPath;
                    int slash = cur.LastIndexOf('/');
                    while (slash > 0)
                    {
                        cur = cur[..slash];
                        if (dirSet.Add(cur)) dirsAdded = true;
                        slash = cur.LastIndexOf('/');
                    }
                }

                if (managedSubProductPaths.Count > 0)
                {
                    // Remove managed sub-assets & `.imported` directories from flat root listing so they stay collapsed under parent model card.
                    entries.RemoveAll(e => managedSubProductPaths.Contains(e.Path) ||
                        e.Path.IndexOf("/.imported/", StringComparison.OrdinalIgnoreCase) >= 0 ||
                        e.Path.StartsWith(".imported/", StringComparison.OrdinalIgnoreCase));
                    if (dirSet.RemoveWhere(d => d.Equals(".imported", StringComparison.OrdinalIgnoreCase) ||
                        d.IndexOf("/.imported", StringComparison.OrdinalIgnoreCase) >= 0 ||
                        d.StartsWith(".imported/", StringComparison.OrdinalIgnoreCase)) > 0)
                    {
                        dirsAdded = true;
                    }

                    var entryByPath = new Dictionary<string, AssetEntry>(StringComparer.OrdinalIgnoreCase);
                    foreach (var e in entries) entryByPath[e.Path] = e;

                    foreach (var (srcPath, group) in subEntriesBySource)
                    {
                        bool srcExists = Assets.AssetArtifactManifest.SourceExists(projectRoot, group[0]);
                        var subList = new List<AssetSubEntry>(group.Count);
                        foreach (var sub in group.OrderBy(g => g.SubAssetKey, StringComparer.Ordinal))
                        {
                            string subExt = Path.GetExtension(sub.ProductPath);
                            subList.Add(new AssetSubEntry
                            {
                                Path = sub.ProductPath,
                                Kind = AssetDisplayProviders.ArtifactKindForExtension(subExt),
                                SubAssetKey = sub.SubAssetKey,
                                DisplayName = Path.GetFileName(sub.ProductPath),
                                AssetGuid = sub.AssetGuid,
                                ReadOnly = true,
                            });
                        }

                        if (entryByPath.TryGetValue(srcPath, out var existingContainer))
                        {
                            existingContainer.SubAssets = subList;
                            if (!srcExists) existingContainer.ProductOnly = true;
                        }
                        else
                        {
                            var container = new AssetEntry
                            {
                                Path = srcPath,
                                Kind = AssetDisplayProviders.KindOf(Path.GetExtension(srcPath)),
                                SubAssets = subList,
                                ProductOnly = srcExists ? null : true,
                            };
                            entries.Add(container);
                            entryByPath[srcPath] = container;
                            string cur = srcPath;
                            int slash = cur.LastIndexOf('/');
                            while (slash > 0)
                            {
                                cur = cur[..slash];
                                if (dirSet.Add(cur)) dirsAdded = true;
                                slash = cur.LastIndexOf('/');
                            }
                        }
                    }
                }

                if (dirsAdded)
                {
                    directories = new List<string>(dirSet);
                    directories.Sort(StringComparer.Ordinal);
                }
            }

            if (sourceDisplayEnabled)
            {
                foreach (AssetDisplayProviders.DisplayResource resource in AssetDisplayProviders.DisplayResources)
                {
                    var context = new AssetContext
                    {
                        RelativePath = resource.Path,
                        Kind = resource.Kind,
                    };
                    if (resource.Provider is CSharpSourceDisplayProvider)
                    {
                        if (!TryCollectCSharpSourceFiles(contentRoot, context.SourceFiles, out errorMessage))
                        {
                            return null;
                        }
                        // 128 生成绑定源（引擎构建产物）不在内容根里、本批不显示，但**明示略去 + 给取回目录**
                        //（不静默隐藏）。只在真的列出了用户 .cs 源时补标记：内容根没有源文件时"略去"无对象，
                        // 空内容根必须还是空数组（editor-asset-browser 空态场景）。
                        if (context.SourceFiles.Count != 0)
                        {
                            context.OmittedSourceDirectories.Add(ResolveCodegenBindingsRelativePath());
                        }
                    }
                    else if (resource.Provider is ShaderSourceDisplayProvider)
                    {
                        // shLib 是 ② 产物（资源根下），不是内容根里的源：仍按资源根解析；本工程还没有编译过
                        // 着色器库时它合法地不存在 —— 跳过并留一行日志（不是错误、不是静默）。
                        string shaderLibraryFullPath = Path.Combine(resourceRoot,
                            resource.Path.Replace('/', Path.DirectorySeparatorChar));
                        if (!TryCollectShaderSourceFiles(shaderLibraryFullPath, contentRoot, context.SourceFiles,
                                out errorMessage))
                        {
                            return null;
                        }
                        // asset-browser-v2 1.2：每库模块数 = 提取链读出的源路径条数（两库实测各 16）。
                        // 只写已知读数键（`asset_modules_vulkan` / `asset_modules_d3d12`），测试拿它对照 DOM。
                        if (s_assetModuleReadoutKeys.ContainsKey(resource.Path))
                        {
                            s_assetModuleCounts[resource.Path] = context.SourceFiles.Count;
                        }
                    }
                    IReadOnlyList<AssetEntry> described = resource.Provider.Describe(context);
                    if (described != null)
                    {
                        entries.AddRange(described);
                    }
                }
            }

            // 输出顺序必须稳定（枚举顺序由文件系统决定）：先按 path 去重（`path` 同时是稳定标识；先出现者胜），
            // 再按 path 序数排序。
            var seenPaths = new HashSet<string>(StringComparer.Ordinal);
            var unique = new List<AssetEntry>(entries.Count);
            foreach (AssetEntry entry in entries)
            {
                if (seenPaths.Add(entry.Path))
                {
                    unique.Add(entry);
                }
            }
            unique.Sort((left, right) => string.CompareOrdinal(left.Path, right.Path));
            return unique;
        }

        /// <summary>内容根名字（工程根下的 `CAResources`：shader / 图 / 模型 / 用户 .cs 同根混放）。</summary>
        private const string ContentRootName = "CAResources";

        // ------------------------------------------------------------------------------------
        // 源显示的主线程 IO（editor-code-source-display 2.1 / 2.2 / design D3）
        //
        // 契约：提供者不碰文件系统、不调门面 —— 下面这些活都在主线程命令执行里做完，结果填进
        // AssetContext（SourceFiles / OmittedSourceDirectories），提供者只投影。
        // ------------------------------------------------------------------------------------

        /// <summary>
        /// 工程根：env `CASCADED_EDITOR_PROJECT_ROOT` 优先（测试传临时根），否则资源根的上级。
        /// 不存在 / 路径非法 = 显式错误（不静默按空列表冒充成功，D5）。内容根 = 工程根下的 `CAResources`。
        /// </summary>
        private static bool TryResolveProjectRoot(string resourceRoot, out string projectRoot, out string errorMessage)
        {
            errorMessage = string.Empty;
            projectRoot = string.Empty;
            string configured = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT") ?? string.Empty;
            string candidate;
            if (configured.Length != 0)
            {
                candidate = configured;
            }
            else
            {
                string fullRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(resourceRoot));
                candidate = Path.GetDirectoryName(fullRoot) ?? string.Empty;
                if (candidate.Length == 0)
                {
                    errorMessage = "工程根不可用：资源根 \"" + resourceRoot + "\" 没有上级目录（内容根无从确定）";
                    return false;
                }
            }
            try
            {
                projectRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(candidate));
            }
            catch (Exception ex) when (ex is ArgumentException || ex is NotSupportedException ||
                                       ex is PathTooLongException)
            {
                errorMessage = "工程根不可用：路径非法（\"" + candidate + "\"）：" + ex.Message;
                return false;
            }
            if (!Directory.Exists(projectRoot))
            {
                errorMessage = "工程根不可用：目录不存在（\"" + projectRoot + "\"；来源 " +
                               (configured.Length != 0 ? "CASCADED_EDITOR_PROJECT_ROOT" : "资源根上级") + "）";
                return false;
            }
            return true;
        }

        /// <summary>
        /// 读一个 shLib 文件 → 源路径列表 → 内容根下的 `<源路径>.slang` 源文件信息（相对**内容根** +
        /// 是否存在）。shLib 本身是 ② 产物（在资源根下），还没有编译过时它合法地不存在：跳过并留一行
        /// 日志，不当错误（不静默：日志点名缺哪个文件）。源文件缺失是合法结果（历史路径的 kind 用
        /// missing 变体表达），不在这里失败。
        /// </summary>
        private sealed class CachedShaderSources
        {
            internal long Length;
            internal long LastWriteUtcTicks;
            internal List<string> SourcePaths;
        }

        private static readonly Dictionary<string, CachedShaderSources> s_shaderSourceCache =
            new Dictionary<string, CachedShaderSources>(StringComparer.OrdinalIgnoreCase);

        private static bool TryCollectShaderSourceFiles(string shaderLibraryFullPath, string contentRoot,
            List<AssetSourceFile> sourceFiles, out string errorMessage)
        {
            errorMessage = string.Empty;
            sourceFiles.Clear();
            string rejected = Environment.GetEnvironmentVariable("CASCADED_REJECTED_PROJECT_SHADER_PATH");
            if (!string.IsNullOrEmpty(rejected) && string.Equals(Path.GetFullPath(rejected),
                    Path.GetFullPath(shaderLibraryFullPath), StringComparison.OrdinalIgnoreCase))
                return true; // The host already reports this artifact in Console. Source files remain browsable.
            string fullKey = Path.GetFullPath(shaderLibraryFullPath);
            if (!File.Exists(shaderLibraryFullPath))
            {
                s_shaderSourceCache.Remove(fullKey);
                LogMissingShaderLibraryOnce(shaderLibraryFullPath);
                return true;
            }
            List<string> sourcePaths = null;
            long fileLength = -1;
            long lastWriteTicks = -1;
            try
            {
                var info = new FileInfo(fullKey);
                fileLength = info.Length;
                lastWriteTicks = info.LastWriteTimeUtc.Ticks;
                if (s_shaderSourceCache.TryGetValue(fullKey, out CachedShaderSources cached) &&
                    cached.Length == fileLength && cached.LastWriteUtcTicks == lastWriteTicks)
                {
                    sourcePaths = cached.SourcePaths;
                }
            }
            catch (Exception)
            {
                // Fall through to real FileStream read which reports exact IO error.
            }

            if (sourcePaths == null)
            {
                byte[] bytes;
                try
                {
                    // 原生侧 IOManager 的写批流缓存对着色器库保持着文件打开（写批提交后不关流、进程寿命常驻），
                    // 所以这里照 `AssetDatabase.ReadAllBytes` 的既有写法显式用 FileShare.ReadWrite 读 ——
                    // 默认 `File.ReadAllBytes` 的共享模式（FileShare.Read）会与已有的写句柄冲突，报「文件被
                    // 另一个进程使用」并把整条 list-assets 打成 E_ASSET_ROOT（真实工程开编辑器时的现场）。
                    // 保证边界：只解共享位、不是快照 —— 持有者共享相容、已 flush 且不再写时读到完整字节；
                    // 独占持有者仍在打开时抛 IOException → 下面显式报错，不静默跳过被锁的库。
                    using var stream = new FileStream(shaderLibraryFullPath, FileMode.Open, FileAccess.Read,
                                                      FileShare.ReadWrite);
                    if (stream.Length > int.MaxValue)
                    {
                        throw new IOException("文件过大：" + stream.Length + " 字节（着色器库不可能是这个量级）");
                    }
                    bytes = new byte[(int)stream.Length];
                    int read = 0;
                    while (read < bytes.Length)
                    {
                        int count = stream.Read(bytes, read, bytes.Length - read);
                        if (count == 0)
                        {
                            break;
                        }
                        read += count;
                    }
                    if (read != bytes.Length)
                    {
                        throw new IOException("读取不完整：期望 " + bytes.Length + " 字节，实际 " + read + " 字节");
                    }
                }
                catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException ||
                                           ex is NotSupportedException || ex is ArgumentException)
                {
                    s_shaderSourceCache.Remove(fullKey);
                    errorMessage = "读 shLib 字节失败（源映射需要它）：\"" + shaderLibraryFullPath + "\"：" + ex.Message;
                    return false;
                }
                if (!Assets.ShaderLibrarySources.TryRead(bytes, out sourcePaths, out errorMessage))
                {
                    s_shaderSourceCache.Remove(fullKey);
                    errorMessage = "shLib 源映射失败（\"" + shaderLibraryFullPath + "\"）：" + errorMessage;
                    return false;
                }
                if (fileLength >= 0 && lastWriteTicks >= 0)
                {
                    s_shaderSourceCache[fullKey] = new CachedShaderSources
                    {
                        Length = fileLength,
                        LastWriteUtcTicks = lastWriteTicks,
                        SourcePaths = sourcePaths,
                    };
                }
            }
            foreach (string sourcePath in sourcePaths)
            {
                // 源路径相对内容根（D6 单一基准）：shLib 里写的是 `Shaders/Alpha`，源文件就是
                // `<内容根>/Shaders/Alpha.slang`。
                sourceFiles.Add(BuildSourcePathInfo(contentRoot, sourcePath + ".slang"));
            }
            return true;
        }

        /// <summary>「资源根下没有这个 shLib」只记一次日志（每次枚举都刷一行会盖掉别的读数）。</summary>
        private static void LogMissingShaderLibraryOnce(string shaderLibraryFullPath)
        {
            if (s_absentShaderLibraries.Add(shaderLibraryFullPath))
            {
                Host.LogFromEditor("[编辑器] 源显示：资源根下没有 " + shaderLibraryFullPath +
                                   "（本工程还没编译这个后端；跳过，不是错误）");
            }
        }

        /// <summary>已经点过名的缺失 shLib（只记一次日志）。</summary>
        private static readonly HashSet<string> s_absentShaderLibraries =
            new HashSet<string>(StringComparer.Ordinal);

        /// <summary>
        /// 扫**内容根** `CAResources` 下的用户 `*.cs`（unified-content-resource-model D2 / D5）：引擎 .cs 留在
        /// `Scripting/Managed`，不在内容根里，所以天然不出现；`obj/`（MSBuild 生成产物，含 AssemblyInfo /
        /// AssemblyAttributes）与 `bin/` 一律排除。路径**相对内容根**（如 `Game/GameEntry.cs`），取代旧模型
        /// 里相对工程根的 `Scripting/Managed/Host.cs`。
        /// </summary>
        private static bool TryCollectCSharpSourceFiles(string contentRoot, List<AssetSourceFile> sourceFiles,
            out string errorMessage)
        {
            errorMessage = string.Empty;
            sourceFiles.Clear();
            // ASSET-06 D4：合法无源稀疏工程允许 CAResources/ 不存在，返回空 C# 源列表（不报 E_ASSET_ROOT）。
            if (string.IsNullOrEmpty(contentRoot) || !Directory.Exists(contentRoot))
            {
                return true;
            }
            var handwritten = new List<string>();
            try
            {
                foreach (string file in Directory.EnumerateFiles(contentRoot, "*.cs", SearchOption.AllDirectories))
                {
                    // 通配符在 Windows 上对扩展名有历史怪癖（"*.abc" 也可能命中 ".abcd"）：再按扩展名精确收一次。
                    if (!Path.GetExtension(file).Equals(".cs", StringComparison.OrdinalIgnoreCase))
                    {
                        continue;
                    }
                    string relativeFromRoot = Path.GetRelativePath(contentRoot, file).Replace('\\', '/');
                    if (IsBuildArtifactPath(relativeFromRoot))
                    {
                        continue;
                    }
                    handwritten.Add(relativeFromRoot);
                }
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException ||
                                       ex is NotSupportedException || ex is ArgumentException)
            {
                errorMessage = "扫内容根的 C# 源失败：\"" + contentRoot + "\"：" + ex.Message;
                return false;
            }
            handwritten.Sort(StringComparer.Ordinal);
            foreach (string sourcePath in handwritten)
            {
                sourceFiles.Add(BuildSourcePathInfo(contentRoot, sourcePath));
            }
            return true;
        }

        /// <summary>收集内容根下全部相对子目录（含空目录），排除构建产物（obj/bin）与重解析点。</summary>
        private static List<string> CollectContentDirectories(string contentRoot)
        {
            var found = new List<string>();
            if (string.IsNullOrEmpty(contentRoot) || !Directory.Exists(contentRoot))
            {
                return found;
            }
            var pending = new Stack<string>();
            pending.Push(contentRoot);
            while (pending.Count > 0)
            {
                string current = pending.Pop();
                IEnumerable<string> children;
                try
                {
                    children = Directory.EnumerateDirectories(current);
                }
                catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
                {
                    continue;
                }
                foreach (string dir in children)
                {
                    try
                    {
                        if ((File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0)
                        {
                            continue;
                        }
                    }
                    catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
                    {
                        continue;
                    }
                    string relative = Path.GetRelativePath(contentRoot, dir).Replace('\\', '/');
                    if (relative.Length == 0 || relative == "." || IsRestrictedAssetPath(relative))
                    {
                        continue;
                    }
                    found.Add(relative);
                    pending.Push(dir);
                }
            }
            found.Sort(StringComparer.Ordinal);
            return found;
        }

        private static bool IsRestrictedAssetPath(string relativePath)
        {
            if (string.IsNullOrEmpty(relativePath))
            {
                return false;
            }
            string[] segments = relativePath.Replace('\\', '/').Split('/');
            foreach (string segment in segments)
            {
                if (segment.Equals("obj", StringComparison.OrdinalIgnoreCase) ||
                    segment.Equals("bin", StringComparison.OrdinalIgnoreCase) ||
                    segment.EndsWith(".shlib", StringComparison.OrdinalIgnoreCase))
                {
                    return true;
                }
            }
            return false;
        }

        /// <summary>构建产物路径：任意目录段是 `obj` / `bin`（不区分大小写）即排除；最后一段是文件名。</summary>
        private static bool IsBuildArtifactPath(string relativePath)
        {
            string[] segments = relativePath.Split('/');
            for (int index = 0; index + 1 < segments.Length; ++index)
            {
                if (segments[index].Equals("obj", StringComparison.OrdinalIgnoreCase) ||
                    segments[index].Equals("bin", StringComparison.OrdinalIgnoreCase))
                {
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// 按源路径（相对**内容根**）填一条源文件信息：只算**源路径 + 是否存在**（提供者据此选 kind），
        /// 不读大小 / 修改时间，也不查注册状态（那些是用户没要求的固定元数据，D5 删）。
        /// </summary>
        private static AssetSourceFile BuildSourcePathInfo(string contentRoot, string sourcePath)
        {
            string fullPath = Path.Combine(contentRoot, sourcePath.Replace('/', Path.DirectorySeparatorChar));
            return new AssetSourceFile
            {
                Path = sourcePath,
                Exists = File.Exists(fullPath),
            };
        }

        /// <summary>
        /// 「生成绑定源」的取回目录（相对工程根）：`out/build/&lt;preset&gt;/codegen/bindings`。`&lt;preset&gt;`
        /// 从编辑器服务程序集位置推导（`&lt;repo&gt;/out/build/&lt;preset&gt;/bin/Scripting.Managed.dll`）；
        /// 布局不认识时退到 `out/build`（仍点名取回区，绝不把略去这件事静默隐藏）。
        /// </summary>
        private static string ResolveCodegenBindingsRelativePath()
        {
            string assemblyDirectory = Path.GetDirectoryName(typeof(EditorService).Assembly.Location) ??
                                       string.Empty;
            if (assemblyDirectory.Length != 0)
            {
                var bin = new DirectoryInfo(assemblyDirectory);
                DirectoryInfo preset = bin.Parent;
                DirectoryInfo build = preset?.Parent;
                DirectoryInfo outDirectory = build?.Parent;
                if (bin.Name.Equals("bin", StringComparison.OrdinalIgnoreCase) &&
                    preset != null && build != null && outDirectory != null &&
                    build.Name.Equals("build", StringComparison.OrdinalIgnoreCase) &&
                    outDirectory.Name.Equals("out", StringComparison.OrdinalIgnoreCase))
                {
                    return "out/build/" + preset.Name + "/codegen/bindings";
                }
            }
            return "out/build";
        }

        /// <summary>
        /// 与上次成功枚举的路径快照比对，有增删就广播 `assets-changed`（fields 只有 added / removed）。
        /// 首次成功枚举只记快照、不发事件（没有"上一次"可比）；其它客户端收到事件后重发 list-assets。
        /// </summary>
        private static void BroadcastAssetsChangedIfNeeded(List<AssetEntry> assets, List<string> directories) =>
            BroadcastAssetsChangedIfNeededWithResult(assets, directories);

        private static bool BroadcastAssetsChangedIfNeededWithResult(List<AssetEntry> assets, List<string> directories)
        {
            bool broadcast = false;
            var current = new HashSet<string>(StringComparer.Ordinal);
            foreach (AssetEntry entry in assets)
            {
                current.Add(entry.Path);
            }
            var currentDirs = new HashSet<string>(directories, StringComparer.Ordinal);
            if (s_lastAssetPaths != null)
            {
                int added = 0;
                int removed = 0;
                foreach (string path in current)
                {
                    if (!s_lastAssetPaths.Contains(path))
                    {
                        ++added;
                    }
                }
                foreach (string path in s_lastAssetPaths)
                {
                    if (!current.Contains(path))
                    {
                        ++removed;
                    }
                }
                if (s_lastAssetDirectories != null)
                {
                    foreach (string dir in currentDirs)
                    {
                        if (!s_lastAssetDirectories.Contains(dir))
                        {
                            ++added;
                        }
                    }
                    foreach (string dir in s_lastAssetDirectories)
                    {
                        if (!currentDirs.Contains(dir))
                        {
                            ++removed;
                        }
                    }
                }
                if (added != 0 || removed != 0)
                {
                    Broadcast(EditorProtocol.BuildAssetsChangedEvent(added, removed));
                    Host.LogFromEditor("[编辑器] 资产变化：新增 " + added + "、移除 " + removed +
                                       " 条（已广播 assets-changed）");
                    broadcast = true;
                }
            }
            s_lastAssetPaths = current;
            s_lastAssetDirectories = currentDirs;
            return broadcast;
        }

        private static bool TryResolve(int objectId, out EditorObject target, out string errorCode,
            out string errorMessage)
        {
            target = null;
            errorCode = string.Empty;
            errorMessage = string.Empty;
            if (s_invalidated.Contains(objectId))
            {
                errorCode = EditorProtocol.ErrorObjectInvalidated;
                errorMessage = "对象 " + objectId + " 已失效";
                return false;
            }
            if (!s_objects.TryGetValue(objectId, out target))
            {
                errorCode = EditorProtocol.ErrorUnknownObject;
                errorMessage = "未知对象编号 " + objectId;
                return false;
            }
            return true;
        }

        private static bool TryReadTitle(EditorObject obj, out string title, out string errorCode,
            out string errorMessage)
        {
            title = string.Empty;
            errorCode = string.Empty;
            errorMessage = string.Empty;
            try
            {
                title = obj.Window.GetWindowName();
                NoteNativeCall();
                return true;
            }
            catch (ObjectDisposedException)
            {
                Invalidate(obj, "读标题时表面已释放");
                errorCode = EditorProtocol.ErrorObjectInvalidated;
                errorMessage = "对象 " + obj.Id + " 已失效";
                return false;
            }
            catch (IWindowException ex)
            {
                Invalidate(obj, "读标题时绑定失效：" + ex.Code);
                errorCode = EditorProtocol.ErrorObjectInvalidated;
                errorMessage = "对象 " + obj.Id + " 的绑定失效（错误码 " + ex.Code + "）";
                return false;
            }
        }

        private static bool TryReadSize(EditorObject obj, out int width, out int height, out string errorCode,
            out string errorMessage)
        {
            width = 0;
            height = 0;
            errorCode = string.Empty;
            errorMessage = string.Empty;
            try
            {
                var size = obj.Window.GetWindowSize();
                NoteNativeCall();
                width = size.X;
                height = size.Y;
                return true;
            }
            catch (ObjectDisposedException)
            {
                Invalidate(obj, "读尺寸时表面已释放");
                errorCode = EditorProtocol.ErrorObjectInvalidated;
                errorMessage = "对象 " + obj.Id + " 已失效";
                return false;
            }
            catch (IWindowException ex)
            {
                Invalidate(obj, "读尺寸时绑定失效：" + ex.Code);
                errorCode = EditorProtocol.ErrorObjectInvalidated;
                errorMessage = "对象 " + obj.Id + " 的绑定失效（错误码 " + ex.Code + "）";
                return false;
            }
        }

        private static bool TrySnapshot(EditorObject obj, out EditorObjectSnapshot snapshot, out string errorCode,
            out string errorMessage)
        {
            snapshot = null;
            if (!TryReadTitle(obj, out string title, out errorCode, out errorMessage))
            {
                return false;
            }
            if (!TryReadSize(obj, out int width, out int height, out errorCode, out errorMessage))
            {
                return false;
            }
            snapshot = new EditorObjectSnapshot { Id = obj.Id, Title = title, Width = width, Height = height };
            return true;
        }

        private static void SetTitleCore(EditorObject obj, string title)
        {
            obj.Window.SetWindowName(title);
            NoteNativeCall();
            Broadcast(EditorProtocol.BuildChangedEvent(obj.Id, new Dictionary<string, object>
            {
                ["title"] = title,
            }));
        }

        private static void SetSizeCore(EditorObject obj, int width, int height)
        {
            obj.Window.SetWindowSize(width, height);
            NoteNativeCall();
            // Windows 上尺寸回调在 SetWindowSize 内同步触发；这里仍读一次真实尺寸再同步布局（幂等），
            // 避免"回调没来"的平台上分栏与读数落后。结果值来自真实读回，不是请求值的乐观回显。
            var size = obj.Window.GetWindowSize();
            NoteNativeCall();
            SyncLayout(size.X, size.Y, "set-size");
        }

        // ------------------------------------------------------------------------------------
        // 监听线程（网络 I/O；绝不调用引擎）
        // ------------------------------------------------------------------------------------

        private static void ListenerLoop()
        {
            // 没有 `HttpListener.Pending`（BCL 不提供）：用 `GetContextAsync()` 的非阻塞轮询 —— 同一个
            // 监听线程既接新连接，也轮询已连接客户端的收发；停止由 `Shutdown` 里的 `Stop()` 让任务失败退出。
            Task<HttpListenerContext> pendingContext = null;
            try
            {
                if (s_listener != null)
                {
                    pendingContext = s_listener.GetContextAsync();
                }
            }
            catch (Exception ex)
            {
                Host.LogFromEditor("[编辑器] 监听线程启动失败：" + ex.GetType().Name + ":" + ex.Message);
                return;
            }
            while (!s_listenerStop)
            {
                try
                {
                    if (pendingContext != null && pendingContext.IsCompleted)
                    {
                        HttpListenerContext context = null;
                        if (pendingContext.Status == TaskStatus.RanToCompletion)
                        {
                            context = pendingContext.Result;
                        }
                        pendingContext = null;
                        if (context != null)
                        {
                            HandleContext(context);
                        }
                        if (!s_listenerStop && s_listener != null && s_listener.IsListening)
                        {
                            pendingContext = s_listener.GetContextAsync();
                        }
                    }
                }
                catch (HttpListenerException)
                {
                    break;
                }
                catch (ObjectDisposedException)
                {
                    break;
                }
                catch (Exception ex)
                {
                    Host.LogFromEditor("[编辑器] 监听线程异常：" + ex.GetType().Name + ":" + ex.Message);
                }

                EditorClient[] snapshot;
                lock (s_clientsLock)
                {
                    snapshot = s_clients.ToArray();
                }
                foreach (EditorClient client in snapshot)
                {
                    PollClient(client);
                }
                Thread.Sleep(2);
            }
            CloseAllClients("监听线程退出");
        }

        private static void HandleContext(HttpListenerContext context)
        {
            string path = context.Request.Url?.AbsolutePath ?? "/";
            if (path == "/ws")
            {
                if (!context.Request.IsWebSocketRequest)
                {
                    WriteResponse(context, 400, "text/plain; charset=utf-8",
                        Encoding.UTF8.GetBytes("WebSocket 握手请求无效：缺少 Upgrade 头"));
                    return;
                }
                AcceptWebSocket(context);
                return;
            }
            if (string.Equals(path, "/api/thumb", StringComparison.OrdinalIgnoreCase))
            {
                ServeThumbnail(context);
                return;
            }
            ServeStatic(context, path);
        }

        private static void ServeThumbnail(HttpListenerContext context)
        {
            try
            {
                string method = context.Request.HttpMethod ?? string.Empty;
                bool isGet = string.Equals(method, "GET", StringComparison.OrdinalIgnoreCase);
                bool isHead = string.Equals(method, "HEAD", StringComparison.OrdinalIgnoreCase);
                if (!isGet && !isHead)
                {
                    context.Response.StatusCode = 405;
                    context.Response.Headers["Allow"] = "GET, HEAD";
                    byte[] msg = Encoding.UTF8.GetBytes("Method Not Allowed");
                    context.Response.ContentType = "text/plain; charset=utf-8";
                    context.Response.ContentLength64 = msg.Length;
                    context.Response.OutputStream.Write(msg, 0, msg.Length);
                    context.Response.Close();
                    return;
                }

                if (!TryExtractRawQueryParam(context.Request.Url?.Query, "path", out string relPath) ||
                    string.IsNullOrWhiteSpace(relPath))
                {
                    WriteThumbnailResponse(context, new ThumbnailResult(400, "text/plain; charset=utf-8",
                        Encoding.UTF8.GetBytes("Missing path query parameter.")), isHead);
                    return;
                }

                ResolveThumbnailRoots(out string sourceRoot, out string assetRoot);
                string ifNoneMatch = context.Request.Headers["If-None-Match"];
                var result = AssetThumbnails.Serve(relPath, sourceRoot, assetRoot, ifNoneMatch);
                WriteThumbnailResponse(context, result, isHead);
            }
            catch (Exception ex)
            {
                try
                {
                    WriteThumbnailResponse(context, new ThumbnailResult(500, "text/plain; charset=utf-8",
                        Encoding.UTF8.GetBytes("Thumbnail error: " + ex.Message)), isHead: false);
                }
                catch (Exception)
                {
                }
            }
        }

        private static void WriteThumbnailResponse(HttpListenerContext context, ThumbnailResult result, bool isHead)
        {
            var response = context.Response;
            response.StatusCode = result.StatusCode;
            response.Headers["Cache-Control"] = "no-cache";
            if (!string.IsNullOrEmpty(result.ETag))
                response.Headers["ETag"] = result.ETag;

            if (result.StatusCode == 304)
            {
                response.Close();
                return;
            }

            response.ContentType = result.ContentType ?? "application/octet-stream";
            byte[] body = result.Body ?? Array.Empty<byte>();
            response.ContentLength64 = body.Length;
            if (!isHead && body.Length > 0)
            {
                response.OutputStream.Write(body, 0, body.Length);
            }
            response.Close();
        }

        private static void AcceptWebSocket(HttpListenerContext context)
        {
            WebSocket socket;
            try
            {
                // AcceptWebSocketAsync 返回的是 HttpListenerWebSocketContext，WebSocket 在它的属性上。
                HttpListenerWebSocketContext webSocketContext =
                    context.AcceptWebSocketAsync(null).GetAwaiter().GetResult();
                socket = webSocketContext.WebSocket;
            }
            catch (Exception ex)
            {
                Host.LogFromEditor("[编辑器] WebSocket 升级失败：" + ex.GetType().Name + ":" + ex.Message);
                try
                {
                    context.Response.StatusCode = 500;
                    context.Response.Close();
                }
                catch (Exception)
                {
                }
                return;
            }
            var client = new EditorClient
            {
                Id = Interlocked.Increment(ref s_nextClientId),
                Socket = socket,
                Remote = context.Request.RemoteEndPoint?.ToString() ?? "?",
            };
            lock (s_clientsLock)
            {
                s_clients.Add(client);
            }
            StartReceive(client);
            Host.LogFromEditor("[编辑器] 客户端 #" + client.Id + " 已连接（" + client.Remote + "）");
        }

        /// <summary>
        /// 解析面板静态根目录（bin/editor-web）。**必须返回绝对路径**：
        /// hostfxr 宿主加载下 AppContext.BaseDirectory 可能是空字符串（实测错误日志里 root 打印成相对
        /// "editor-web"，相对 CWD 解析不到 bin/editor-web/，面板永远 503），此时改用程序集所在目录
        /// （hostfxr 下 Assembly.Location 是 bin/Scripting.Managed.dll）的 bin/ 拼 editor-web。
        /// 解析结果原样打日志，供视觉验收/HTTP 核对绝对路径。
        /// </summary>
        private static string ResolveEditorWebRoot()
        {
            string baseDirectory = AppContext.BaseDirectory;
            if (!string.IsNullOrEmpty(baseDirectory))
            {
                return Path.GetFullPath(Path.Combine(baseDirectory, "editor-web"));
            }
            string assemblyLocation = typeof(EditorService).Assembly.Location;
            if (!string.IsNullOrEmpty(assemblyLocation))
            {
                string assemblyDirectory = Path.GetDirectoryName(assemblyLocation);
                if (!string.IsNullOrEmpty(assemblyDirectory))
                {
                    return Path.GetFullPath(Path.Combine(assemblyDirectory, "editor-web"));
                }
            }
            // 最后兜底：进程可执行文件所在目录（tester 的 bin/）。仍然解析成绝对路径并照常打日志。
            string processPath = Environment.ProcessPath ?? string.Empty;
            string processDirectory = processPath.Length == 0 ? string.Empty : Path.GetDirectoryName(processPath) ?? string.Empty;
            if (processDirectory.Length != 0)
            {
                return Path.GetFullPath(Path.Combine(processDirectory, "editor-web"));
            }
            return Path.GetFullPath("editor-web");
        }

        private static void ServeStatic(HttpListenerContext context, string path)
        {
            string root = ResolveEditorWebRoot();
            if (!s_staticRootLogged)
            {
                s_staticRootLogged = true;
                // 走双通道（宿主日志 + 读数文件）：`TestEditorWindowPanel` 的静态页判据必须拿**服务实际用的
                // 这个绝对路径**当期望值。用测试端自己的 CWD 相对探测会和服务不一致 —— 1.11 把静态根从
                // CWD 相对改成绝对路径之后，cwd=仓库根时探测 false、服务却 200（那正是 editor 批遗留的
                // hasIndex bug）；读数文件在可见窗口模式（不带 --headless）下同样可读，所以放这条通道。
                LogServiceMarker("[编辑器] 面板静态根：" + root);
            }
            string index = Path.Combine(root, "index.html");
            if (!File.Exists(index))
            {
                const string message =
                    "<!doctype html><meta charset=\"utf-8\"><title>编辑器界面资源未构建</title>" +
                    "<h1>编辑器界面资源未构建</h1><p>原因：缺 node 或构建步被跳过（bin/editor-web/index.html 不存在）。</p>" +
                    "<p>按 EditorWeb/README.md 构建面板（npm ci &amp;&amp; npm run build，然后重新跑 python build.py）。</p>" +
                    "<p>协议端点 /ws 不受影响，可直接用 WebSocket 客户端调试。</p>";
                WriteResponse(context, 503, "text/html; charset=utf-8", Encoding.UTF8.GetBytes(message));
                if (!s_staticErrorLogged)
                {
                    s_staticErrorLogged = true;
                    Host.LogFromEditor("[编辑器] 面板静态资源缺失：" + root +
                                       " 下没有 index.html —— 已返回说明原因的错误页（503），不是静默 404");
                }
                return;
            }
            if (path == "/")
            {
                path = "/index.html";
            }
            // dock 页面（editor-asset-browser 3.1）：assets.html 单独缺失时**不能**退回 404 纯文本 ——
            // 返回说明"资产浏览器页面未构建"的错误页并写日志。dock 控制器的导航判据把 4xx/5xx 当失败
            //（EditorWindow.OnDockNavigationCompleted），于是编辑器明确禁用而不是显示一个空壳 dock。
            if (path == "/assets.html" && !File.Exists(Path.Combine(root, "assets.html")))
            {
                const string dockMessage =
                    "<!doctype html><meta charset=\"utf-8\"><title>资产浏览器页面未构建</title>" +
                    "<h1>资产浏览器页面未构建</h1><p>原因：bin/editor-web/assets.html 不存在（缺 node 或构建步被跳过）。</p>" +
                    "<p>按 EditorWeb/README.md 构建面板（npm ci &amp;&amp; npm run build，然后重新跑 python build.py）。</p>";
                WriteResponse(context, 503, "text/html; charset=utf-8", Encoding.UTF8.GetBytes(dockMessage));
                if (!s_dockStaticErrorLogged)
                {
                    s_dockStaticErrorLogged = true;
                    Host.LogFromEditor("[编辑器] 资产浏览器页面缺失：" + root +
                                       " 下没有 assets.html —— 已返回说明原因的错误页（503），不是静默 404");
                }
                return;
            }
            // 渲染原型页（editor-web-render-spike 1.2）：spike.html 单独缺失时返回说明原因的错误页并写日志，
            // 原型窗的导航判据把 4xx/5xx 当失败，于是明确禁用而不是显示一个空壳。
            if (path == "/spike.html" && !File.Exists(Path.Combine(root, "spike.html")))
            {
                const string spikeMessage =
                    "<!doctype html><meta charset=\"utf-8\"><title>渲染原型页面未构建</title>" +
                    "<h1>渲染原型页面未构建</h1><p>原因：bin/editor-web/spike.html 不存在（缺 node 或构建步被跳过）。</p>" +
                    "<p>按 EditorWeb/README.md 构建面板（npm ci &amp;&amp; npm run build，然后重新跑 python build.py）。</p>";
                WriteResponse(context, 503, "text/html; charset=utf-8", Encoding.UTF8.GetBytes(spikeMessage));
                if (!s_spikeStaticErrorLogged)
                {
                    s_spikeStaticErrorLogged = true;
                    Host.LogFromEditor("[编辑器] 渲染原型页面缺失：" + root +
                                       " 下没有 spike.html —— 已返回说明原因的错误页（503），不是静默 404");
                }
                return;
            }
            // RENDER-02 D3：内置只读动画拓扑页（anim-graph.html）单独缺失时的显式 503 中文诊断页，
            // 与 assets.html / spike.html 语义完全对齐（不是静默 404）。
            if (path == "/anim-graph.html" && !File.Exists(Path.Combine(root, "anim-graph.html")))
            {
                const string animGraphMessage =
                    "<!doctype html><meta charset=\"utf-8\"><title>动画拓扑页面未构建</title>" +
                    "<h1>动画拓扑页面未构建</h1><p>原因：bin/editor-web/anim-graph.html 不存在（缺 node 或构建步被跳过）。</p>" +
                    "<p>按 EditorWeb/README.md 构建面板（npm ci &amp;&amp; npm run build，然后重新跑 python build.py）。</p>";
                WriteResponse(context, 503, "text/html; charset=utf-8", Encoding.UTF8.GetBytes(animGraphMessage));
                if (!s_animGraphStaticErrorLogged)
                {
                    s_animGraphStaticErrorLogged = true;
                    Host.LogFromEditor("[编辑器] 动画拓扑页面缺失：" + root +
                                       " 下没有 anim-graph.html —— 已返回说明原因的错误页（503），不是静默 404");
                }
                return;
            }
            string relative = path.TrimStart('/').Replace('/', Path.DirectorySeparatorChar);
            string candidate;
            try
            {
                candidate = Path.GetFullPath(Path.Combine(root, relative));
            }
            catch (Exception)
            {
                WriteResponse(context, 400, "text/plain; charset=utf-8", Encoding.UTF8.GetBytes("路径非法"));
                return;
            }
            string rootPrefix = root.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
            if (!candidate.StartsWith(rootPrefix, StringComparison.OrdinalIgnoreCase) || !File.Exists(candidate))
            {
                WriteResponse(context, 404, "text/plain; charset=utf-8", Encoding.UTF8.GetBytes("找不到资源"));
                return;
            }
            byte[] body;
            try
            {
                body = File.ReadAllBytes(candidate);
            }
            catch (Exception ex)
            {
                WriteResponse(context, 500, "text/plain; charset=utf-8",
                    Encoding.UTF8.GetBytes("读取静态文件失败：" + ex.Message));
                return;
            }
            WriteResponse(context, 200, ContentType(candidate), body);
        }

        private static void WriteResponse(HttpListenerContext context, int status, string contentType, byte[] body)
        {
            try
            {
                context.Response.StatusCode = status;
                context.Response.ContentType = contentType;
                context.Response.ContentLength64 = body.Length;
                context.Response.OutputStream.Write(body, 0, body.Length);
                context.Response.OutputStream.Close();
            }
            catch (Exception)
            {
                // 客户端提前断开：只影响这一个请求。
            }
        }

        private static string ContentType(string file)
        {
            switch (Path.GetExtension(file).ToLowerInvariant())
            {
                case ".html":
                case ".htm":
                    return "text/html; charset=utf-8";
                case ".js":
                case ".mjs":
                    return "text/javascript; charset=utf-8";
                case ".css":
                    return "text/css; charset=utf-8";
                case ".json":
                case ".map":
                    return "application/json; charset=utf-8";
                case ".svg":
                    return "image/svg+xml";
                case ".png":
                    return "image/png";
                case ".ico":
                    return "image/x-icon";
                default:
                    return "application/octet-stream";
            }
        }

        // ---- 客户端收发（只在监听线程）----

        private static void StartReceive(EditorClient client)
        {
            try
            {
                client.ReceiveTask = client.Socket.ReceiveAsync(new ArraySegment<byte>(client.Buffer),
                    CancellationToken.None);
            }
            catch (Exception)
            {
                client.CloseAfterSend = true;
            }
        }

        private static void PollClient(EditorClient client)
        {
            if (client.Closed)
            {
                return;
            }
            if (client.ReceiveTask != null && client.ReceiveTask.IsCompleted)
            {
                Task<WebSocketReceiveResult> task = client.ReceiveTask;
                client.ReceiveTask = null;
                if (task.IsFaulted || task.IsCanceled)
                {
                    CloseClient(client, "接收失败");
                    return;
                }
                WebSocketReceiveResult result = task.Result;
                if (result.MessageType == WebSocketMessageType.Close)
                {
                    client.CloseAfterSend = true;
                }
                else if (result.MessageType == WebSocketMessageType.Binary)
                {
                    Enqueue(client, EditorProtocol.BuildError(0, EditorProtocol.ErrorBadMessage,
                        "不支持二进制帧，本协议只收 UTF-8 文本帧"));
                    client.CloseAfterSend = true;
                }
                else
                {
                    if (result.Count > 0)
                    {
                        client.ReceiveBuffer.Write(client.Buffer, 0, result.Count);
                    }
                    if (!result.EndOfMessage)
                    {
                        StartReceive(client);
                    }
                    else
                    {
                        string text = Encoding.UTF8.GetString(client.ReceiveBuffer.ToArray());
                        client.ReceiveBuffer.SetLength(0);
                        HandleClientText(client, text);
                        if (!client.CloseAfterSend)
                        {
                            StartReceive(client);
                        }
                    }
                }
            }

            if (client.SendTask != null && client.SendTask.IsCompleted)
            {
                if (client.SendTask.IsFaulted || client.SendTask.IsCanceled)
                {
                    CloseClient(client, "发送失败");
                    return;
                }
                client.SendTask = null;
            }
            // CloseAfterSend 的客户端也要先把队列里的消息发完（例如 E_PROTOCOL_VERSION 的拒绝结果），
            // 队列清空、发送任务结束后才关连接；早先这里多了 `!CloseAfterSend` 条件，导致拒绝结果
            // 永远发不出去、连接也不关（⑧ 超时的根因）。
            if (client.SendTask == null && client.SendQueue.TryDequeue(out string message))
            {
                try
                {
                    byte[] bytes = Encoding.UTF8.GetBytes(message);
                    client.SendTask = client.Socket.SendAsync(new ArraySegment<byte>(bytes),
                        WebSocketMessageType.Text, true, CancellationToken.None);
                }
                catch (Exception)
                {
                    CloseClient(client, "发送异常");
                    return;
                }
            }
            if (client.CloseAfterSend && client.SendQueue.IsEmpty && client.SendTask == null)
            {
                CloseClient(client, "关闭连接");
            }
        }

        private static void HandleClientText(EditorClient client, string text)
        {
            if (!EditorProtocol.TryParse(text, out EditorInbound inbound, out int requestId, out string errorCode,
                    out string errorMessage))
            {
                Enqueue(client, EditorProtocol.BuildError(requestId, errorCode, errorMessage));
                return;
            }
            if (inbound.Kind == EditorInboundKind.Hello)
            {
                if (client.Handshaken)
                {
                    Enqueue(client, EditorProtocol.BuildError(0, EditorProtocol.ErrorBadMessage,
                        "重复的 hello（本连接已经握手）"));
                    return;
                }
                if (inbound.ProtocolVersion != EditorProtocol.Version)
                {
                    Enqueue(client, EditorProtocol.BuildError(0, EditorProtocol.ErrorProtocolVersion,
                        "协议版本不符：客户端 " + inbound.ProtocolVersion + "，服务端 " + EditorProtocol.Version));
                    client.CloseAfterSend = true;
                    return;
                }
                client.Handshaken = true;
                inbound.Client = client;
                s_inbound.Enqueue(inbound);
                return;
            }
            if (!client.Handshaken)
            {
                Enqueue(client, EditorProtocol.BuildError(requestId, EditorProtocol.ErrorBadMessage,
                    "hello 之前不能发命令"));
                client.CloseAfterSend = true;
                return;
            }
            inbound.Client = client;
            // M3（工件修订）：入队即打一行（监听线程）。C++ 用例在"不 Tick"的窗口期先看到这行，
            // 再断言标题未变 —— 排除"命令还没到"的假阴性。
            // 渲染原型的三类消息（PROTOCOL.md §7）没有 `command` 字段，`inbound.Command` 为 null：
            // 这里按 kind 分别打，**不许无条件解引用 Command**（否则页面第一条 spike-hello 就让监听线程
            // 抛 NullReferenceException，进程 0xC0000005 崩掉）。
            if (inbound.Command != null)
            {
                LogServiceMarker("[编辑器] 命令已入队（监听线程）：requestId=" + requestId + " command=" +
                                 inbound.Command.Name);
            }
            else
            {
                LogServiceMarker("[编辑器] 渲染原型消息已入队（监听线程）：kind=" + inbound.Kind);
            }
            s_inbound.Enqueue(inbound);
        }

        private static void Enqueue(EditorClient client, string message)
        {
            if (client == null)
            {
                return;
            }
            client.SendQueue.Enqueue(message);
        }

        internal static void RefreshAssetDescriptions() =>
            Broadcast(EditorProtocol.BuildAssetsChangedEvent(0, 0));

        private static void Broadcast(string message)
        {
            EditorClient[] snapshot;
            lock (s_clientsLock)
            {
                snapshot = s_clients.ToArray();
            }
            foreach (EditorClient client in snapshot)
            {
                client.SendQueue.Enqueue(message);
            }
        }

        /// <summary>发给除发送者以外的所有客户端（渲染原型的帧转发：C++ 驱动发进来、原型页收到）。</summary>
        private static void BroadcastExcept(EditorClient sender, string message)
        {
            EditorClient[] snapshot;
            lock (s_clientsLock)
            {
                snapshot = s_clients.ToArray();
            }
            foreach (EditorClient client in snapshot)
            {
                if (ReferenceEquals(client, sender))
                {
                    continue;
                }
                client.SendQueue.Enqueue(message);
            }
        }

        private static void CloseClient(EditorClient client, string reason)
        {
            if (client.Closed)
            {
                return;
            }
            client.Closed = true;
            lock (s_clientsLock)
            {
                s_clients.Remove(client);
            }
            try
            {
                if (client.Socket.State == WebSocketState.Open ||
                    client.Socket.State == WebSocketState.CloseReceived)
                {
                    client.Socket.CloseAsync(WebSocketCloseStatus.NormalClosure, string.Empty,
                        CancellationToken.None).Wait(200);
                }
            }
            catch (Exception)
            {
            }
            try
            {
                client.Socket.Dispose();
            }
            catch (Exception)
            {
            }
            Host.LogFromEditor("[编辑器] 客户端 #" + client.Id + " 断开（" + reason + "）");
        }

        private static void CloseAllClients(string reason)
        {
            EditorClient[] snapshot;
            lock (s_clientsLock)
            {
                snapshot = s_clients.ToArray();
                s_clients.Clear();
            }
            foreach (EditorClient client in snapshot)
            {
                try
                {
                    client.Socket.Abort();
                }
                catch (Exception)
                {
                }
            }
            if (snapshot.Length != 0)
            {
                Host.LogFromEditor("[编辑器] " + reason + "：断开 " + snapshot.Length + " 个客户端");
            }
        }

        // ------------------------------------------------------------------------------------
        // 读数行（D9 / D11 的数据源）
        // ------------------------------------------------------------------------------------

        private static void EmitReadings()
        {
            using var scope = Profiler.Scope("Editor.ServiceReadings");
            int clientCount;
            lock (s_clientsLock)
            {
                clientCount = s_clients.Count;
            }
            string line = "[编辑器 读数] probe=editor" +
                " tick=" + s_tick +
                // 仅后端模式（1.1 / D1）：off 时没有壳窗，但「窗非空」不能是 running 的前提 ——
                // state=running 只要求状态机进到 2；shell= 字段把门控值写进读数，防止 off 被当成
                // 「还没建好」的 starting。`stay-starting` 自检把判据退回旧式（窗非空才 running），
                // 用来证明这条判据能变红。
                " state=" + (s_state == 2 &&
                             (ShellSelftest == "stay-starting"
                                 ? (s_window != null || s_spikeWindow != null)
                                 : (!ShellEnabled || s_window != null || s_spikeWindow != null))
                                 ? "running"
                                 : "starting") +
                " shell=" + (ShellEnabled ? "on" : "off") +
                " mode=main-thread" +
                " port=" + s_port +
                " clients=" + clientCount +
                " objects=" + s_objects.Count +
                " invalidated=" + s_invalidatedCount +
                " shellClosed=" + (s_shellClosed ? 1 : 0) +
                " windowSelf=" + s_windowSelf +
                " client=" + (s_window == null ? "0x0" : s_window.ClientWidth + "x" + s_window.ClientHeight) +
                // D9：三分区 —— 检查器右上（高 = 客户区高 − dock 高）、视口左上（同高）、dock 底部通栏。
                " panel=" + (s_window == null ? "-" : s_window.ViewportWidth + ",0," + s_window.PanelWidth +
                                                "," + s_window.ViewportHeight) +
                " viewport=" + (s_window == null ? "-" : "0,0," + s_window.ViewportWidth + "," +
                                                  s_window.ViewportHeight) +
                " dock=" + (s_window == null ? "-" : "0," + (s_window.ClientHeight - s_window.DockHeight) + "," +
                                               s_window.ClientWidth + "," + s_window.DockHeight) +
                " controller=" + (s_window != null && s_window.ControllerReady ? 1 : 0) +
                " nav=" + (s_window != null && s_window.NavigationDone ? 1 : 0) +
                " navHttp=" + (s_window == null ? 0 : s_window.NavigationHttpStatus) +
                " dockController=" + (s_window != null && s_window.DockControllerReady ? 1 : 0) +
                " dockNav=" + (s_window != null && s_window.DockNavigationDone ? 1 : 0) +
                " dockNavHttp=" + (s_window == null ? 0 : s_window.DockNavigationHttpStatus) +
                " exec=" + (s_scene == null ? 0 : s_scene.ExecuteFrames) +
                " capture=" + (s_scene == null ? "0x0" : s_scene.ViewportWidth + "x" + s_scene.ViewportHeight) +
                " graphSelf=" + (s_scene == null ? 0UL : s_scene.GraphSelf) +
                " presentGraphSelf=" + (s_scene?.PresentationGraphSelf ?? 0UL) +
                " captureSelf=" + (s_scene == null ? 0UL : s_scene.CaptureSelf) +
                " wtarget=" + (s_scene == null ? "0x0" : s_scene.WindowTargetWidth + "x" + s_scene.WindowTargetHeight) +
                " passes=" + (s_scene == null ? 0u : s_scene.PassCount) +
                " presents=" + (s_scene == null ? 0 : s_scene.PresentCount) +
                " nativeCalls=" + s_nativeCalls +
                " cmdRequest=" + s_lastCommandRequest +
                " cmds=" + s_commandCount +
                " cmdCalls=" + s_cmdCalls +
                " lastCmd=" + (s_lastCommandName.Length == 0 ? "-" : s_lastCommandName) +
                // asset-browser-v2 1.2：每库模块数读数（= 提取链读出的源路径条数）。测试拿它对照资产树里
                // 库目录的 DOM 子行数，读数出口固定为这两个键（未枚举过 / off 时为 0）。
                " asset_list_total=" + s_listedAssetCount + " asset_list_visible=" + s_listedVisibleCount +
                " asset_list_outside_shaders=" + s_listedOutsideShaders +
                " asset_modules_vulkan=" + ModuleCountText(EditorSourceDisplay.VulkanShaderLibraryPath) +
                " asset_modules_d3d12=" + ModuleCountText(EditorSourceDisplay.D3D12ShaderLibraryPath) +
                " error=" + (s_error.Length == 0 ? "-" : Sanitize(s_error));
            if (SpikeEnabled)
            {
                // 渲染原型读数（editor-web-render-spike 2.2 / 2.3 / 3.1）：控制器/导航/页面就绪/帧计数/
                // 路径（path=cpu-readback 的读数来源）/WebView2 版本/失败码。**只在门控开着时追加**，
                // 既有编辑器用例的读数行逐字不变。
                line += " spikeController=" + (s_spikeWindow != null && s_spikeWindow.ControllerReady ? 1 : 0) +
                        " spikeNav=" + (s_spikeWindow != null && s_spikeWindow.NavigationDone ? 1 : 0) +
                        " spikeNavHttp=" + (s_spikeWindow == null ? 0 : s_spikeWindow.NavigationHttpStatus) +
                        // 运行读数里的 path= 字段（spec 要求 2）：本批固定 cpu-readback，零拷贝是 Non-goal。
                        " path=" + Sanitize(SpikeChannel.Path) +
                        " webview2Version=" + (s_spikeWindow == null || s_spikeWindow.WebView2Version.Length == 0
                            ? "-"
                            : Sanitize(s_spikeWindow.WebView2Version));
                var spikeBuilder = new StringBuilder();
                SpikeChannel.AppendReadings(spikeBuilder);
                line += spikeBuilder.ToString();
            }
            Host.LogFromEditor(line);
            if (s_readingsPath.Length != 0)
            {
                try
                {
                    EditorReadings.Append(s_readingsPath, line + "\n");
                }
                catch (Exception)
                {
                    // 读数落盘失败不影响服务本体（宿主日志里仍有同一行）。
                }
            }
        }

        /// <summary>每库模块数读数文本（未枚举 / 源显示 off 时为 0）。</summary>
        private static string ModuleCountText(string shaderLibraryPath)
        {
            return s_assetModuleCounts.TryGetValue(shaderLibraryPath, out int count)
                ? count.ToString(System.Globalization.CultureInfo.InvariantCulture)
                : "0";
        }

        internal static string Sanitize(string text)
        {
            if (string.IsNullOrEmpty(text))
            {
                return "-";
            }
            char[] buffer = text.ToCharArray();
            for (int index = 0; index < buffer.Length; ++index)
            {
                if (char.IsWhiteSpace(buffer[index]))
                {
                    buffer[index] = '_';
                }
            }
            return new string(buffer);
        }
    }
}
