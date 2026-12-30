# entity-script-behaviors Specification

## Purpose

定义实体级可挂载 C# 行为脚本（`EntityBehavior`）、可换代脚本发现与注册（`EntityBehaviorRegistry`）、`.scene` v5 纯加法脚本序列化、统一运行期调度（编辑器试玩与独立播放器）及 Inspector 挂载编辑契约。

## ADDED Requirements

### Requirement: EntityBehavior 公开契约与可换代脚本发现

`Scripting.Managed.Scene` MUST 提供公开的维度无关基类 `EntityBehavior`（含 `Scene`、`Entity`、`EntityId`、`Transform`、`Enabled`、`OnStart()`、`OnUpdate(GameUpdateContext)`、`OnFixedUpdate(double)`、`OnDestroy()` 及组件/同实体行为查询方法）与 `[EntityScript]` / `[Inspectable]` 特性。`GameScriptVersion` 在加载游戏程序集时 MUST 自动发现非抽象 `EntityBehavior` 子类并登记至版本隔离的 `EntityBehaviorRegistry`（拒绝重复脚本 ID），并在程序集换代 `Retire()` 时清空全部反射引用以保证可回收 `AssemblyLoadContext` 正常卸载。

#### Scenario: 自动发现行为脚本并在程序集卸载时零残留
- **WHEN** 游戏程序集定义带 `[EntityScript("game.spinner")]` 与可检查字段（`float`/`int`/`bool`/`string`/`Vector3`/`enum`）的 `EntityBehavior` 派生类并由 `GameScriptVersion` 加载，随后触发换代 `Retire()`
- **THEN** 激活期 `EntityBehaviorRegistry.Active.Find("game.spinner")` MUST 命中该脚本并暴露完整字段元数据与默认值；`Retire()` 后旧注册表 MUST 清空且不阻止旧 `AssemblyLoadContext` 回收

#### Scenario: 拒绝同一程序集内的重复脚本 ID
- **WHEN** 两个 `EntityBehavior` 派生类声明相同的 `[EntityScript("dup.id")]`
- **THEN** `EntityBehaviorRegistry` 注册阶段 MUST 抛出 `InvalidOperationException` 并明确点名冲突 ID

### Requirement: .scene v5 纯加法脚本序列化与子场景覆盖兼容

`Entity` MUST 支持 `Scripts` 集合并在 `SceneCodec` v5 中以可选 `"scripts"` 数组序列化（空集合时不写出，保持既有 `.scene` 100% 字节兼容）。加载包含未知脚本 ID 或未知字段的 `.scene` 时 MUST 无损保留原始 JSON 数据并在保存时写回，不得静默丢弃；子场景实例上增删改实体脚本 MUST 接入 `SceneInstanceOverrides` 与 `SceneInstancing.SyncScene`。

#### Scenario: 含脚本与无脚本场景往返及未知脚本保活
- **WHEN** 将挂有 `game.spinner` 与一个当前未编译的未知脚本 `game.missing` 的实体序列化保存再重新加载，并对无脚本实体单独序列化比对
- **THEN** 含脚本实体的 `id`、`enabled` 与全部字段值 MUST 逐字段无损往返且 `game.missing` 原样保留；无脚本实体的输出 JSON MUST 不包含 `"scripts"` 字段

### Requirement: 编辑器试玩与独立播放器统一行为调度及编辑隔离

`EntityBehaviorHost` MUST 仅在活动游戏运行时（编辑器 Play 试玩副本与独立播放器 `CascadedPlayer.exe`）实例化并驱动启用的实体行为脚本：按实体顺序注入字段并调用 `OnStart()`、每帧执行 `OnUpdate(GameUpdateContext)` 与同步暂停/单步的 `OnFixedUpdate(double)`、停止或退出时逆序调用 `OnDestroy()`；单个脚本抛出异常 MUST 被隔离记录而不中断同帧其他脚本或引擎循环；编辑器编辑态（非 Play）MUST NOT 执行行为脚本，且试玩期间脚本对 Transform/组件的修改 MUST 严格隔离于试玩副本、不污染编辑文档。

#### Scenario: 完整生命周期、暂停/单步、异常隔离与试玩隔离
- **WHEN** 场景包含正常移动脚本 `MoverBehavior` 与首帧抛异常的 `BrokenBehavior`，进入 Play 推进若干帧、切换 Pause/Step、再停止 Play
- **THEN** `BrokenBehavior` 异常被捕获记录且 `MoverBehavior` 仍正常完成 `OnStart` / `OnUpdate` / `OnFixedUpdate`；Pause 期间 `OnFixedUpdate` 冻结、Step 精确推进 1 步；停止 Play 后逆序触发 `OnDestroy()` 且编辑文档实体 Transform 保持试玩前原值

#### Scenario: 独立播放器（CascadedPlayer.exe）直接驱动外部工程实体脚本
- **WHEN** 将包含实体挂载行为脚本的外部工程通过只读 Engine SDK 导出并运行 `CascadedPlayer.exe`
- **THEN** 独立播放器 MUST 自动执行该实体行为脚本的 `OnStart` 与 `OnUpdate` 并按脚本驱动更新场景状态

### Requirement: Inspector 实体脚本挂载编辑与撤销联动

编辑器 Inspector MUST 为选中实体提供「脚本」区段，支持从当前 `EntityBehaviorRegistry` 添加脚本、切换 `Enabled`、编辑全部支持的 `[Inspectable]` 字段与移除脚本；上述全部操作 MUST 通过 `ScriptDeltaOp` 接入 `ED-07` `UndoHistory` 支持完整 Undo/Redo，并在试玩期转为只读展示；资产浏览器 MUST 提供内置「实体行为脚本 (C#)」创建模板（`builtin.entity-behavior`）。

#### Scenario: Inspector 挂载编辑脚本与 Undo/Redo 联动
- **WHEN** 在编辑器中为实体添加 `game.spinner`、修改其浮点参数与 `Enabled` 状态、随后连续执行 `Undo` 与 `Redo`
- **THEN** 每步修改 MUST 记入场景撤销栈并可精确撤销/重做至原状态
