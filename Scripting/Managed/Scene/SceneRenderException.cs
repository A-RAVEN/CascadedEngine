// 场景渲染失败（csharp-scene-foundation 任务 3.1 / design D4 的报错口径）。
//
// 视口内的资源错误由 RenderViewport.Draw 捕获并给出诊断，宿主正常清屏。
// 只有逃出视口处理范围的异常才由 Host.Tick 写入 LastError。
//
// 与 `SceneFormatException` 分开：那是文件内容不合格式（加载期、无后端），
// 这是渲染期资源 / 后端问题 —— 两者调用方的处置完全不同，合在一起会让用例分不清是哪一类。
using System;

namespace Scripting.Managed.Scene
{
    /// <summary>场景渲染期的明确失败（不静默跳过实体、不假成功）。</summary>
    public sealed class SceneRenderException : Exception
    {
        public SceneRenderException(string message) : base(message)
        {
        }

        public SceneRenderException(string message, Exception innerException) : base(message, innerException)
        {
        }
    }
}
