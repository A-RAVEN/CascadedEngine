# editor-multi-select-asset-drop-and-prefs Specification

## Purpose
定义编辑器进阶关卡搭建三项核心效率能力：资产浏览器跨面板拖拽直接实例化至 Hierarchy/SceneView、Hierarchy 多选与单步 `O(k)` 原子批量编辑撤销，以及工程级 `.cascaded/editor_prefs.json` 编辑器偏好持久化。

## ADDED Requirements

### Requirement: 资产浏览器跨面板拖放实例化至 Hierarchy 与 SceneView

编辑器 MUST 复用既有 WebView 拖拽手势协议（`asset-authoring` `action: "drag"` + `IImGui.EmbeddedPress()` + 票据确认与断连取消机制），在单帧唯一投放路由下支持分根工程与单根工程将资产浏览器中的 `.scene`、`.mesh`（含无源只读产物）与 `.obj`（位于 `CAResources/`）直接拖拽释放至 Hierarchy 实体行（实例化并挂接为该实体子级）、Hierarchy 根投放区或 SceneView 视口（根级实例化）；Inspector 隐藏时不得取消跨面板手势。所有拖放实例化 MUST 作为单步 `UndoHistory` 事务入栈，子场景挂接至父实体时 MUST 同步写入 `SceneInstanceOverrides` 确保保存重开经 `SceneInstancing.SyncScene` 后仍保留父关系，`.mesh` 拖放 MUST 自动填充来自 `AssetArtifacts.json` 的 `MeshGuid`，且既有 Inspector `ReferenceFields` 字段拖放优先级与行为 MUST 保持 100% 零回归。试玩期、未打开场景、自引用循环 `.scene` 或不支持的文件后缀 MUST 被安全拦截且不污染场景。

#### Scenario: 跨面板拖放 .scene、分根 .obj 与无源 .mesh 至 Hierarchy 行与 SceneView 并保存重开可撤销
- **WHEN** 场景已打开时，依次经真实票据握手将 ① 合法子 `.scene` 拖放至 Hierarchy 某父实体行并保存重开；② 分根工程 `CAResources/*.obj` 与无源 `.mesh` 拖放至 SceneView 视口；③ 对两步分别执行 `Undo` 与 `Redo`
- **THEN** ① 子场景实例化后的根实体 MUST 挂接于目标父实体下且含 `transform.parent` 实例覆盖标记，保存并重开经 `SceneInstancing.SyncScene` 后父关系仍完整保留，单次 `Undo` 完整回滚全部新增实体；② `.obj` 与无源 `.mesh` 均 MUST 通过双根票据校验并创建含正确 `MeshPath` 与 `MeshGuid` 的实体且单次 `Undo`/`Redo` 准确还原；③ 若拖放目标落于 Inspector 资产引用字段，MUST 仍按既有 `ReferenceFields` 逻辑赋值而不误触发场景实例化

#### Scenario: 试玩期、自引用子场景与不支持后缀拖放安全拒止
- **WHEN** 在试玩期、无场景态、拖放当前场景自身形成循环、或拖放 `.txt`/`.cs` 至 Hierarchy/SceneView 时释放
- **THEN** 场景实体数、历史栈与 `Dirty` 标志 MUST 零变化，并输出可读非致命诊断提示

### Requirement: Hierarchy 多选与单步 O(k) 原子批量操作

`EditorSceneDocument` MUST 维护向后兼容的多选模型（`Selection` 保持为主选实体 ID，`SelectedIds` 暴露完整有序选集），支持点击单选、`Ctrl+Click` 增减切换与 `Shift+Click` 基于当前可见行序（`ComputeHierarchyDisplayRows()`）的连续范围选择（保持锚点）。基于多选集执行的批量删除、批量复制、批量拖拽改父级与 Inspector 批量位移增量 MUST 均作为**单条** `O(k)` 增量 `UndoHistory` 事务提交（严禁重编整场景）：批量复制与批量改父 MUST 对嵌套选中后代去重，批量改父 MUST 执行两阶段全批原子校验（任一实体触发环或 `keepWorldTransform=true` 不可表示剪切时整批中止、零修改），批量删除 MUST 在同一事务中清理未删子实体的悬空 `transform.parent`。

