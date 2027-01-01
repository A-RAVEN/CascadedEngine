using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;

namespace Scripting.Managed
{
    /// <summary>
    /// 游戏程序集的加载与钩子调用（unified-content-resource-model 1.2，design D1 / D7）。
    ///
    /// 时机（spec「引擎必须加载游戏程序集并调真实钩子且缺失显式失败」）：
    ///   * `Host.Boot` 通过 ABI / 布局自检之后 **Load**：按**绝对 exe 目录路径**（引擎程序集所在目录，
    ///     与 CSharpHost 找 Scripting.Managed.dll 同一口径）加载启动版本。
    ///     编辑器为各版游戏代码创建可卸载上下文并共享引擎契约。
    ///     相对路径 / 裸文件名会依赖当前工作目录，换目录启动就静默找不到 —— 所以路径必须绝对。
    ///   * 引擎就绪（窗口 / 窗口系统两表绑定完成）之后调 `OnEngineReady` / `OnStart` 各一次。
    ///   * 此后每帧调 `OnUpdate(GameUpdateContext)`。
    ///
    /// 缺 `GameScripts.dll` / 里面没有任何 `IGameScript` 实现时 **显式失败**（`Host.Boot` 返回错误码 6，
    /// 引擎侧据此以退出码 3 失败并打日志点名文件），MUST NOT 静默按「引擎照跑、没有游戏层」继续。
    ///
    /// 读数（`CASCADED_GAME_HOOKS_READINGS` 指向的文件，测试用；不设时零行为）：
    /// 程序集路径 / 类型数 / 实现数 / 游戏程序集里混进的引擎命名空间类型数 / 引擎 dll 里是否有
    /// UserScript / 三个钩子的调用计数 / 游戏侧写下的日志原文。C++ 用例读同一份文件断言，
    /// 不依赖 headless 的 stdout 重定向。
    /// </summary>
    internal static class GameAssembly
    {
        /// <summary>游戏程序集文件名（与 `build.py` 拷进 bin 的名字、游戏工程 AssemblyName 逐字一致）。</summary>
        internal const string FileName = "GameScripts.dll";

        /// <summary>`Host.Boot` 的「游戏程序集不可用」错误码（0–5 已被 ABI / 布局自检占用）。</summary>
        internal const int ErrorCode = 6;

        /// <summary>读数文件路径的开关（测试设；生产不设 = 不写文件、零行为）。</summary>
        internal const string ReadingsVariable = "CASCADED_GAME_HOOKS_READINGS";

        private static volatile GameScriptVersion current;
        internal static readonly object RenderGate = new();
        internal static RenderPipelines Rendering => current?.Pipelines;
        internal static Scene.SceneComponentRegistry Components => (initializing ?? current)?.Components;
        internal static Scene.EntityBehaviorRegistry Behaviors => (initializing ?? current)?.Behaviors;
        internal static GameModules Modules => s_readyCalls == 0 ? null : current?.Modules;
        internal static Scene.MeshRenderer CreateEditorMesh(string key)
        {
            lock (RenderGate)
            {
                var authoring = current?.MeshAuthoring ?? throw new InvalidOperationException("工程未登记网格编辑支持");
                return authoring.CreateMesh(key) ?? throw new InvalidOperationException("工程未创建网格组件");
            }
        }
        private static List<IGameScript> s_scripts => current.Scripts;
        [ThreadStatic] private static GameScriptVersion initializing;
        [ThreadStatic] private static bool retiringVersion;
        internal static ScriptWorkGroup InitializingWork => initializing?.Work;
        internal static bool PreparingReplacement => initializing != null && current != null && initializing != current;
        internal static ScriptWorkGroup WorkGroup => (initializing ?? current)?.Work;
        internal static ProfilerMarkerCache ProfilerMarkers => (initializing ?? current)?.ProfilerMarkers;
        internal static bool ProfilerAdmissionClosed => retiringVersion || initializing?.ProfilerMarkers.IsRetired == true;

        internal static VersionInitialization EnterVersionInitialization(GameScriptVersion version) => new(version);

