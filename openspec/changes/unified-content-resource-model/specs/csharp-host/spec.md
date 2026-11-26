## MODIFIED Requirements

### Requirement: 引擎必须能在本进程内拉起托管运行时并双向调用
引擎 MUST 能定位 `hostfxr`、按 `runtimeconfig.json` 拉起 .NET、加载**引擎程序集 Scripting.Managed（原样保留含 UserScript/探针）**、取 `[UnmanagedCallersOnly]` 入口调用；托管侧 MUST 能经函数表回调引擎。最小双向通道 MUST 含 Boot/Tick/log/回值。**引擎/游戏拆分：引擎 Boot+绑定后 MUST 以绝对 exe 目录路径 `Assembly.LoadFrom(GameScripts.dll)`（默认 ALC）反射加载游戏程序集（新增，编 CAResources 用户 .cs）并调 `IGameScript`（OnEngineReady/OnStart/OnUpdate）；MUST NOT 迁移 UserScript；缺 GameScripts.dll MUST 显式失败（错误码+日志点名），MUST NOT 静默继续。**

#### Scenario: 端到端一次调用有可核读数
- **WHEN** 引擎以 Debug 配置启动并执行一次 `Boot` + 一次 `Tick`
- **THEN** 引擎日志 MUST 出现托管侧一行日志，且 `Tick` 回值 MUST 与托管侧打印值一致

#### Scenario: 引擎加载游戏调钩子
- **WHEN** Boot 后加载 GameScripts.dll
- **THEN** MUST 调 GameEntry IGameScript 钩子，游戏侧经 public log 写可核日志；引擎 dll 含 UserScript 不含 GameEntry

#### Scenario: 缺游戏 dll 显式失败
- **WHEN** 移走 GameScripts.dll 启动
- **THEN** MUST 显式失败点名 GameScripts.dll，非静默继续