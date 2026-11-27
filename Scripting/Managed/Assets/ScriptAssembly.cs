using System;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets
{
    /// <summary>
    /// 脚本产物资源（unified-content-resource-model 2.2，design D4）：游戏程序集 `GameScripts.dll` 的
    /// 资源对象。它由脚本导入器（`ScriptImporter`）产出、经管线 `RegisterResource` 注册到资源注册表，
    /// `HasResource("GameScripts.dll")` 因此为真 —— 脚本和 shader 同构：源 → 编译产物 → 注册 → 可浏览。
    ///
    /// **注册表没有 kind 参数**：kind 只在显示层（`AssetDisplayProviders`）；这里只表达"这坨字节是一个
    /// 可注册的产物"。`Serialize()` 原样返回程序集字节 —— 管线落盘写出的就是一份二进制一致的
    /// `GameScripts.dll`（测试按裸字节对拍）。
    /// </summary>
    public sealed class ScriptAssemblyResource : ResourceBase
    {
        /// <summary>当前格式版本（本资源没有自己的头部：字节就是 PE 程序集本体）。</summary>
        public const int FormatVersion = 1;

        /// <summary>程序集名（与引擎 `GameAssembly.FileName`、build.py 的拷贝清单逐字一致）。</summary>
        public const string AssemblyFileName = "GameScripts.dll";

        /// <summary>程序集裸字节（PE 镜像）。</summary>
        public byte[] Bytes = Array.Empty<byte>();

        public override byte[] Serialize()
        {
            return Bytes ?? Array.Empty<byte>();
        }
    }
}
