namespace Scripting.Managed
{
    /// <summary>
    /// 引擎的**公开日志出口**（unified-content-resource-model design D1）：游戏程序集（`GameScripts.dll`）
    /// 与引擎之间只经 public API 交互，写日志就是这一条。
    ///
    /// 它走宿主的托管日志桥（与 `[脚本]` / `[场景]` / `[编辑器]` 等读数落在同一份测试日志里），
    /// 所以游戏侧写下的"钩子被调到"这类事实在引擎日志里逐字可核。
    /// </summary>
    public static class EngineLog
    {
        /// <summary>写一行日志（null 按空串处理；不抛异常，不影响游戏逻辑）。</summary>
        public static void Write(string text)
        {
            Host.LogFromGame(text ?? string.Empty);
        }
    }
}
