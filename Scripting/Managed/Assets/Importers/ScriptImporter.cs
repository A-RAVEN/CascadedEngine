using System;
using System.IO;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets.Importers
{
    /// <summary>
    /// 脚本导入器（unified-content-resource-model 2.2，design D4）：把游戏程序集 `GameScripts.dll`
    /// 作为**一种资源**交给既有导入管线。
    ///
    /// 与 shader → shLib 同构：`Produce()` 产出一条 `(NextPath="GameScripts.dll", NextResource=脚本资源)`，
    /// 管线在 `ResourceImportingSystem::ScanSourceDirectory` 里用 `RegisterResource` 注册它，随后
    /// `SerializeAll()` 落盘 —— `HasResource("GameScripts.dll")` 因此为真。导入器自己**不调注册表**、
    /// 不碰注册表写入口（与 `SourceImporterBase` / `PngTextureImporter` 同一硬边界：注册、替换、落盘
    /// 全部由管线做）。
    ///
    /// 程序集字节的来源是**引擎程序集所在目录**（exe 目录里 build.py 拷过来的那一份），与
    /// `GameAssembly.Load` 用同一个绝对路径口径；文件不存在 / 不是 PE / 空文件都抛
    /// `AssetFormatException` 点名文件与路径（管线边界会把它变成 1012，不静默产空资源）。
    /// </summary>
    internal sealed class ScriptImporter : ResourceImporterBase
    {
        /// <summary>本导入器的标签（测试读数里按它核对"真的是这个导入器"）。</summary>
        internal const string TagsValue = "CSharp;Game;Script";

        /// <summary>`Produce()` 被调用的次数（重扫一轮 +1；测试据此判"管线真的拉过"。）</summary>
        internal int ProduceCount;

        /// <summary>最近一轮的产出（重扫换新的一份；测试读句柄 / 路径用）。</summary>
        internal SourceProductions LastRound { get; private set; }

        /// <summary>产出读数键前缀（驱动写读数文件用）。</summary>
        internal const string ReadingsPrefix = "script";

        public override string GetTags()
        {
            return TagsValue;
        }

        /// <summary>
        /// 导入器声明的源根：内容根（`CAResources`，可用 `CASCADED_GAME_CONTENT_DIR` 覆盖）。脚本导入器
        /// 不需要逐文件扫源，但导出器契约要求一个非空的"源目录"读数，所以这里照样点名真实内容根。
        /// </summary>
        public override string GetSourceDirectory()
        {
            return ScriptImporterEnvironment.ContentDirectory();
        }

        /// <summary>目标目录空 = 跟随管线传入的资源根（落盘路径只由资源根 + NextPath 决定）。</summary>
        public override string GetDestDirectory()
        {
            return string.Empty;
        }

        public override ResourceImporterProductionsBase Produce()
        {
            ++ProduceCount;
            string assemblyPath = ScriptImporterEnvironment.AssemblyFullPath();
            byte[] bytes;
            try
            {
                bytes = File.ReadAllBytes(assemblyPath);
            }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException ||
                                          error is NotSupportedException || error is ArgumentException)
            {
                throw new AssetFormatException(ScriptAssemblyResource.AssemblyFileName,
                    "读游戏程序集失败（脚本资源需要它的字节）：\"" + assemblyPath + "\"：" + error.Message, error);
            }
            if (bytes.Length == 0)
            {
                throw new AssetFormatException(ScriptAssemblyResource.AssemblyFileName,
                    "游戏程序集是空文件（0 字节）：\"" + assemblyPath + "\"");
            }
            if (bytes.Length < 2 || bytes[0] != (byte)'M' || bytes[1] != (byte)'Z')
            {
                throw new AssetFormatException(ScriptAssemblyResource.AssemblyFileName,
                    "游戏程序集不是 PE 镜像（前两字节不是 MZ）：\"" + assemblyPath + "\"");
            }

            var resource = new ScriptAssemblyResource { Bytes = bytes };
            var productions = new SourceProductions();
            // 路径就是程序集文件名：注册表按路径标识资源，浏览器按 kind 把它当产物隐藏。
            productions.Add(ScriptAssemblyResource.AssemblyFileName, resource);
            LastRound = productions;
            ScriptImporterEnvironment.Write("script_assembly_path", assemblyPath);
            ScriptImporterEnvironment.Write("script_assembly_bytes", bytes.Length);
            ScriptImporterEnvironment.Write("script_produce_count", ProduceCount);
            ScriptImporterEnvironment.Write("script_round" + ProduceCount + "_count", 1);
            ScriptImporterEnvironment.Write("script_round" + ProduceCount + "_path_0",
                ScriptAssemblyResource.AssemblyFileName);
            return productions;
        }
    }

    /// <summary>
    /// 脚本导入器的环境约定（2.2）：内容根可覆盖、读数文件与阶段机供 C++ 用例驱动（C# 侧没有
    /// `AddImporter` 绑定，注册必须由 C++ 测试侧经生成的反向接口完成，照 `SourceImporterDriver` 先例）。
    /// </summary>
    internal static class ScriptImporterEnvironment
    {
        internal const string ContentDirectoryVariable = "CASCADED_GAME_CONTENT_DIR";
        internal const string ReadingsVariable = "CASCADED_GAME_SCRIPT_READINGS";
        internal const string PhaseVariable = "CASCADED_GAME_SCRIPT_IMPORTER_PHASE";
        internal const string GateVariable = "CASCADED_GAME_SCRIPT_IMPORTER";

        /// <summary>默认内容根（工程内 `CAResources/`，与源导入器默认根同一口径）。</summary>
        internal const string DefaultContentDirectory = "CAResources";

        internal static string ContentDirectory()
        {
            string declared = Environment.GetEnvironmentVariable(ContentDirectoryVariable);
            return string.IsNullOrEmpty(declared) ? DefaultContentDirectory : declared;
        }

        /// <summary>游戏程序集的绝对路径：引擎程序集所在目录（= exe 目录）+ 文件名。</summary>
        internal static string AssemblyFullPath()
        {
            string baseDirectory = Path.GetDirectoryName(typeof(ScriptImporter).Assembly.Location) ?? string.Empty;
            return Path.GetFullPath(Path.Combine(baseDirectory, ScriptAssemblyResource.AssemblyFileName));
        }

        internal static void Write(string key, object value)
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
            if (string.IsNullOrEmpty(path))
            {
                return;
            }
            string text = key + "=" + Convert.ToString(value, System.Globalization.CultureInfo.InvariantCulture) + "\n";
            File.AppendAllText(path, text, new System.Text.UTF8Encoding(false));
        }
    }
}
