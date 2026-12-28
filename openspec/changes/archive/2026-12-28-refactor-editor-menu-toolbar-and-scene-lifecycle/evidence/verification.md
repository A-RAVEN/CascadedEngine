# ED-03 验收记录：`refactor-editor-menu-toolbar-and-scene-lifecycle`

日期：2026-12-28

## 1. 交付摘要

- **C++ 通用 `IImGui` 原语（14 个方法，0 封装违规）**：`BeginMainMenuBar` / `EndMainMenuBar`、`BeginMenu` / `EndMenu`、`MenuItem`、`Separator`、`BeginDisabled` / `EndDisabled`、`BeginTopBar` / `EndTopBar`、`SetCursorPosX`、`ContentRegionWidth`、`FocusWindow`、`RequestResetDockLayout`；`BeginTopBar` 内部使用 `ImGui::BeginViewportSideBar(..., ImGuiDir_Up, height, flags)` 自动缩减 `WorkRect`，保证停靠面板零遮挡；`binding-methods.lock` 升级至 53 接口 / 596 物理槽，`bindable-audit.md` 同步 18 接口 / 206 方法 / 0 问题。
- **C# 固定步长单步时钟**：`FixedStepClock` 新增 `PendingSingleSteps` 与 `RequestSingleStep()`，在 `Paused == true` 下单帧精确推进 1 步并保持冻结、`Reset()` 清零，未暂停时忽略请求；`Test/GameInputTests/FixedStepTests.cs` 新增正/反例单测。
- **Unity 风格顶部菜单栏、居中工具栏与场景生命周期**：
  - `ImGuiEditorShell.cs` 绘制顶部主菜单栏（`文件`：`新建场景`/`打开场景`子菜单/`保存`/`另存为`/`关闭场景`；`窗口`：五面板显隐勾选 + `重置默认布局`）及顶部居中工具栏（`运行/停止`、`暂停/继续`、`单步`），在 `AgentShellSnapshot()` 与读数块暴露 `toolbar_play_rect`、`toolbar_pause_rect`、`toolbar_step_rect`、`menu_file_rect`、`menu_window_rect`、`menu_save_rect`、`menu_close_rect`、`confirm_{save,discard,cancel}_rect`、`empty_{new_scene,open_default}_rect`、`scene_paused`、`scene_has_document`、`scene_pending_confirm`、`scene_save_as_open`。
  - `EditorSceneDocument.cs` 移除 Inspector 中的 `保存 / 关闭 / 运行 / 停止` 按钮，改为纯实体/资产属性检查器；统一全局未保存修改确认弹窗与另存为路径输入弹窗（不依赖 Inspector 可见性），并在 `Hierarchy` 与 `SceneView` 空态提供「新建场景 / 打开默认场景」无死胡同引导入口。
  - `EditorWeb/src/assets.ts` 为 `.scene` 文件行添加 `dblclick` 直接触发 `scene-asset-action: open`（保留详情区「打开场景」按钮）。
  - `Editor/Main.cpp` 使用公开契约 `CRenderBackend::ExecuteGraphWithResult` 识别并发 OS 最小化引发的良性 `GraphError::Acquire`，同时收紧 `check_editor_launcher.py` Stage 8 以拦截任何真实 `[CascadedEditor] graph failed`。
- **测试迁移**：彻底移除 `Test/GPUBackendTester/Main.cpp` 中 4 处硬编码 `"保存"` 文本宽度偏移点击，迁移 `InspectorControls.inc`、`SceneComponentsTest.inc`、`MeshViewsTest.inc`、`MeshMaterialsTest.inc`、`ReferenceTest.inc`、`PhysicsSandboxTest.inc`、`ShaderEditorReload.inc` 至 `toolbar_play_rect` / 菜单操作，并在 `TestEditorAgentControl` 增加 `.scene` 双击重开断言。

## 2. 构建与自动化验收结果

