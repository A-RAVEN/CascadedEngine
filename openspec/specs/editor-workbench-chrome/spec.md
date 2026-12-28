# editor-workbench-chrome Specification

## Purpose

定义 ImGui 编辑器壳的 Unity 风格顶部主菜单栏、顶部居中播放控制工具栏、面板显隐与默认布局重置、无死胡同空态引导以及资产浏览器双击打开场景的通用交互契约。

## Requirements

### Requirement: Unity 风格顶部主菜单栏与窗口面板控制

ImGui 编辑器壳 MUST 在主视口顶部提供主菜单栏，至少包含「文件」与「窗口」两个一级菜单，且全部通过维度无关的通用 `IImGui` 原语实现，不向 C# 暴露 docking 节点细节。顶部主菜单栏与工具栏 MUST 位于 dockspace 上方且不遮挡任何停靠面板内容，且不改变左右栏 25%/25% 对称布局与底部资产/Console 同节点页签结构。

#### Scenario: 通过文件菜单新建、打开、保存与另存场景

- **WHEN** 用户在编辑器中打开顶部「文件」菜单，依次执行新建场景、另存为 `Scenes/SavedCopy.scene`、关闭场景，再从「文件 → 打开场景」子菜单打开工程内已有场景
- **THEN** 新建场景进入可编辑内存态并标记脏态，另存为成功在工程 `CAResources/` 下落盘并更新当前场景键，关闭后通过「文件 → 打开场景」可立即重新打开任意 `.scene` 文件，整个过程无死胡同

#### Scenario: 通过窗口菜单显隐面板与重置默认布局

- **WHEN** 用户打开顶部「窗口」菜单取消勾选某个面板（如 `Console` 或 `Hierarchy`），随后再次勾选或点击「重置默认布局」
- **THEN** 取消勾选时该面板隐藏，再次勾选时重新显示并可置前；点击「重置默认布局」后下一帧由 C++ `IMGUIContext` 重建 Unity 默认布局且左右栏宽保持对称（±1px）

### Requirement: 顶部居中播放控制工具栏与结构化读数

ImGui 编辑器壳 MUST 在主菜单栏下方提供顶部工具栏，居中放置「运行/停止」、「暂停」与「单步」按钮，并将精确客户端点击矩形（`toolbar_play_rect`、`toolbar_pause_rect`、`toolbar_step_rect`、`menu_file_rect`）与状态（`scene_paused`、`scene_has_document`）暴露至 `ui-query` 读数。试玩期间，修改/切换场景的菜单项 MUST 被显式禁用。

#### Scenario: 通过工具栏按钮控制运行、暂停、单步与停止

- **WHEN** 打开有效场景后通过真实鼠标点击 `toolbar_play_rect` 启动试玩，再点击 `toolbar_pause_rect` 暂停、点击 `toolbar_step_rect` 单步推进，最后点击 `toolbar_play_rect` 停止试玩
- **THEN** 点击运行后 `scene_play=1`；点击暂停后 `scene_paused=1` 且模拟时钟冻结；点击单步后精确推进 1 个固定步长并保持 `scene_paused=1`；点击停止后 `scene_play=0` 且 `scene_paused=0`

#### Scenario: 试玩前预置暂停态

- **WHEN** 在编辑态先点击 `toolbar_pause_rect` 使暂停按钮处于激活态，再点击 `toolbar_play_rect` 启动试玩
- **THEN** 试玩会话创建后立即以 `Paused=true` 进入首帧冻结态，直至用户取消暂停或点击单步

### Requirement: 无死胡同空态引导与资产浏览器双击打开场景

当编辑器未打开任何场景时，Hierarchy 与 SceneView MUST 展示明确的空态引导入口（至少提供「新建场景」与打开已有场景的指引/入口）。在资产浏览器中，双击任意 `.scene` 文件行 MUST 直接发起打开场景动作；当当前场景存在未保存修改时，新建、打开或关闭场景 MUST 弹出不依赖 Inspector 可见性的全局确认交互（保存并继续 / 放弃修改 / 取消）。

#### Scenario: 关闭场景后从资产浏览器双击或空态引导恢复

- **WHEN** 用户关闭当前场景进入空态，随后在资产浏览器双击 `Scenes/Sandbox.scene`（或点击空态引导/顶部「文件 → 打开场景」）
- **THEN** 目标场景成功重新加载并恢复 SceneView 画面与 Hierarchy 实体列表，且资产浏览器详情区原有「打开场景」按钮仍保持可用

#### Scenario: 隐藏 Inspector 时离开脏场景仍弹出全局确认

- **WHEN** 用户修改实体位置使文档变脏，隐藏 Inspector 面板后尝试新建场景或双击打开另一场景
- **THEN** 全局确认交互清晰呈现「保存并继续 / 放弃修改 / 取消」；选择「取消」保留原脏文档与修改，选择「放弃修改」或「保存并继续」按对应语义完成切换