        internal readonly ref struct VersionInitialization
        {
            private readonly GameScriptVersion previous;

            internal VersionInitialization(GameScriptVersion version)
            {
                previous = initializing;
                initializing = version;
            }

            public void Dispose() => initializing = previous;
        }
        internal static Dictionary<string, Assets.GeneratedAssetCodec> OwnedCodecs(System.Reflection.Assembly assembly)
        {
            var owner = initializing ?? current;
            return owner?.Context.IsCollectible == true &&
                System.Runtime.Loader.AssemblyLoadContext.GetLoadContext(assembly) == owner.Context ? owner.Codecs : null;
        }
        // 游戏侧写过的日志行（读数文件里要保留：`RefreshReadings` 整份重写文件，不攒起来就会丢掉）。
        private static readonly List<string> s_gameLogs = new List<string>();
        private static bool s_loaded;
        private static string s_assemblyPath = string.Empty;
        private static int s_typeCount;
        private static int s_engineTypes;
        private static bool s_engineHasUserScript;
        private static int s_readyCalls;
        private static int s_startCalls;
        private static int s_updateCalls;

        /// <summary>游戏程序集是否已成功加载（Boot 失败时保持 false）。</summary>
        internal static bool Loaded => s_loaded;
        internal static string LoadedAssemblyPath => s_assemblyPath;

        /// <summary>游戏侧日志的读数副本（`LogFromGame` 每写一条就追加一条 `game_log=` 读数行）。</summary>
        internal static void NoteGameLog(string text)
        {
            if (Environment.GetEnvironmentVariable(ReadingsVariable) == null)
            {
                return;
            }
            s_gameLogs.Add(text ?? string.Empty);
            RefreshReadings();
        }

        /// <summary>
        /// Boot 自检通过之后调一次：绝对 exe 目录路径加载游戏程序集 + 反射找 `IGameScript` 实例。
        /// 失败时给点名文件的错误文本（调用方把它写进 `s_lastError` 并回 <see cref="ErrorCode"/>）。
        /// </summary>
        internal static bool Load(out string error)
        {
            error = string.Empty;
            if (s_loaded)
            {
                return true;
            }
            // 绝对路径的基准是**引擎程序集所在目录**：hostfxr 把 Scripting.Managed.dll 从 exe 目录加载，
            // 游戏程序集由 build.py 拷到同一个目录（AppContext.BaseDirectory 在 hostfxr 宿主下实测为空串，
            // 不能当基准 —— 见 EditorService 的启动日志）。
            string baseDirectory = Path.GetDirectoryName(typeof(GameAssembly).Assembly.Location) ?? string.Empty;
            string configured = Environment.GetEnvironmentVariable("CASCADED_GAME_ASSEMBLY");
            string path = Path.GetFullPath(string.IsNullOrWhiteSpace(configured) ? Path.Combine(baseDirectory, FileName) : configured);
            s_assemblyPath = path;
            if (!File.Exists(path))
            {
                error = "缺少游戏程序集 " + FileName + "：找不到 " + path +
                        "（引擎 / 游戏拆分后游戏程序集是必需产物：构建会把 GameScripts.dll 拷到 exe 目录；" +
                        "MUST NOT 静默按「没有游戏层」继续）";
                return false;
            }

            try
            {
                if (EditorHostBridge.Current == null && EditorHostBridge.RequiresEditorAssemblyFromEnvironment())
                    EditorHostBridge.EnsureLoaded(required: false, out _);
                initializing = new GameScriptVersion(path, EditorHostBridge.IsEditorEnabled);
                using var registration = Assets.GeneratedAssetCodec.Stage(initializing.Context.IsCollectible ? initializing.Codecs : null);
                using var capabilityStage = Assets.AssetTypeCapabilities.Stage(initializing.Instance);
                using var commandStage = EngineCommands.StageVersion(initializing.Instance);
                initializing.Instantiate(initializing.Discover(path));
                foreach (var script in initializing.Scripts)
                    EngineCommands.DiscoverAttributedCommands(script, initializing.Instance);
                Assets.AssetTypeCapabilities.ActivateStage(initializing.Instance, 0);
                EngineCommands.ActivateVersion(initializing.Instance, 0);
                current = initializing;
                if (current.Context.IsCollectible) Assets.GeneratedAssetCodec.Activate(current.Codecs);
            }
            catch (Exception ex)
            {
                if (initializing != null)
                {
                    EditorHostBridge.Current?.ClearUndoForOwner(initializing.Instance);
                    Assets.AssetHotReloadHub.ClearForOwner(initializing.Instance);
                    Assets.AssetTypeCapabilities.ClearForOwner(initializing.Instance);
                    EngineCommands.ClearVersion(initializing.Instance);
                }
                Retire(initializing);
                error = $"加载游戏程序集失败 {path}：{ex.GetBaseException().Message}";
                return false;
            }
            finally { initializing = null; }
            s_loaded = true;
            s_typeCount = current.TypeCount;
            s_engineTypes = current.EngineTypes;
            s_engineHasUserScript = typeof(GameAssembly).Assembly.GetType("Scripting.Managed.UserScript") != null;
            Host.LogFromGame($"[游戏] 已加载游戏程序集：{path}（IGameScript 实现 {s_scripts.Count} 个）");
            RefreshReadings();
            return true;
        }

