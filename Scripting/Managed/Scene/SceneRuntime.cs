using System;

namespace Scripting.Managed.Scene
{
    /// <summary>管理活动场景及其任务作用域，推进场景更新。</summary>
    public static class SceneRuntime
    {
        private static volatile Scene s_Active;
        private static string cameraId;

        /// <summary>记录运行实例选中的相机，供需要相机的工程管线查询。</summary>
        public static void SelectCamera(Scene scene, string entityId)
        {
            lock (ActivationGate)
            {
                if (scene == null || scene != s_Active) throw new SceneRenderException("Camera selection requires the active scene instance");
                var entity = scene.Entities.Find(e => e?.Id == entityId);
                if (entity?.Camera == null || entity.Camera.InvalidField != null || entity.Transform == null)
                    throw new SceneRenderException($"Invalid Camera on entity '{entityId}'");
                cameraId = entityId;
            }
        }

        public static string SelectedCameraId { get { lock (ActivationGate) return cameraId; } }
        private static readonly object ActivationGate = new();
        private static bool stopping;
        internal static int Generation { get; private set; }

        internal static Scene Snapshot()
        {
            lock (ActivationGate)
                return s_Active?.Snapshot();
        }

        /// <summary>当前活动场景（没有注册时是 null）。</summary>
        public static Scene Active
        {
            get { return s_Active; }
        }

        // ---- Debug 自检开关（只在 Debug 生效；生产脚本不依赖）----
        // `TestCSharpScene` 的红态靠它构造，不必临时改源码：
        //   · `skip-onupdate` —— Tick 故意不调 `OnUpdate`：读数行 onUpdate/lastDtMicros 不涨，
        //                       用例必须以 `E_SCENE_DT` 判红（证明「每帧调钩子 + dt 真传下来」不是恒真）；
        //   · `bad-color`     —— 建顶点时把颜色换成蓝色：中心像素不再是纯红，
        //                       用例必须以 `E_SCENE_PIXEL` 判红（证明像素判据真读的是场景数据）。
        private static readonly string s_SelfTestMode = ReadSelfTestMode();

        internal static string SelfTestMode
        {
            get { return s_SelfTestMode; }
        }

        private static string ReadSelfTestMode()
        {
#if DEBUG
            return Environment.GetEnvironmentVariable("CASCADED_CSHARP_SCENE_SELFTEST") ?? string.Empty;
#else
            return string.Empty;
#endif
        }

        // ---- 激活 / 注销 ----

        /// <summary>
        /// 注册活动场景：调一次 `UserScript.OnStart(scene)`。重复注册同一个场景对象是空操作
        /// （不重复调 OnStart）。注册另一个场景会替换活动场景并重新计一次 OnStart。
        /// </summary>
        public static void Register(Scene scene)
        {
            lock (ActivationGate) RegisterCore(scene);
        }

        internal static void RegisterIfIdle(Scene scene)
        {
            lock (ActivationGate)
            {
                if (s_Active != null) throw new InvalidOperationException("已有活动游戏场景，无法开始试玩");
                RegisterCore(scene);
            }
        }

        internal static void CommitScriptReload(ScriptWorkGroup group, Action commit)
        {
            lock (ActivationGate)
            {
                EnsureReloadOwner(group);
                commit();
            }
        }

        private static void EnsureReloadOwner(ScriptWorkGroup group)
        {
            if (group != null && s_Active != null && s_Active.Activation?.WorkGroup != group)
                throw new InvalidOperationException("脚本切换期间已有其他活动场景");
        }

        private static void RegisterCore(Scene scene)
        {
            if (scene == null)
            {
                throw new ArgumentNullException(nameof(scene),
                    "注册场景：场景对象不能为空");
            }
            EnsureReloadOwner(GameAssembly.InitializingWork);
            if (ReferenceEquals(scene, s_Active))
            {
                return;
            }
            if (stopping) throw new ObjectDisposedException("Scene runtime");
            DetachTasks();
            cameraId = null;
            scene.Activation = new ScriptTaskScope(ActivationGate);
            s_Active = scene;
            ++Generation;
            UserScript.OnStart(scene);
        }

        /// <summary>注销活动场景：此后 Tick 立即返回（零行为），不再调 OnStart / OnUpdate。</summary>
        public static void Unregister() => Unregister(null);

        internal static void Unregister(Scene owner)
        {
            lock (ActivationGate)
            {
                if (s_Active == null || (owner != null && owner != s_Active)) return;
                EnsureReloadOwner(GameAssembly.InitializingWork);
                DetachTasks();
                s_Active = null;
            }
        }

        internal static void StopTasks()
        {
            lock (ActivationGate)
            {
                stopping = true;
                DetachTasks();
                s_Active = null;
            }
        }

        internal static void StartTasks()
        {
            lock (ActivationGate) stopping = false;
        }

        private static void DetachTasks()
        {
            if (s_Active == null) return;
            EntityBehaviorHost.Detach(s_Active);
            s_Active.Activation.Close();
            s_Active.Activation = null;
        }

        internal static void Tick(GameUpdateContext update)
        {
            lock (ActivationGate)
            {
                if (s_Active?.Activation is not {} scope || scope.Token.IsCancellationRequested) return;
                if (SelfTestMode != "skip-onupdate")
                {
                    UserScript.OnUpdate(s_Active, update);
                    EntityBehaviorHost.Tick(s_Active, update);
                }
            }
        }
    }
}
