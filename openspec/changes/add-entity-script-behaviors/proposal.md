# Proposal — SCRIPT-01 (`add-entity-script-behaviors`)

## Why

目前 CascadedEngine 具备两类托管扩展：
- 工程级单例 `IGameScript`（全局 `OnStart` / `OnUpdate`，须在代码里手动按实体名或组件查询驱动所有对象）；
- 纯数据 `[SceneComponent("...")]` 结构体（可序列化与 Inspector 编辑，但不带自身生命周期逻辑）。

实际搭建 2D/3D 关卡时，开发者最需要的是类似 Unity `MonoBehaviour` / Godot 脚本节点的**实体级可挂载 C# 行为脚本**：在 Inspector 中直接给某个实体挂上自定义 C# 行为脚本、调整其可编辑参数，在点击「运行」或导出 `CascadedPlayer.exe` 后自动按实体实例触发 `OnStart` / `OnUpdate` / `OnFixedUpdate` / `OnDestroy`，同时在编辑器热编译 C# 脚本后安全换代且绝不污染编辑态场景文档。

## What Changes

1. **公开实体行为脚本契约（`Scripting.Managed.Scene`）**：
   - 新增 `EntityBehavior` 公开基类（维度无关，2D/3D 通用）：
     - 只读运行期上下文：`Scene`、`Entity`、`EntityId`、`Transform`、`Enabled`
     - 生命周期虚方法：`OnStart()`、`OnUpdate(GameUpdateContext update)`、`OnFixedUpdate(double fixedDeltaSeconds)`、`OnDestroy()`
     - 便捷查询接口：`GetComponent<T>()`、`TryGetComponent<T>(out T)`、`SetComponent<T>(T)`、`GetBehavior<T>()`
   - 新增 `[EntityScript("script.id")]`（可选显式稳定 ID，默认取类型全名）与 `[Inspectable]` 特性（支持公开字段/可读写属性：`bool`、`int`、`float`、`string`、`Vector3`、`enum`）。
   - 新增每版本隔离的 `EntityBehaviorRegistry`（挂载于 `GameScriptVersion`，在 `GameScriptVersion.Discover` 自动发现所有非抽象 `EntityBehavior` 派生类，随 C# 脚本热重载完整换代与 `Retire()` 卸载，零 ALC 泄漏）。
2. **`SceneCodec` v5 向后兼容序列化与 `3D-09` 子场景覆盖联动**：
   - 在 `Entity` 新增纯加法 `Scripts` 集合（`List<EntityScriptData>`，含 `Id`、`Enabled`、`Fields` JSON 对象）；`SceneCodec` v5 仅在 `Scripts.Count > 0` 时写出 `"scripts": [...]`，旧 `.scene` 与无脚本实体的落盘字节保持 100% 兼容。
   - 在 `SceneInstanceOverrides` 新增 `Script(string id)` / `ScriptRemoved(string id)` 覆盖项，使子场景实例上增删改实体脚本与既有 `3D-09` 同步/还原/应用完全一致。
3. **统一运行时调度宿主（`EntityBehaviorHost`）**：
   - 接入 `SceneRuntime` / `GameSession`：在活动游戏场景（编辑器 Play 试玩副本与独立播放器 `CascadedPlayer.exe`）中自动按实体挂载清单实例化启用的行为脚本、应用序列化字段值、首帧调用 `OnStart()`、每帧推进 `OnUpdate(update)` 与固定步长 `OnFixedUpdate(fixedDt)`（复用 `FixedStepSimulation` 步进），停止试玩或注销场景时逆序调用 `OnDestroy()` 并彻底释放实例。
   - 单脚本生命周期抛异常时捕获并记录带实体 ID 与脚本 ID 的诊断日志，不拖垮同帧其他脚本或引擎主循环；编辑态（非 Play）绝不执行游戏行为脚本。
4. **Inspector 实体脚本面板与资产浏览器模板联动**：
   - 在 `EditorSceneDocument` / 新增 `ScriptInspector` 中为选中实体渲染「脚本」区段（位于「旋转 / 缩放」与重命名下方，不偏移既有 C++ 像素测试）：`+ 添加脚本`（列出当前 `EntityBehaviorRegistry` 全部可用脚本）、启用勾选框、可检查字段实时编辑（接入 `ED-07` `UndoHistory` 的 `ScriptDeltaOp` 增量撤销栈）、移除脚本、缺失脚本类型显式提示（只读保活不丢原 JSON）；试玩期间只读显示。
   - 资产浏览器 `AssetTypeCapabilities` 新增内置「实体行为脚本（C#）」模板（`builtin.entity-behavior`，生成继承 `EntityBehavior` 的合法 C# 模板，保存后经既有热编译自动出现在 Inspector「添加脚本」列表中）。

## Impact

- **零 C++ 绑定变更**：完全坐落于托管框架层 `Scripting/Managed/`，零 C++ 公开头或 `CA_BIND` 变动，保持引擎核心精简。
- **零侵入既有工程**：不改动 `Samples/PhysicsSandbox3D`、`Samples/Mesh3D`、`Samples/TwoPass2D` 的默认 `.scene` 实体与既有测试基线；在单元单测与外部工程端到端测试中完整验证编辑器编辑、试玩隔离、C# 热重载与独立播放器 `CascadedPlayer.exe` 执行。