        /// <summary>引擎就绪之后调一次：所有游戏实例的 `OnEngineReady`。</summary>
        internal static void NotifyEngineReady()
        {
            if (!s_loaded)
            {
                return;
            }
            ++s_readyCalls; // 先计数再调用：游戏代码抛异常时读数也能证明"调过"
            foreach (IGameScript script in s_scripts)
            {
                current.StartScript(script);
            }
            Host.LogFromGame("[游戏] OnEngineReady 调用 #" + s_readyCalls + "（实例 " + s_scripts.Count + " 个）");
            RefreshReadings();
        }

        /// <summary>引擎就绪之后调一次：所有游戏实例的 `OnStart`。</summary>
        internal static void NotifyStart()
        {
            if (!s_loaded)
            {
                return;
            }
            ++s_startCalls;
            foreach (IGameScript script in s_scripts)
            {
                script.OnStart();
            }
            Host.LogFromGame("[游戏] OnStart 调用 #" + s_startCalls + "（实例 " + s_scripts.Count + " 个）");
            RefreshReadings();
        }

        /// <summary>每帧调一次：所有游戏实例的 `OnUpdate(update)`（只在 `OnEngineReady` 之后）。</summary>
        internal static void Update(GameUpdateContext update)
        {
            if (!s_loaded || s_readyCalls == 0)
            {
                return;
            }
            ++s_updateCalls;
            DispatchUpdate(s_scripts, update);
            if (s_updateCalls == 1)
            {
                Host.LogFromGame("[游戏] OnUpdate 第 1 次（dt=" +
                                 update.DeltaSeconds.ToString("F3", CultureInfo.InvariantCulture) + " 秒）");
            }
            // 只在前几帧落读数：每帧重写文件是没必要的 I/O；计数到 3 就足够证明"每帧都调"。
            if (s_updateCalls <= 3)
            {
                RefreshReadings();
            }
        }

        internal static void DispatchUpdate(IReadOnlyList<IGameScript> scripts, GameUpdateContext update)
        {
            foreach (var script in scripts) script.OnUpdate(update);
        }

        internal static long Instance => current?.Instance ?? 0;
        // OnStart runs before publication. Scopes must never capture the outgoing version there.
        internal static long AssetAccessInstance => retiringVersion ? 0 : (initializing ?? current)?.Instance ?? 0;
        internal static Guid ModuleId => current?.ModuleId ?? Guid.Empty;

        internal static void Reload(string path) => Reload(path, commit => commit());

        internal static void Reload(string path, Action<Action> publish,
            Action<Scene.SceneComponentRegistry, Scene.SceneComponentRegistry> validate = null,
            Func<(Scene.Scene Snapshot, int Generation)> document = null)
        {
            bool coldLoadAllowed = current == null && EditorHostBridge.IsEditorEnabled && path != null;
            if (!coldLoadAllowed && current?.Context.IsCollectible != true)
                throw new InvalidOperationException("当前宿主启动时未启用编辑器脚本加载");
            lock (RenderGate)
            {
                if (path != null) ReloadCore(path, publish, validate, document);
                else Scene.SceneRuntime.CommitScriptReload(null, () =>
                {
                    if (Scene.SceneRuntime.Active != null || current?.Work.Idle == false)
                        throw new InvalidOperationException("切换项目库时仍有运行中的脚本或场景");
                    publish(() => { });
                });
            }
        }

