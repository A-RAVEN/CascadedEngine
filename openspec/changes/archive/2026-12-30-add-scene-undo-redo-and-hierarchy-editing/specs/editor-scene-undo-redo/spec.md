# editor-scene-undo-redo Specification

## Purpose

定义面向大型场景与未来类型扩展的两层增量事务撤销/重做架构（通用 `IUndoOperation` / `UndoHistory` + 细粒度纯数据场景 Delta）、`IImGui` 通用输入原语、焦点路由快捷键及 Hierarchy/Inspector 实体编辑契约。

## ADDED Requirements

### Requirement: IImGui 通用文本输入状态与组合键原语

`imgui_display::IImGui` MUST 仅以通用 ImGui 原语形式暴露 `WantTextInput()` 与 `KeyChordPressed(int32_t glfwKey, bool ctrl, bool shift, bool alt)`，由 `IMGUIContext` 直接转发 `ImGui::GetIO().WantTextInput` 与 `ImGui::IsKeyPressed` 及精确修饰键判定；MUST NOT 在 `IImGui` 引入编辑器业务专用方法。

#### Scenario: 文本框聚焦时 WantTextInput 返回真且修饰键精确匹配
- **WHEN** 用户在任意 ImGui 输入框中编辑文本时调用 `WantTextInput()`，或在非文本态按下 `Ctrl+Z` 与单独按下 `Z` 时分别调用 `KeyChordPressed(90, true, false, false)`
- **THEN** 文本输入期间 `WantTextInput()` MUST 返回 `true`；仅精确匹配 `Ctrl=true, Shift=false, Alt=false` 按下 `Z` 时 `KeyChordPressed(90, true, false, false)` 返回 `true`，单按 `Z` 或 `Ctrl+Shift+Z` MUST 返回 `false`

### Requirement: 通用可扩展增量事务栈与大场景 O(k) 场景 Delta

编辑器 MUST 提供领域无关的公开撤销操作契约 `IUndoOperation`（含 `ApplyUndo()`、`ApplyRedo()`、`EstimatedBytes` 与可选 `TryMergeWith`）及 `UndoHistory` 原子事务栈（支持步数上限 100 步与 `EstimatedBytes` 内存预算双维淘汰、保存基线 `savedCursor` 自动联动 `Dirty`、中间分支截断，以及按 `OwnerInstance` 清理外部可回收程序集自定义操作以防 ALC 泄漏）。

针对场景编辑，系统 MUST 使用细粒度纯数据 Delta（`TransformDeltaOp`、`EntityNameDeltaOp`、`ComponentDeltaOp`、`EntityLifecycleOp`，均不持有游戏程序集对象引用，C# 热重载后历史保留且零 ALC 泄漏），使单实体修改/撤销/重做在大型场景（≥ 10,000 实体）中仅触碰受影响的 `k` 个实体，MUST NOT 执行整场景全量序列化或重建全部未修改实体；新增任意 `[SceneComponent]` MUST 自动通过 `ComponentDeltaOp` 获得 Undo/Redo 而无需业务方编写额外撤销代码。

#### Scenario: Gizmo 拖拽合并单步与撤销回保存基线清除脏标记
- **WHEN** 打开已保存场景，对某实体连续执行 3 次 `TransformEditPhase.Preview` 与 1 次 `Commit`，再执行 `Undo()` 与 `Redo()`
- **THEN** `Commit` 后 `UndoCount` MUST 为 `1`、`Dirty` 为 `true` 且仅产生 1 条 `TransformDeltaOp`；`Undo()` 后实体 Transform 与子场景覆盖位 MUST 恢复原值、`UndoCount` 为 `0`、`RedoCount` 为 `1` 且 `Dirty` 自动归 `false`；`Redo()` 后恢复新 Transform 且 `Dirty` 重新为 `true`

