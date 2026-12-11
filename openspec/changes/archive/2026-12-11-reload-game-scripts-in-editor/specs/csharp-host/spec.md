## MODIFIED Requirements

### Requirement: 引擎必须能在本进程内拉起托管运行时并双向调用

引擎 MUST 能定位 hostfxr、按 runtimeconfig.json 拉起 .NET、加载含 UserScript 与探针的 Scripting.Managed，并取 UnmanagedCallersOnly 入口。托管侧 MUST 能经函数表回调引擎，最小通道含 Boot、Tick、日志和返回值。启动时 MUST 从 exe 目录绝对路径加载 GameScripts.dll，识别内容根用户代码中的 IGameScript 实现，调用 OnEngineReady、OnStart 和 OnUpdate。普通宿主沿用引擎加载上下文。编辑器 MUST 为游戏程序集使用可卸载上下文，并与宿主共享同一份引擎契约。缺启动游戏 DLL 时 MUST 显式返回错误码并在日志点名。

#### Scenario: 端到端一次调用有可核读数

- **WHEN** 引擎以 Debug 配置启动并执行一次 Boot 和一次 Tick
- **THEN** 引擎日志 MUST 出现托管侧一行日志，且 Tick 回值与托管侧打印值一致

#### Scenario: 引擎加载游戏调钩子

- **WHEN** Boot 后加载 GameScripts.dll
- **THEN** MUST 调用 GameEntry 的 IGameScript 钩子，游戏侧经 public log 写可核日志，引擎 DLL 包含 UserScript 并将 GameEntry 留在游戏程序集

#### Scenario: 缺游戏 dll 显式失败

- **WHEN** 移走 GameScripts.dll 启动
- **THEN** MUST 显式失败并点名 GameScripts.dll

#### Scenario: 编辑器共享接口类型

- **WHEN** 编辑器连续加载两个游戏版本
- **THEN** 各版本实例都能转换为宿主的 IGameScript，Scripting.Managed 和原生绑定保持同一实例