        private static void ReloadCore(string path, Action<Action> publish,
            Action<Scene.SceneComponentRegistry, Scene.SceneComponentRegistry> validate,
            Func<(Scene.Scene Snapshot, int Generation)> document)
        {
            var previous = current;
            GameScriptVersion candidate = null;
            string phase = "准备游戏程序集";
            try
            {
                using var transaction = Assets.GameResourceReload.Begin();
                candidate = new GameScriptVersion(path, true);
                initializing = candidate;
                using var registration = Assets.GeneratedAssetCodec.Stage(candidate.Codecs);
                using var creatorStage = Assets.AssetTypeCapabilities.Stage(candidate.Instance);
                using var commandStage = EngineCommands.StageVersion(candidate.Instance);
                var implementations = candidate.Discover(path);
                if (previous != null)
                {
                    phase = "迁移游戏资源";
                    transaction.Prepare(previous.Codecs, candidate.Codecs);
                }
                phase = "创建脚本实例";
                candidate.Instantiate(implementations);
                foreach (var script in candidate.Scripts)
                    EngineCommands.DiscoverAttributedCommands(script, candidate.Instance);
                if (previous != null)
                {
                    phase = "校验场景组件";
                    validate?.Invoke(previous.Components, candidate.Components);
                }
                bool runReady = s_readyCalls != 0 || previous == null;
                bool runStart = s_startCalls != 0 || previous == null;
                if (runReady)
                    foreach (var script in candidate.Scripts)
                    {
                        phase = script.GetType().FullName + ".OnEngineReady";
                        candidate.StartScript(script);
                    }
                if (runStart)
                    foreach (var script in candidate.Scripts)
                    {
                        phase = script.GetType().FullName + ".OnStart";
                        script.OnStart();
                    }
                if (document != null)
                    foreach (var script in candidate.Scripts)
                        if (script is IProjectScenePreview preview)
                        {
                            phase = script.GetType().FullName + ".PreparePreview";
                            var (snapshot, generation) = document();
                            if (snapshot != null) preview.PreparePreview(snapshot, generation);
                        }
                if (previous != null)
                {
                    phase = "恢复工程视口状态";
                    candidate.Pipelines.PrepareViews(previous.Pipelines);
                }
                phase = "提交脚本与资源";
                Scene.SceneRuntime.CommitScriptReload(candidate.Work, () =>
                {
                    if (previous != null && !previous.Work.Idle)
                        throw new InvalidOperationException("旧版尚有未结束的脚本任务");
                    publish(() =>
                    {
                        transaction.Commit();
                        Assets.GeneratedAssetCodec.Activate(candidate.Codecs);
                        Assets.AssetTypeCapabilities.ActivateStage(candidate.Instance, previous?.Instance ?? 0);
                        EngineCommands.ActivateVersion(candidate.Instance, previous?.Instance ?? 0);
                        current = candidate;
                        s_loaded = true;
                        if (runReady && s_readyCalls == 0) s_readyCalls = 1;
                        if (runStart && s_startCalls == 0) s_startCalls = 1;
                    });
                });
            }
            catch (Exception ex)
            {
                var scene = Scene.SceneRuntime.Active;
                if (scene != null && candidate != null && scene.Activation?.WorkGroup == candidate.Work)
                    Scene.SceneRuntime.Unregister(scene);
                if (candidate != null)
                {
                    EditorHostBridge.Current?.ClearUndoForOwner(candidate.Instance);
                    Assets.AssetHotReloadHub.ClearForOwner(candidate.Instance);
                    Assets.AssetTypeCapabilities.ClearForOwner(candidate.Instance);
                    EngineCommands.ClearVersion(candidate.Instance);
                }
                Retire(candidate);
                string detail = ex.Message;
                var cause = ex.GetBaseException();
                if (!detail.Contains(cause.Message, StringComparison.Ordinal)) detail += " " + cause.Message;
                throw new InvalidOperationException($"{phase}失败：{detail}", ex);
            }
            finally { initializing = null; }
            if (previous != null)
            {
                // ASSET-06 D4：卸载旧版游戏 ALC 前先取消并等待后台重导任务退出，避免持有旧导入器引用。
                EditorHostBridge.Current?.CancelReimportAndWait();
                EditorHostBridge.Current?.ClearUndoForOwner(previous.Instance);
                Assets.AssetHotReloadHub.ClearForOwner(previous.Instance);
                Retire(previous);
                Assets.AssetTypeCapabilities.ClearForOwner(previous.Instance);
                EngineCommands.ClearVersion(previous.Instance);
            }
            s_assemblyPath = path;
            s_typeCount = current.TypeCount;
            s_engineTypes = current.EngineTypes;
            s_engineHasUserScript = typeof(GameAssembly).Assembly.GetType("Scripting.Managed.UserScript") != null;
            RefreshReadings();
        }