#### Scenario: 万级实体大场景 O(1) 单实体增量撤销/重做
- **WHEN** 构造包含 `10,000` 个实体的场景并修改其中 1 个实体的 Transform 与 1 个 `[SceneComponent]`，随后执行 `Undo()` 与 `Redo()`
- **THEN** 每次编辑记录的操作数 MUST 为 `1`、单步 `EstimatedBytes` MUST 小于 `2048` 字节（绝不序列化整张场景），且其余 `9,999` 个实体的对象引用在 `Undo()`/`Redo()` 前后 MUST 保持完全同一实例（零全场景重建）

#### Scenario: 自定义 IUndoOperation 扩展、原子多操作事务与热重载按属主清理
- **WHEN** 外部扩展实现自定义 `IUndoOperation`（含 `TryMergeWith` 连续合并）并与内置操作组合提交到同一事务，随后执行 `Undo`/`Redo` 及按 `OwnerInstance` 触发热重载清理
- **THEN** `Undo` MUST 按逆序执行全部操作、`Redo` 按正序执行；同属连续操作合并为单步；`ClearForOwner(owner)` 后该属主的自定义外部操作 MUST 被清理，而引擎内置纯数据场景操作（`OwnerInstance == 0`）MUST 完整保留

#### Scenario: 历史中间分支截断与双维上限裁剪
- **WHEN** 连续执行 3 步有效编辑、撤销 1 步后再执行 1 步新编辑；以及连续执行超过 100 步或超出内存预算的编辑
- **THEN** 分支新编辑后旧重做记录 MUST 被清空（`RedoCount == 0`）；超限时最老记录 MUST 被淘汰并维持界限内，若原保存基线被淘汰则 `Dirty` 保持 `true`

### Requirement: Hierarchy 实体编辑与焦点路由快捷键

编辑器 MUST 在顶部「编辑」菜单与 Hierarchy 操作栏提供 `新建空实体`、`复制选中实体`、`删除选中实体` 及 Inspector 实体重命名，全部操作纳入增量事务撤销栈；删除实体时 MUST 在同一原子事务中清理其他实体指向被删实体的 `transform.parent` 悬空引用并支持一步撤销全部恢复。快捷键 `Ctrl+Z`/`Ctrl+Y`/`Ctrl+Shift+Z`/`Ctrl+S`/`Ctrl+D`/`Delete` MUST 在试玩期（`Play.Busy`）、弹窗确认期、ImGui 文本输入期（`WantTextInput()`）或 CEF 面板聚焦期屏蔽；当 `AssetInspector` 存在激活文档时，`Ctrl+Z`/`Ctrl+Y`/`Ctrl+S` MUST 路由至资产文档自身撤销/重做/保存，且 `Ctrl+D`/`Delete` MUST NOT 误改场景实体。

#### Scenario: 新建、重命名、复制、删除（含悬空父引用清理）与全链路增量撤销恢复
- **WHEN** 在场景中依次新建空实体 `Parent`、新建空实体 `Child` 并设置 `Child` 的 `transform.parent` 指向 `Parent`、重命名 `Parent` 为 `HeroRoot`、复制 `HeroRoot`、最后删除 `HeroRoot`，随后连续执行 `Undo` 与 `Redo`
- **THEN** 复制产出独立 UUID 新实体；删除 `HeroRoot` 后 `Child` 不得保留指向已删 `HeroRoot` 的悬空 `transform.parent`；逐步 `Undo` 后 `HeroRoot`（原索引位）、其 `Child` 父引用、原名称与实体列表 MUST 完整还原

#### Scenario: 试玩期、文本输入期与 AssetInspector 激活期焦点隔离
- **WHEN** 在 `Play.Busy == true` 或 `WantTextInput() == true` 时触发 `Ctrl+Z` / `Delete`，或在 `AssetInspector` 激活脏资产文档时触发 `Ctrl+Z` / `Delete`
- **THEN** 试玩期与文本输入期场景实体与撤销栈 MUST 保持零变化；`AssetInspector` 激活期 `Ctrl+Z` MUST 撤销资产文档而非场景，且 `Delete` MUST NOT 删除场景实体
