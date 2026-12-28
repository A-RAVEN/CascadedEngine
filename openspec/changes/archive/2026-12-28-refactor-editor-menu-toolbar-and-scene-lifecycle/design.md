## Context

`CascadedEditor` 已通过 `ED-01` 和 `ED-02` 解决运行时卡顿、中文 IME 拦截键盘与真实桌面双门禁验收问题，但工作台 UI 仍停留在早期验证形态：
- 全局动作「保存 / 关闭 / 运行」挤在 `Inspector` 内（`EditorSceneDocument.DrawInspector`），破坏了 Inspector 只展示选中对象/资产属性的职责边界。
- 一旦点击「关闭」，用户既看不到顶部 `File` 菜单，也没有空态引导或资产浏览器双击 `.scene` 打开入口，场景看起来像“打不开了”。
- 缺少 Unity 风格的顶部主菜单栏（`File` / `Window`）和居中播放控制工具栏（`Play / Pause / Step`），也无法在 `Paused` 态精确单步推进 `FixedStepClock`。
- 既有 `Test/GPUBackendTester/Main.cpp` 有 4 处通过 `ImGui::CalcTextSize("保存")` 硬编码像素偏移去点 Inspector 里的运行按钮，极易随 UI 文案变化而脆弱失效。

本设计严格遵守引擎封装与维度无关原则：C++ `IImGui` 仅提供通用 UI 原语，docking 节点管理完全留在 C++ `IMGUIContext`，场景生命周期与工具栏状态留在 C# `Scripting.Managed.Editor`，零 2D/3D 专属假设。

## Goals / Non-Goals

**Goals:**
- 提供一组最小、通用、可被 `CodeGen` 自动投影的 `IImGui` 菜单/工具栏/焦点原语，保持 `check_interface_encapsulation.py` 0 违规与 `check_bindings.py` 0 问题。
- 建立 Unity 风格顶部主菜单栏（`文件`、`窗口`）与顶部居中播放工具栏（`运行/停止`、`暂停`、`单步`），并确保其不遮挡、不破坏下方 5 面板 Unity 默认布局（左右栏等宽 ±1px、底栏资产与 Console 同节点默认选中资产）。
- 让场景生命周期无死胡同：支持 `新建场景`、`打开场景`（`File -> 打开场景` 列表 + 资产浏览器双击 `.scene` + 空态引导按钮）、`保存`、`另存为`、`关闭场景`，所有离开未保存文档的操作都走统一醒目的全局确认交互（不依赖 Inspector 是否打开）。
- 在 `FixedStepClock` 上补齐维度无关的单步推进契约 `RequestSingleStep()`，联动工具栏 `Pause` / `Step`。
- 将 `Test/GPUBackendTester/Main.cpp` 与 `Tools/check_editor_launcher.py` 全部迁移到结构化 `ui-query` 矩形与菜单/工具栏交互，彻底消除硬编码文本宽度点击。

**Non-Goals:**
- 不实现内嵌停靠 `Game` 视口（由 `ED-04` 承接）。
- 不实现场景编辑 Undo/Redo、Hierarchy 实体增删复制、稳定资产 GUID（`3D-08`）或 Prefab（`3D-09`）。
- 不实现原生 OS 文件选择器（`IFileDialog`）或布局落盘持久化（`imgui.ini`）。

## Decisions

### D1. `IImGui` 通用原语扩展（严禁泄露 docking 节点或编辑器业务类型）
在 `IMGUIContext/header/IMGUIContext/IImGui.h` 新增以下纯通用 ImGui 原语（全部落在既有 CodeGen 标量/字符串投影矩阵内，零生成器改动）：
- `bool BeginMainMenuBar()` / `void EndMainMenuBar()`
- `bool BeginMenu(castl::string const& label, bool enabled)` / `void EndMenu()`
- `bool MenuItem(castl::string const& label, bool selected, bool enabled)`
- `void Separator()`
- `void BeginDisabled(bool disabled)` / `void EndDisabled()`
- `bool BeginTopBar(castl::string const& id, float height)` / `void EndTopBar()`：封装 `ImGui::BeginViewportSideBar(id, ImGui::GetMainViewport(), ImGuiDir_Up, height, flags)`，自动缩减主视口 `WorkPos/WorkSize`，无需向 C# 暴露 `ImGuiViewport*` 或 dockspace ID。
- `void FocusWindow(castl::string const& name)`：封装 `ImGui::SetWindowFocus(name)`，供 `Window` 菜单置前窗口及 `ED-04` 自动聚焦 `Game` 页签复用。
- `void RequestResetDockLayout()`：仅置位 `IMGUIContext::m_DockLayoutBuilt = false`，由 C++ 在下一帧 `SubmitDockingFrame()` 内按既有 Unity 默认规则重建布局；docking 逻辑 100% 保持在 C++ 内部。
- **替代方案**：把顶部菜单和工具栏硬编码进 C++ `IMGUIContext`。拒绝理由：菜单项列表、场景列表、Play/Pause/Step 状态与回调都归属 C# `ImGuiEditorShell`，放进 C++ 会严重破坏跨模块状态归属。