        internal static void Shutdown()
        {
            lock (RenderGate) ShutdownCore();
        }

        private static void ShutdownCore()
        {
            if (current == null) return;
            Scene.EntityBehaviorHost.DetachAll();
            EditorHostBridge.Current?.ClearUndoForOwner(current.Instance);
            Assets.AssetHotReloadHub.ClearAll();
            if (current.Context.IsCollectible) Assets.GeneratedAssetCodec.Activate(null);
            Assets.AssetTypeCapabilities.ClearCustom();
            EngineCommands.ClearVersion(current.Instance);
            Retire(current);
            current = null;
            s_loaded = false;
            s_readyCalls = s_startCalls = s_updateCalls = 0;
        }

        // A failed candidate can have already posted work. Waiting from
        // ReloadCore would block the owner thread while it holds RenderGate.
        private static readonly List<GameScriptVersion> pendingRetirement = new();

        internal static void CollectRetired()
        {
            while (true)
            {
                GameScriptVersion version;
                lock (pendingRetirement)
                {
                    int index = pendingRetirement.FindIndex(v => v.Work.Idle);
                    if (index < 0) return;
                    version = pendingRetirement[index];
                    pendingRetirement.RemoveAt(index);
                }
                Retire(version);
            }
        }

        private static void Retire(GameScriptVersion version)
        {
            if (version == null) return;
            if (!version.Work.Idle)
            {
                lock (pendingRetirement) pendingRetirement.Add(version);
                return;
            }
            bool alreadyRetiring = retiringVersion;
            retiringVersion = true;
            try { version.Retire(); }
            finally { retiringVersion = alreadyRetiring; }
        }

        // ---- 读数文件（测试用；不设环境变量时什么都不写）----

        private static void RefreshReadings()
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
            if (string.IsNullOrEmpty(path))
            {
                return;
            }
            var text = new StringBuilder();
            text.Append("game_assembly_path=").Append(s_assemblyPath).Append('\n');
            text.Append("game_type_count=").Append(s_typeCount.ToString(CultureInfo.InvariantCulture)).Append('\n');
            text.Append("game_script_impls=").Append((current?.Scripts.Count ?? 0).ToString(CultureInfo.InvariantCulture)).Append('\n');
            text.Append("game_engine_types=").Append(s_engineTypes.ToString(CultureInfo.InvariantCulture)).Append('\n');
            text.Append("engine_has_userscript=").Append(s_engineHasUserScript ? 1 : 0).Append('\n');
            text.Append("ready_calls=").Append(s_readyCalls.ToString(CultureInfo.InvariantCulture)).Append('\n');
            text.Append("start_calls=").Append(s_startCalls.ToString(CultureInfo.InvariantCulture)).Append('\n');
            text.Append("update_calls=").Append(s_updateCalls.ToString(CultureInfo.InvariantCulture)).Append('\n');
            foreach (string line in s_gameLogs)
            {
                text.Append("game_log=").Append(line).Append('\n');
            }
            try
            {
                File.WriteAllText(path, text.ToString(), new UTF8Encoding(false));
            }
            catch (Exception)
            {
                // 读数文件写不进去不影响引擎行为（测试读不到会自己报"没有读数"）。
            }
        }
    }
}
