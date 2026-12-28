## 1. 通用 `IImGui` 菜单与工具栏原语（C++ / CodeGen）

- [ ] 1.1 [US1] 在 `IMGUIContext/header/IMGUIContext/IImGui.h` 新增纯通用原语：`BeginMainMenuBar` / `EndMainMenuBar`、`BeginMenu` / `EndMenu`、`MenuItem`、`Separator`、`BeginDisabled` / `EndDisabled`、`BeginTopBar` / `EndTopBar`、`FocusWindow`、`RequestResetDockLayout`（零 docking 节点 ID 或业务类型泄露）。
- [ ] 1.2 [US1] 在 `IMGUIContext/IMGUIContext.cpp` 与 `IMGUIContext/header/IMGUIContext/IMGUIContext.h` 实现上述转发与 `BeginViewportSideBar` 顶部工具栏预留（`SubmitDockingFrame()` 与顶部 chrome 无重叠，保持非编辑器测试零偏移及左右栏 25%/25% 对称）。
- [ ] 1.3 [US1] 更新 `bindable-audit.md` 并运行 `python -B build.py --config RelWithDebInfo --update-methods`，通过 `check_bindings.py` 与 `check_interface_encapsulation.py`（0 违规、0 审计问题）。

## 2. 固定步长时钟单步能力（C# 引擎通用层）

- [ ] 2.1 [P] [US2] 在 `Scripting/Managed/FixedStepSimulation.cs` 为 `FixedStepClock` 新增 `RequestSingleStep()` 与 `PendingSingleSteps`，确保 `Paused == true` 时单帧精确推进 1 步后恢复冻结、`Reset()` 清零挂起单步，并在 `Test/GameInputTests` 补齐正/反例单测。

## 3. Unity 风格顶部菜单栏、Play/Pause/Step 工具栏与场景生命周期（C# 编辑器 + Web 前端）

- [ ] 3.1 [US1] 重构 `Scripting/Managed/Editor/EditorSceneDocument.cs`：
  - 新增 `NewScene(contentRoot)`、`SaveAs(contentRoot, relativePath)`（拒绝越界与非 `.scene` 路径）、按需缓存的工程 `.scene` 列表枚举；
  - 将「保存 / 关闭 / 运行 / 停止」移出 `DrawInspector`，保留纯对象/资产检查器与顶部场景名+`*` 读数；
  - 统一 `pendingAction`（New/Open/Close）全局确认弹窗（不依赖 Inspector 是否打开），以及未命名场景首次保存时的另存为路径输入弹窗；
  - 为 `Hierarchy` 与 `SceneView` 空态添加直观的「新建场景」/「打开场景」引导按钮。
- [ ] 3.2 [US2] 扩展 `Scripting/Managed/Editor/EditorScenePlay.cs` 与 `Scripting/Managed/GameSession.cs` 支持 `Paused` 同步与 `RequestSingleStep()`，支持试玩前预置暂停态及停玩时自动复位。
- [ ] 3.3 [US1] [US2] 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 绘制顶部主菜单栏（`文件`：`新建场景`/`打开场景`子菜单/`保存`/`另存为`/`关闭场景`；`窗口`：五面板显隐勾选与`重置默认布局`）与顶部居中工具栏（`运行/停止`、`暂停`、`单步`），在 `AgentShellSnapshot()` 与读数块暴露 `toolbar_play_rect`、`toolbar_pause_rect`、`toolbar_step_rect`、`menu_file_rect`、`menu_window_rect`、`scene_paused`、`scene_has_document`、`scene_pending_confirm`。
- [ ] 3.4 [P] [US3] 在 `EditorWeb/src/assets.ts` 为 `.scene` 文件行增加 `dblclick` 直接触发 `scene-asset-action: open`（保留详情区原有「打开场景」按钮兼容既有脚本）。

## 4. 测试迁移、双门禁验收与构建验证

- [ ] 4.1 [US1] [US2] 迁移 `Test/GPUBackendTester/Main.cpp` 中 4 处按 `"保存"` 文本宽度硬编码偏移点击 Inspector 的逻辑，改用 `toolbar_play_rect` / 菜单动作；确认 `TestImGuiDockingSceneView`、`TestEditorImGuiShell`、`TestEditorAgentControl --headless 1`（双后端）全部通过。
- [ ] 4.2 [US1] [US2] [US3] 更新 `Tools/check_editor_launcher.py`：在纯净静默门禁与双后端 `--interactive` 真桌面门禁中验证顶部工具栏 `Play / Pause / Step / Stop`、文件菜单关闭再打开与资产浏览器双击 `.scene` 打开，且人工目检关键态截图确认布局无遮挡、空态可恢复。
- [ ] 4.3 运行全量编译与回归验证：执行 `python -B build.py --config RelWithDebInfo --render-fixtures`、`python -B build.py --config Debug --render-fixtures` 与 `python -B Samples/PhysicsSandbox3D/build.py`（或等价 `build.bat`），若失败则分析并修复直到 `BUILD SUCCESSFUL`，并跑通 `CoreTests`、`GameInputTests`、`check_interface_encapsulation.py`、`run_gpu_regression.py` 及双配置双门禁 `check_editor_launcher.py`，在 `evidence/verification.md` 记录完整实测结果。
