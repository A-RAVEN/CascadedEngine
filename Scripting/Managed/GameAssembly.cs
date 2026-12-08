using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Runtime.Loader;
using System.Text;

namespace Scripting.Managed
{
    /// <summary>
    /// 游戏程序集的加载与钩子调用（unified-content-resource-model 1.2，design D1 / D7）。
    ///
    /// 时机（spec「引擎必须加载游戏程序集并调真实钩子且缺失显式失败」）：
    ///   * `Host.Boot` 通过 ABI / 布局自检之后 **Load**：按**绝对 exe 目录路径**（引擎程序集所在目录，
    ///     与 CSharpHost 找 `Scripting.Managed.dll` 同一口径）`Assembly.LoadFrom("GameScripts.dll")`。
    ///     `LoadFrom` 进默认 ALC，与 hostfxr 加载的引擎程序集同上下文，所以 `IGameScript` 的 cast 成立；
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

        private static readonly List<IGameScript> s_scripts = new List<IGameScript>();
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
            string path = Path.GetFullPath(Path.Combine(baseDirectory, FileName));
            s_assemblyPath = path;
            if (!File.Exists(path))
            {
                error = "缺少游戏程序集 " + FileName + "：找不到 " + path +
                        "（引擎 / 游戏拆分后游戏程序集是必需产物：构建会把 GameScripts.dll 拷到 exe 目录；" +
                        "MUST NOT 静默按「没有游戏层」继续）";
                return false;
            }

            Assembly assembly;
            // **同一性关键**（design Risks 的最高风险段，2026-11-27 实测踩中）：游戏程序集必须加载进
            // **引擎程序集所在的那个 AssemblyLoadContext**。实测 hostfxr 把引擎加载进的是组件自己的 ALC，
            // 不是 Default —— 用 `Assembly.LoadFrom` 会把游戏程序集放进 Default，它对 `Scripting.Managed`
            // 的引用于是被解析成**第二份**引擎程序集，GameEntry 实现的 IGameScript 与 Host 看到的 IGameScript
            // 成了两个不同程序集里的同名类型（`IsAssignableFrom` 返回假，而 `GetTypes()` 却成功，报错只剩
            // 「没有任何 IGameScript 实现」）。放进引擎的 ALC 后依赖解析命中同一份引擎程序集，cast 成立。
            // 路径语义不变：绝对路径、exe 目录（= 引擎程序集目录），非裸文件名。
            AssemblyLoadContext engineContext =
                AssemblyLoadContext.GetLoadContext(typeof(GameAssembly).Assembly) ?? AssemblyLoadContext.Default;
            try
            {
                assembly = engineContext.LoadFromAssemblyPath(path);
            }
            catch (Exception ex) when (ex is IOException || ex is BadImageFormatException ||
                                       ex is FileLoadException || ex is UnauthorizedAccessException)
            {
                error = "加载游戏程序集失败：" + path + "（ALC " + ContextName(engineContext) + "）：" +
                        ex.GetType().Name + ": " + ex.Message;
                return false;
            }

            Type[] types;
            try
            {
                types = assembly.GetTypes();
            }
            catch (ReflectionTypeLoadException ex)
            {
                string first = ex.LoaderExceptions != null && ex.LoaderExceptions.Length != 0 &&
                               ex.LoaderExceptions[0] != null
                    ? ex.LoaderExceptions[0].Message
                    : ex.Message;
                error = "读取游戏程序集类型失败：" + path + "：" + first;
                return false;
            }
            s_typeCount = types.Length;
            s_engineTypes = CountEngineNamespaceTypes(types);

