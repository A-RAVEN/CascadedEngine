## MODIFIED Requirements

### Requirement: 引擎必须加载游戏程序集并调真实钩子且缺失显式失败

构建 MUST 分别编译引擎和内容根的游戏工程，并将 GameScripts.dll 放入 bin。启动时 MUST 使用 exe 目录中的绝对路径，识别公开 IGameScript 的实例并调用 OnEngineReady、OnStart、OnUpdate(GameUpdateContext)。游戏只依赖引擎 public API。编辑器会话中后续版本 MAY 从独立编译目录加载，且 MUST 与引擎共享脚本契约。启动时缺 GameScripts.dll MUST 显式失败并返回错误码和点名日志。

#### Scenario: 加载调钩子可核

- **WHEN** 引擎 Boot 后加载 GameScripts.dll
- **THEN** MUST 从 exe 目录绝对路径加载启动版本并调用 GameEntry 的三个钩子，游戏侧经引擎 public log 写出点名 GameScripts 的可核日志

#### Scenario: 缺游戏 dll 显式失败

- **WHEN** 移走 GameScripts.dll 启动
- **THEN** MUST 显式失败，错误码和日志点名 GameScripts.dll

#### Scenario: 会话内加载新产物

- **WHEN** 编辑器为已打开的项目编译出候选版本
- **THEN** MUST 可使用该版本独立的编译产物完成切换，下一轮游戏使用新版行为，无需覆盖正在加载的 bin 文件