#### Scenario: Ctrl/Shift 多选、批量删除/复制与单步 Undo 精确还原
- **WHEN** 在含父子层级与多实体的场景中执行 `Shift+Click` 连选与 `Ctrl+Click` 剔除，再分别执行批量复制（含选中父子对）与批量删除，并对每步执行一次 `Undo` 与 `Redo`
- **THEN** ① 选中父子对批量复制 MUST 不产生重复克隆且保留克隆子树内父子关系，单次 `Undo` 移除全部新克隆实体；② 批量删除 MUST 同步清理保留子实体的悬空 `transform.parent`，单次 `Undo` 按原顺序还原全部被删实体与子父引用，回退至保存基线时 `Dirty` 归零

#### Scenario: 批量拖拽改父全批原子校验（含环/剪切整批回滚）与多选 Inspector 批量位移
- **WHEN** 选中多个实体后 ① 批量拖拽至合法目标父实体；② 批量拖拽至其中某一选中实体的后代（或带不可表示剪切的父实体且 `keepWorldTransform=true`）；③ 在多选 Inspector 提交位移偏移 `(ΔX, ΔY, ΔZ)` 并撤销
- **THEN** ① 合法批量改父在单次 `Undo` 下全部还原；② 含非法项的批量改父 MUST 整批拒绝且任何实体的父引用/变换/历史/`Dirty` 零变化；③ 批量位移以单步 `k` 个 `TransformDeltaOp` 入栈且单次 `Undo` 全部恢复原位

### Requirement: 工程级编辑器偏好持久化（.cascaded/editor_prefs.json）

编辑器 MUST 通过 `EditorPreferencesStore` 将结构化编辑器偏好（`schemaVersion=1`：`snapEnabled`、`snapPresetIndex`、`sceneCameraSpeed`、`consoleShowInfo/Warn/Error/Collapse/Filter`、`keepWorldOnReparent` 及各面板显隐开关）以防抖原子方式持久化至 `<project>/.cascaded/editor_prefs.json`，启动时加载并自动应用（含将 `sceneCameraSpeed` 作用于 `ViewportPurpose.Preview` 相机移动而不影响 `Game` 视口）。写盘 MUST 严格遵循 dirty-only（未修改偏好时不创建或改写文件）、拒绝符号链接/重解析点、永不写入 `CAResources/`、`CAAssets/` 或只读 Engine SDK，且支持 `CASCADED_EDITOR_NO_PREFS=1` 隔离；损坏 JSON、非法版本或越界数值 MUST 安全回退或裁剪至合法默认值并仅记录非致命警告，不得阻断编辑器启动。

#### Scenario: 偏好修改防抖原子持久化、重开恢复与未修改零写入
- **WHEN** ① 在可写工程中修改吸附步进、相机速度、Console 过滤与 `keepWorldOnReparent` 后正常关闭并重新加载偏好；② 以默认配置打开一个干净工程且不修改任何偏好后退出
- **THEN** ① 重开后所有受管偏好项精确恢复且 `<project>/.cascaded/editor_prefs.json` 为合法规范 UTF-8 JSON（零残留 `.tmp`）；② 未修改偏好时磁盘不创建也不修改 `editor_prefs.json`

#### Scenario: 损坏偏好文件、越界数值、符号链接与 CASCADED_EDITOR_NO_PREFS 隔离安全降级
- **WHEN** 面对截断损坏的 `editor_prefs.json`、`schemaVersion=99`、`sceneCameraSpeed=NaN/999`、指向 Junction 的 `.cascaded` 路径，或设置 `CASCADED_EDITOR_NO_PREFS=1`
- **THEN** 编辑器 MUST 正常启动无崩溃，损坏/非法值安全降级为默认值并仅输出非致命诊断；Junction 与 `CASCADED_EDITOR_NO_PREFS=1` 下拒绝写入目标文件