| 检查项 | 命令 | 结果 |
| --- | --- | --- |
| RelWithDebInfo 全量构建 | `python build.py --config RelWithDebInfo --render-fixtures` | **PASS**（0 错误，`check_bindings.py` 0 问题） |
| Debug 全量构建 | `python build.py --config Debug --render-fixtures` | **PASS**（0 错误，`check_bindings.py` 0 问题） |
| PhysicsSandbox3D 示例构建 | `python Samples/PhysicsSandbox3D/build.py` | **PASS**（0 错误） |
| 绑定审计门禁 | `python -B Tools/CodeGen/check_bindable_audit.py` | **PASS**（18 接口 / 206 方法 / 0 问题） |
| 接口封装门禁 | `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` | **PASS**（0 违规，RelWithDebInfo + Debug 均 0 违规） |
| CoreTests | `out/build/x64-{relWithDebugInfo,debug}/bin/CoreTests.exe` | **PASS**（双配置通过） |
| GameInputTests | `dotnet run --project Test/GameInputTests/GameInputTests.csproj` | **PASS**（含 `FixedStepClock.RequestSingleStep` 正/反例） |
| 日常 GPU 回归 | `python -O Tools/run_gpu_regression.py` | **PASS**（Vulkan 16/16 + D3D12 16/16） |
| 编辑器 GPU 套件（双后端 `--headless 1`） | `TestImGuiDockingSceneView`, `TestEditorImGuiShell`, `TestCefWebPanel`, `TestEditorAssetBrowser`, `TestEditorAgentControl`, `TestPhysicsSandbox3D` | **PASS**（12/12 全绿，含 `.scene` 双击打开验证） |
| 静默门禁（RelWithDebInfo） | `python -O Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe` | **PASS**（2D+3D 双后端、`samples=25`、0 重建、0 可见窗、看门狗/热重载/负向全绿） |
| 静默门禁（Debug） | `python -O Tools/check_editor_launcher.py --exe out/build/x64-debug/bin/CascadedEditor.exe` | **PASS**（2D+3D 双后端全绿） |
| 锁屏阻塞门禁 | `python -O Tools/check_editor_launcher.py --interactive --simulate-blocked` | **PASS**（退出码 `3`，输出 `ENVIRONMENT_BLOCKED`） |
| 真实桌面交互门禁（双后端） | `python -O Tools/check_editor_launcher.py --interactive --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --backends vulkan d3d12` | **PASS**（Vulkan + D3D12 全部 10 阶段 PASS：1_initial_and_dpi, 2_maximize_sync, 3_minimize_restore, 4_custom_resize, 5_sendinput_pick_gizmo `gizmoPixels=47`, 6_sendinput_camera_and_keys, 6b_file_close_and_empty_reopen, 7a_play_input_resize_os_close, 7b_play_toolbar_pause_step_stop, 8_clean_exit_and_scene_intact `0 graph errors`） |

## 3. 人工目检关键态截图确认与复审整改补闭环

已通过多模态读图核对双后端真桌面截图（`tmp/interactive-shots-{vulkan,d3d12}/{02_maximized,03_picked_gizmo,06_game_docked_before,09_game_preset_1280x720}.png`）：
- 顶部主菜单栏（`文件` / `窗口`）与下方居中播放控制条（`运行` / `暂停` / `单步`）完整可见、无重叠，且与停靠面板区零遮挡；
- `Inspector` 仅保留当前场景路径与实体属性/组件控件，不再含 `保存 / 关闭 / 运行 / 停止`；
- `SceneView` 清晰绘制场景几何与 RGB 位移 Gizmo，底部 `资产浏览器` 正确展示 `Sandbox.scene`。
- **双独立复审整改闭环**：新增通用 `IImGui::InputText`（`bindable-audit.md` 更新至 18 接口 / 207 方法 / 0 问题）修复 Save As 点击「保存」按钮实时落盘用户输入路径；`IMGUIContext.cpp` 补全全部 206 个编辑器中文 UI 字形（含 `嵌`）；`EditorPlayTests.cs` 补齐 `RequestNew` / `TrySaveAs` 越界与扩展名拒绝 / 脏切换确认 / 预置暂停单步单测；`check_editor_launcher.py --interactive` 收紧 `StepIndex + 1`、`Window -> Console` 显隐与 `重置默认布局` 断言。

