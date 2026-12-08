using System.Globalization;
using Scripting.Managed;

namespace CascadedGame
{
    /// <summary>
    /// 示例游戏脚本（unified-content-resource-model 1.1 / 2.1，design D1 / D2）。
    ///
    /// 位置就是"混放"的证据：它在**内容根的功能文件夹** `CAResources/Game/` 下，和 shader / 图 / 模型
    /// 同根；游戏工程 `Scripting/Game/Cascaded.Game.csproj` 用 `<Compile Include="..\..\CAResources\**\*.cs" />`
    /// 把它编进 `GameScripts.dll`，引擎 Boot 之后反射认出它是 `IGameScript` 并调三个钩子。
    ///
    /// 只用引擎的 public API（`IGameScript` / `EngineLog`）：引擎的 internal 糖层对游戏程序集不可见，
    /// 用它会编译失败（CS0122）—— 这条边界是设计里写死的。
    /// </summary>
    public sealed class GameEntry : IGameScript
    {
        private int m_updateCount;

        /// <summary>引擎就绪（函数表 + 窗口 / 窗口系统绑定完成）后调一次。</summary>
        public void OnEngineReady()
        {
            EngineLog.Write("[游戏] GameScripts：GameEntry.OnEngineReady 已调用" +
                           "（内容根 CAResources/Game/ 的用户代码被引擎认出）");
        }

        /// <summary>游戏开始运行（紧随 OnEngineReady）后调一次。</summary>
        public void OnStart()
        {
            EngineLog.Write("[游戏] GameScripts：GameEntry.OnStart 已调用");
        }

        /// <summary>每帧调一次；只把第 1 次写进日志（每帧写会淹掉同进程其它用例的读数）。</summary>
        public void OnUpdate(GameUpdateContext update)
        {
            if (System.Environment.GetEnvironmentVariable("CASCADED_SCOPED_TASK_TEST") == "1")
                ScopedTaskAcceptance.Tick();
            if (m_updateCount == 0 && System.Environment.GetEnvironmentVariable("CASCADED_ASSET_CODEC_TEST") == "1")
                AssetCodecAcceptance.Run();
            string meshPhase = System.Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE");
            if (!string.IsNullOrEmpty(meshPhase)) SceneMeshAcceptance.Step(meshPhase, update.Input);
            ++m_updateCount;
            if (m_updateCount == 1)
            {
                EngineLog.Write("[游戏] GameScripts：GameEntry.OnUpdate 第 1 次，dt=" +
                                update.DeltaSeconds.ToString("F3", CultureInfo.InvariantCulture) + " 秒");
            }
        }
    }
}