### D2. 顶部主菜单栏与工具栏的帧序与布局对齐
- 在 `IMGUIContext::UpdateDockingFrame()` 中，`SubmitDockingFrame()` 在 `OnFrame()` 之前调用 `viewport->WorkPos` / `WorkSize`。
- 为避免首帧出现菜单栏与 dockspace 重叠：
  - `BeginMainMenuBar()` 与 `BeginTopBar()` 在 `OnFrame()` 中提交时，`IMGUIContext` 记录本帧顶部 chrome 总高度（菜单栏高度 + 工具栏高度），并由 `BeginViewportSideBar` 更新主视口 `WorkRect`。
  - 在 `SubmitDockingFrame()` 中，当 `m_EditorShell` 启用且记录到非零顶部预留高度（或在首帧通过 `ImGui::GetFrameHeight()` + 约定工具栏高度兜底，或让宿主窗口采用 `ImGuiViewport::WorkPos/WorkSize` 并在顶部栏变化时自适应），dockspace 始终紧贴顶部工具栏下方铺满剩余区域，保证左右栏宽严格对称（±1px）且零重叠。
  - 非编辑器测试（如 `TestImGuiDockingSceneView` 的 `DockingFrameProbe`，不调用 `BeginMainMenuBar`/`BeginTopBar`）顶部高度为 `0`，行为与之前逐像素一致。

### D3. 场景生命周期与全局确认交互
- `EditorSceneDocument` 状态扩充：
  - 支持「内存未命名新建场景」：`NewScene(contentRoot)` 创建空 `Scene` 实例，设置 `key = null`（显示名为 `Untitled.scene *`）、`dirty = true`；首次点 `保存` 时自动进入 `另存为` 输入流（默认建议路径 `Scenes/NewScene.scene`），允许用户输入相对于 `CAResources/` 的 `.scene` 路径后写入磁盘并切换 `key` 与刷新资产浏览器。
  - `OpenSceneList(contentRoot)`：按需扫描当前工程 `CAResources/` 下所有 `.scene` 相对路径（仅在菜单展开或资产变化时刷新，绝不在热路径每帧扫盘），供 `文件 -> 打开场景` 子菜单 1 键打开。
  - `RequestNew` / `RequestOpen` / `RequestClose`：只要 `dirty == true`，统一挂起 `pendingAction` 并弹出居中浮动确认窗（不依赖 Inspector 是否打开），提供 `保存并继续` / `放弃修改` / `取消` 三个明确按钮；试玩期间（`Play.Busy`）所有文档修改/新建/打开/保存/关闭菜单项均经 `BeginDisabled(true)` 显式禁用。
  - **Inspector 职责净化**：移除 `Inspector` 内的 `保存`、`关闭`、`运行`、`停止` 按钮；Inspector 顶部仅显示当前场景路径 + `*`（无选中实体时提示在 Hierarchy 或 SceneView 选中对象；无打开场景时提示通过顶部 `文件` 菜单或双击资产浏览器 `.scene` 打开）。
  - **空态引导（消除死胡同）**：当 `Instance == null` 时，`Hierarchy` 与 `SceneView`（当未渲染项目管线或场景为空时）均展示清晰的「新建场景」与「打开默认/已有场景」入口。

