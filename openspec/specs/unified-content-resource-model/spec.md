# unified-content-resource-model Specification

## Purpose
统一内容根与一切皆资源（含脚本）：以 `CAResources/` 为单一内容根，用户游戏 .cs 与 shader/图/模型按功能文件夹混放（参考 Unity 单一 Assets/ 根）。引擎程序集 Scripting.Managed 原样保留（含 UserScript 探针），游戏程序集 GameScripts 新增、编内容根用户 .cs，经引擎反射加载调 IGameScript；脚本产物同 shader 走源→编译→注册→可浏览管线。资产浏览器以派生文件夹树浏览源文件，编译/导入产物按 kind 隐藏。
## Requirements
### Requirement: 必须单一内容根混放且游戏层为新增用户代码（不迁引擎探针）

MUST 以 `CAResources/` 为单一内容根，用户游戏 .cs 与 shader/图/模型混放。**引擎程序集 Scripting.Managed 原样保留现有全部代码（含 UserScript 探针/场景钩子），MUST NOT 迁移 UserScript**（它是引擎代码，被 Host/SceneProbe/SceneRuntime 静态引用）。**游戏程序集＝新增** `Scripting/Game/Cascaded.Game.csproj`（GameScripts，TFM net8.0，ProjectReference 引擎），只编 `CAResources/**/*.cs`（显式 Compile Include 收工程外文件），初始示例 GameEntry.cs。

#### Scenario: 引擎探针不迁仍过

- **WHEN** 拆分后跑 TestScriptHost/TestCSharpWindow/TestCSharpTriangle/TestCSharpScene
- **THEN** MUST 仍过（UserScript/探针留在引擎，静态引用不断）；引擎 dll MUST 含 UserScript、MUST NOT 含 GameEntry

#### Scenario: 游戏工程只编内容根用户 cs

- **WHEN** 构建 GameScripts
- **THEN** GameScripts.dll MUST 含 GameEntry、MUST NOT 含 UserScript/Host/探针类型；示例 .cs 在 CAResources 功能文件夹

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

### Requirement: 脚本产物必须注册且源可浏览（注册表无 kind）

GameScripts.dll MUST 经脚本导入器（ResourceImporterBase，Produce→管线 RegisterResource）注册，`HasResource("GameScripts.dll")` 真。**注册表无 kind 参数，MUST NOT 写「注册表 kind=script」**；kind 只在显示层。源 .cs 经提供者 kind=csharp-source 浏览；GameScripts.dll 为产物隐藏。

#### Scenario: 注册与源浏览

- **WHEN** 脚本导入器产出 GameScripts.dll 注册后 list-assets
- **THEN** HasResource("GameScripts.dll") MUST 真；list-assets MUST 含 .cs 源条目（csharp-source）、MUST NOT 含 GameScripts.dll 条目