            Type contract = typeof(IGameScript);
            var implementations = new List<Type>();
            foreach (Type type in types)
            {
                if (type == null || !type.IsClass || type.IsAbstract || !contract.IsAssignableFrom(type))
                {
                    continue;
                }
                if (type.GetConstructor(Type.EmptyTypes) == null)
                {
                    error = "游戏脚本类型缺少无参构造：" + type.FullName + "（" + FileName + "，" + path + "）";
                    return false;
                }
                implementations.Add(type);
            }
            if (implementations.Count == 0)
            {
                // 诊断（身份不一致时这条最重要）：把"实现了同名 IGameScript、但它来自另一份程序集"的类型点名出来，
                // 连同引擎自己那份 IGameScript 的来处一起报 —— 只报「没有实现」会让下次排查又从零开始。
                var mismatched = new List<string>();
                foreach (Type type in types)
                {
                    if (type == null)
                    {
                        continue;
                    }
                    foreach (Type contractInterface in type.GetInterfaces())
                    {
                        if (contractInterface.Name == contract.Name && contractInterface != contract)
                        {
                            mismatched.Add(type.FullName + " 实现的 IGameScript 来自 " +
                                           (contractInterface.Assembly.Location.Length == 0
                                               ? "(动态程序集)"
                                               : contractInterface.Assembly.Location));
                        }
                    }
                }
                error = FileName + " 里没有任何 IGameScript 实现（游戏层等于不存在）：" + path +
                        "；引擎的 IGameScript 来自 " +
                        (contract.Assembly.Location.Length == 0 ? "(动态程序集)" : contract.Assembly.Location) +
                        "（ALC " + ContextName(engineContext) + "）" +
                        (mismatched.Count == 0
                            ? "；游戏程序集里也没有同名接口的实现类型"
                            : "；诊断：" + string.Join("；", mismatched));
                return false;
            }
            implementations.Sort((left, right) => string.CompareOrdinal(left.FullName, right.FullName));
            var names = new List<string>(implementations.Count);
            try
            {
                foreach (Type implementation in implementations)
                {
                    s_scripts.Add((IGameScript)Activator.CreateInstance(implementation));
                    names.Add(implementation.FullName ?? implementation.Name);
                }
            }
            catch (Exception ex)
            {
                error = "实例化游戏脚本失败：" + path + "：" + ex.GetType().Name + ": " + ex.Message;
                return false;
            }

            s_loaded = true;
            s_engineHasUserScript = FindType(typeof(GameAssembly).Assembly, "Scripting.Managed.UserScript") != null;
            Host.LogFromGame("[游戏] 已加载游戏程序集：" + path + "（类型 " + s_typeCount + " 个，IGameScript 实现 " +
                             s_scripts.Count + " 个：" + string.Join("、", names) + "；ALC " +
                             ContextName(engineContext) + "，与引擎同上下文）");
            Host.LogFromGame("[游戏] 程序集分离断言：游戏程序集里引擎命名空间类型 " + s_engineTypes + " 个（期望 0）；" +
                             "引擎 dll 含 UserScript=" + YesNo(s_engineHasUserScript) + "（期望 是）；" +
                             "游戏类型只在 " + FileName + " 里");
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
                script.OnEngineReady();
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

        /// <summary>游戏程序集里命名空间属于引擎（`Scripting.Managed` 开头）的类型数 —— 拆分的直接读数。</summary>
        private static int CountEngineNamespaceTypes(Type[] types)
        {
            int count = 0;
            foreach (Type type in types)
            {
                if (type != null && type.Namespace != null &&
                    (type.Namespace == "Scripting.Managed" ||
                     type.Namespace.StartsWith("Scripting.Managed.", StringComparison.Ordinal)))
                {
                    ++count;
                }
            }
            return count;
        }

        private static Type FindType(Assembly assembly, string fullName)
        {
            try
            {
                return assembly.GetType(fullName, false);
            }
            catch (Exception)
            {
                return null;
            }
        }

        private static string YesNo(bool value)
        {
            return value ? "是" : "否";
        }

        /// <summary>ALC 的可读名字（Default / 组件 ALC / 无名上下文）。身份排查时靠它区分上下文。</summary>
        private static string ContextName(AssemblyLoadContext context)
        {
            if (context == null)
            {
                return "(无上下文)";
            }
            if (ReferenceEquals(context, AssemblyLoadContext.Default))
            {
                return "Default";
            }
            return string.IsNullOrEmpty(context.Name) ? "(无名 ALC)" : context.Name;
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
            text.Append("game_script_impls=").Append(s_scripts.Count.ToString(CultureInfo.InvariantCulture)).Append('\n');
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