### D4. 资产浏览器双击打开 `.scene`
- `EditorWeb/src/assets.ts` 中为 `.tree-file` 行绑定 `dblclick`：当 `sceneEditing && /\.scene$/i.test(path)` 时直接向 WS 发送 `scene-asset-action`（`{ action: 'open', path }`），并与现有 `sceneRequest` 互斥防重入。
- 详情区原有的「打开场景」按钮完整保留，保证既有 `TestEditorAgentControl` 的 `assetAction("Level.scene")` 零回归。

### D5. `FixedStepClock` 单步契约与工具栏 `Play / Pause / Step`
- 在 `Scripting/Managed/FixedStepSimulation.cs` 新增 `public void RequestSingleStep()`（及只读 `PendingSingleSteps`）：
  - 当 `Paused == true` 且存在挂起单步时，`Advance(frameDeltaSeconds, onStep)` 消费 1 次单步、精确执行 1 次 `onStep`（`StepIndex + 1`、`ElapsedFixedTime + FixedDeltaSeconds`、`StepsExecuted = 1`），不累加 `frameDeltaSeconds`，执行完继续保持 `Paused == true`。
  - 当 `Paused == false` 时，`RequestSingleStep()` 不破坏正常连续推进（忽略或归零）。
- 顶部工具栏按钮行为（对齐 Unity）：
  - `运行 / 停止`：启动或停止 `EditorScenePlay`（保持与 `ED-03` 既有试玩窗口通路兼容；如暂停按钮在 Play 前已被按下，进入 Play 后首帧即暂停）。
  - `暂停`：切换 `Play.Paused` 并同步到 `GameSession.Simulation.Paused`。
  - `单步`：仅在 `Play.Busy` 时可用；若未暂停则先切入暂停态并请求单步，若已暂停则调用 `GameSession.Simulation.RequestSingleStep()` 精确推进 1 步。

### D6. 结构化 `ui-query` 矩形与测试迁移
- `ImGuiEditorShell.AgentShellSnapshot()` 暴露：
  - `toolbar_play_rect`、`toolbar_pause_rect`、`toolbar_step_rect`、`menu_file_rect`、`menu_window_rect`
  - `scene_paused`（`0/1`）、`scene_has_document`（`0/1`）、`scene_pending_confirm`（`0/1`）、`scene_save_as_open`（`0/1`）
  - 同步保留/过渡：不再依赖 `inspector_run_rect` / `inspector_stop_rect`；`Tools/check_editor_launcher.py` 改为点击 `toolbar_play_rect`（同时测试 `toolbar_pause_rect` 与 `toolbar_step_rect`）。
- `Test/GPUBackendTester/Main.cpp` 中 4 处按 `ImGui::CalcTextSize("保存")` 硬编码偏移点击 Inspector 的代码统一改为读取 `toolbar_play_rect`（从 `readings` 或 `ui-query`），彻底消除脆性耦合。

## Risks / Trade-offs

- **[Risk] 新增 12 个 `IImGui` 方法会变更绑定锁文件与审计方法数** → **Mitigation**：所有新增方法均为无业务耦合的通用 ImGui 原语，执行 `build.py --update-methods` 同步 `binding-methods.lock` 与 `bindable-audit.md`，并通过 `check_bindings.py` 与 `check_interface_encapsulation.py` 双校验。
- **[Risk] 顶部菜单栏 + 工具栏可能影响既有布局验收测试的坐标断言** → **Mitigation**：顶部 chrome 仅下移 `WorkPos.y`，不改变左右栏 25%/25% 对称比例与底部节点同页签结构；非 `ImGuiEditorShell` 测试不调用顶部栏原语，零坐标偏移；同时全量跑 `TestImGuiDockingSceneView`、`TestEditorImGuiShell`、`TestEditorAgentControl` 验证。
- **[Risk] 移除 Inspector 内的「保存/关闭/运行」按钮可能破坏既有依赖这些按钮位置的回归用例** → **Mitigation**：已在提案前全仓 grep 定位全部 4 处 `Test/GPUBackendTester/Main.cpp` 调用点与 `Tools/check_editor_launcher.py`，在同一 change 内全部迁移至 `toolbar_play_rect` 与 `File` 菜单协议，不留悬空引用。
- **[Risk] `File -> 打开场景` 列表若每帧遍历磁盘会拖慢稳态帧率** → **Mitigation**：仅在点击打开 `文件` 菜单或资产刷新回调时按需更新缓存列表，稳态帧零 I/O。
