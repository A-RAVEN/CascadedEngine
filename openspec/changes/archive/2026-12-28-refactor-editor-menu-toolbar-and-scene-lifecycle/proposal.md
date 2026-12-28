## Why

当前 ImGui 编辑器把场景的「保存 / 关闭 / 运行」三个全局动作直接塞在右侧 `Inspector` 面板里：一旦用户点击「关闭」场景，既没有顶部 `File` 菜单也没有资产浏览器双击打开或空态引导入口，场景仿佛“打不开了”；同时缺少 Unity 风格的顶部主菜单栏、居中播放控制工具栏（`Play / Pause / Step`）和 `Window` 面板显隐/重置布局入口，日常编辑体验粗糙。这些问题全部属于引擎通用的编辑器工作台壳层能力（2D/3D 完全共享），应在引入内嵌 `Game` 视口（`ED-04`）和推进阶段 7 独立导出之前先打通。

## What Changes

- **扩展 `IImGui` 通用基础原语（保持严格接口封装）**：在 `IMGUIContext/header/IMGUIContext/IImGui.h` 新增通用无业务耦合的 ImGui 方法：`BeginMainMenuBar` / `EndMainMenuBar`、`BeginMenu` / `EndMenu`、`MenuItem`、`Separator`、`BeginDisabled` / `EndDisabled`、`BeginTopBar` / `EndTopBar`（基于 `ImGui::BeginViewportSideBar` 保留顶部工具栏区域，不侵占 dockspace）、`FocusWindow` 与 `RequestResetDockLayout`（docking 策略与节点 ID 仍 100% 留在 C++ `IMGUIContext` 内部，不向 C# 泄露任何 dock 布局接口）；同步更新 `binding-methods.lock` 与 `bindable-audit.md`。
- **Unity 风格顶部主菜单栏与居中播放工具栏**：
  - 顶部主菜单栏新增 `文件 (File)`（新建场景 / 打开场景子菜单列举当前工程 `CAResources/**/*.scene` / 保存 / 另存为 / 关闭场景）与 `窗口 (Window)`（勾选显隐 `SceneView` / `Hierarchy` / `Inspector` / `资产浏览器` / `Console` 及 `重置默认布局`）。
  - 顶部居中播放工具栏提供 `运行/停止 (Play/Stop)`、`暂停 (Pause)` 与 `单步 (Step)` 三个标准控制按钮，通过 `ui-query` 暴露精确点击矩形（`toolbar_play_rect`、`toolbar_pause_rect`、`toolbar_step_rect`、`menu_file_rect`）与只读状态（`scene_paused`、`scene_has_document`）。
- **重构场景生命周期与消除空态死胡同**：
  - 将「保存 / 关闭 / 运行」从 `Inspector` 移出，使 `Inspector` 回归纯粹的实体/资产属性面板（保留顶部当前场景名与 `*` 脏标记只读标题）。
  - 支持「新建未命名场景（内存新建，首次保存/另存为指定相对路径）」与「另存为」；当文档有未保存修改时，新建/打开/关闭统一弹出醒目的全局确认交互（保存并继续 / 放弃修改 / 取消），不再藏在 Inspector 内。
  - 无打开场景的空态下，`Hierarchy` 与 `SceneView` 提供直观的「新建场景」与「打开场景」快捷入口；同时在 `EditorWeb/src/assets.ts` 中为 `.scene` 行增加**双击直接打开**（保留详情区原有「打开场景」按钮以兼容既有脚本）。
- **固定步长时钟增加显式单步能力**：在 `Scripting/Managed/FixedStepSimulation.cs` 为 `FixedStepClock` 新增维度无关的 `RequestSingleStep()`，支持在 `Paused == true` 状态下点击工具栏 `Step` 时精确推进 1 个固定步长。
- **更新既有编辑器测试与双门禁脚本**：将 `Test/GPUBackendTester/Main.cpp` 中 4 处按 `"保存"` 文本宽度硬编码偏移点击 Inspector 运行/保存的逻辑迁移为读取结构化控件矩形或 `File` 菜单/工具栏按钮，并同步扩展 `Tools/check_editor_launcher.py` 覆盖菜单、场景新建/打开/保存、空态恢复、工具栏 Play/Pause/Step 与双击 `.scene`。

## Capabilities

### New Capabilities
- `editor-workbench-chrome`: Unity 风格顶部主菜单栏（`File`/`Window`）、顶部居中 Play/Pause/Step 工具栏、全局未保存修改确认交互、空态场景引导入口与资产浏览器双击打开 `.scene`。

### Modified Capabilities
- `editor-scene-editing`: 场景新建、打开、保存、另存为与关闭入口迁至顶部 `File` 菜单与资产浏览器双击/空态引导，Inspector 回归纯实体与资产属性检查器；保留既有序列化、脏标记与未保存切换确认语义。
- `fixed-step-simulation`: 为 `FixedStepClock` 新增暂停态下的单步推进契约（`RequestSingleStep()`），在 `Paused == true` 时单帧精确执行 1 次固定步长回调后恢复冻结。

## Non-goals

- 不在本 change 中实现内嵌停靠 `Game` 视口（由后续 `ED-04` `add-docked-game-view-panel` 承接；本 change 中点击工具栏 Play 仍沿用既有试玩窗口路径，确保职责清晰解耦）。
- 不做场景编辑级 Undo/Redo、Hierarchy 实体增删复制、资产稳定 GUID（`3D-08`）或 Prefab（`3D-09`）。
- 不做自定义快捷键重绑定、Docking 布局落盘持久化（`imgui.ini`）、原生操作系统文件对话框（`IFileDialog`）或多场景同时叠加加载（Additive Scene）。
- 不引入任何 2D 或 3D 专属渲染/物理/相机概念到引擎核心或 `IImGui`。

## Impact

- **C++ 接口与实现**：`IMGUIContext/header/IMGUIContext/IImGui.h`、`IMGUIContext/IMGUIContext.cpp`、`IMGUIContext/header/IMGUIContext/IMGUIContext.h`、绑定锁文件与审计表（`binding-methods.lock`、`bindable-audit.md`）。
- **C# 托管层**：`Scripting/Managed/FixedStepSimulation.cs`、`Scripting/Managed/GameSession.cs`、`Scripting/Managed/Editor/EditorSceneDocument.cs`、`Scripting/Managed/Editor/EditorScenePlay.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`Scripting/Managed/Editor/EditorService.cs`。
- **Web 前端**：`EditorWeb/src/assets.ts`（`.scene` 双击触发 `scene-asset-action: open`）。
- **测试与验收**：`Test/GPUBackendTester/Main.cpp`（移除 4 处 Inspector 像素偏移硬编码）、`Test/GameInputTests`（`FixedStepClock.RequestSingleStep` 单测）、`Tools/check_editor_launcher.py`（静默 + `--interactive` 桌面闭环验收）。
