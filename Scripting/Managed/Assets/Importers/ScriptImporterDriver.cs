using System;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets.Importers
{
    /// <summary>
    /// 脚本导入器的测试驱动接线（unified-content-resource-model 2.2，照 `SourceImporterDriver` 先例）：
    /// C# 侧**没有** `AddImporter` 绑定，所以注册必须由 C++ 测试侧完成 ——
    ///
    ///   ① 门控 `CASCADED_GAME_SCRIPT_IMPORTER=1` 时绑三张反向函数表（ResourceImporter /
    ///      ResourceImporterProductions / IResource）；
    ///   ② 用 `ResourceImporterBindings.Create` 造脚本导入器的**强句柄**，把句柄 / 类型 / 标签 /
    ///      反向基类名 / 保活计数 / 内容根 / 程序集绝对路径写进读数文件（env `CASCADED_GAME_SCRIPT_READINGS`）；
    ///   ③ C++ 测试读句柄 → `ResolveImpl` → `pImportingSystem->AddImporter` →
    ///      `ScanSourceDirectory`（管线内部 `Produce()` + `RegisterResource` + `SerializeAll`）；
    ///   ④ 扫描之后测试把阶段设成 `report`，这里把 `Produce` 次数与最近一轮的产出路径写进读数。
    ///
    /// 默认关（`Host.Tick` 只在门控为 1 时调进来）：不绑表、不建导入器、不写读数、零行为。
    /// </summary>
    internal static unsafe class ScriptImporterDriver
    {
        private static bool s_tablesBound;
        private static string s_lastPhase = "\u0000";
        private static ScriptImporter s_importer;
        private static ulong s_handle;

        /// <summary>每个 Tick 调一次（`Host.Tick` 里；门控由 `Host` 判）。</summary>
        internal static void Tick(EngineApiMirror* api)
        {
            if (api == null)
            {
                return;
            }
            string phase = Environment.GetEnvironmentVariable(ScriptImporterEnvironment.PhaseVariable) ?? string.Empty;
            if (phase == s_lastPhase)
            {
                return;
            }
            s_lastPhase = phase;
            try
            {
                BindReverseTables(api);
                switch (phase)
                {
                    case "create-importer":
                        CreateImporter();
                        break;
                    case "report":
                        Report();
                        break;
                    default:
                        break;
                }
                ScriptImporterEnvironment.Write("phase", phase);
            }
            catch (Exception error)
            {
                ScriptImporterEnvironment.Write("driver_error", error.GetType().Name + ": " + error.Message);
                throw;
            }
        }

        private static void CreateImporter()
        {
            s_importer = new ScriptImporter();
            s_handle = ResourceImporterBindings.Create(s_importer);
            ScriptImporterEnvironment.Write("script_importer_handle", s_handle);
            ScriptImporterEnvironment.Write("script_importer_type", s_importer.GetType().Name);
            ScriptImporterEnvironment.Write("script_importer_tags", s_importer.GetTags());
            ScriptImporterEnvironment.Write("script_importer_base_type", ReverseBaseName(s_importer));
            ScriptImporterEnvironment.Write("script_importer_keepalive",
                ResourceImporterBindings.KeepAliveCount(s_handle));
            ScriptImporterEnvironment.Write("script_source_directory", s_importer.GetSourceDirectory());
            ScriptImporterEnvironment.Write("script_assembly_path", ScriptImporterEnvironment.AssemblyFullPath());
        }

        private static void Report()
        {
            ScriptImporterEnvironment.Write("script_produce_count", s_importer == null ? 0 : s_importer.ProduceCount);
            ScriptImporterEnvironment.Write("script_rounds",
                s_importer == null || s_importer.LastRound == null ? 0 : 1);
            if (s_importer == null || s_importer.LastRound == null)
            {
                ScriptImporterEnvironment.Write("script_last_round_count", -1);
                return;
            }
            SourceProductions productions = s_importer.LastRound;
            ScriptImporterEnvironment.Write("script_last_round_count", productions.Count);
            for (int index = 0; index < productions.Count; ++index)
            {
                ScriptImporterEnvironment.Write("script_last_round_path_" + index, productions.Paths[index]);
                ulong handle = IResourceBindings.GetBorrowHandle(productions.Resources[index]);
                ScriptImporterEnvironment.Write("script_last_round_handle_" + index, handle);
                ScriptImporterEnvironment.Write("script_last_round_keepalive_" + index,
                    IResourceBindings.KeepAliveCount(handle));
            }
        }

        /// <summary>沿基类链找生成的反向基类名（具体导入器多一层 `ScriptImporter`）。</summary>
        private static string ReverseBaseName(object target)
        {
            Type type = target.GetType();
            while (type != null)
            {
                if (type.Name == "ResourceImporterBase")
                {
                    return type.Name;
                }
                type = type.BaseType;
            }
            return "(基类链里没有 ResourceImporterBase)";
        }

        // ---- 反向函数表 ----

        private delegate void BindTableDelegate(byte* table);

        private static void BindReverseTables(EngineApiMirror* api)
        {
            if (s_tablesBound)
            {
                return;
            }
            BindOne(api, EngineApiBindings.ResourceManagement__ResourceImporterInterfaceId, "ResourceImporter",
                table => ResourceImporterBindings.Bind(table));
            BindOne(api, EngineApiBindings.ResourceManagement__ResourceImporterProductionsInterfaceId,
                "ResourceImporterProductions",
                table => ResourceImporterProductionsBindings.Bind(table));
            BindOne(api, EngineApiBindings.ResourceManagement__ResourceInterfaceId, "IResource",
                table => IResourceBindings.Bind(table));
            s_tablesBound = true;
            ScriptImporterEnvironment.Write("tables_bound", 1);
        }

        private static void BindOne(EngineApiMirror* api, uint id, string name, BindTableDelegate bind)
        {
            uint size = api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, 0, null, null);
            if (size == 0)
            {
                Fail($"取 {name} 反向函数表失败：编号 {id} 没有登记（角色 / kBindingPolicies 缺行？）");
            }
            byte* table = stackalloc byte[(int)size];
            uint written = api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, size, table, null);
            if (written != size)
            {
                Fail($"取 {name} 反向函数表失败：写入 {written} 字节、期望 {size} 字节");
            }
            bind(table);
        }

        private static void Fail(string text)
        {
            ScriptImporterEnvironment.Write("driver_error", text);
            throw new InvalidOperationException("[脚本导入器驱动] " + text);
        }
    }
}
