namespace Scripting.Managed
{
    /// <summary>
    /// 游戏脚本钩子（unified-content-resource-model 1.1，design D1）：**引擎侧的公开契约**。
    ///
    /// 实现方是内容根 `CAResources/` 下的用户 .cs（经游戏工程 `Scripting/Game/Cascaded.Game.csproj`
    /// 编进 `GameScripts.dll`）。引擎在 Boot（ABI / 布局自检通过）之后按**绝对 exe 目录路径**
    /// `Assembly.LoadFrom("GameScripts.dll")` 加载它，反射找出全部实现、各造一个实例，然后在
    /// 引擎就绪（窗口 / 窗口系统两表绑定完成）之后调 `OnEngineReady` / `OnStart`，此后每帧调
    /// `OnUpdate(GameUpdateContext)`。
    ///
    /// 与 `UserScript` 的关系：`UserScript` 是**引擎自己的测试探针**（public static、被 Host /
    /// SceneProbe / SceneRuntime 静态引用几十处），留在引擎程序集里、绝不迁移；本接口是**游戏层**
    /// 的入口，两者是不同层，钩子名同形但互不替代。
    ///
    /// 游戏侧只允许用引擎的 public API（`IGameScript` / `EngineLog` / public 场景类型）——
    /// 引擎的 internal 糖层对游戏程序集不可见，用它会编译失败（CS0122），这是刻意的边界。
    /// </summary>
    public interface IGameScript
    {
        /// <summary>引擎就绪（函数表 + 窗口 / 窗口系统绑定完成）之后调一次。</summary>
        void OnEngineReady();

        /// <summary>游戏开始运行：紧随 <see cref="OnEngineReady"/> 之后调一次。</summary>
        void OnStart();

        /// <summary>每次模拟更新调一次，所有游戏脚本共享此更新的时间步长与玩家动作快照。</summary>
        void OnUpdate(GameUpdateContext update);
    }
}
