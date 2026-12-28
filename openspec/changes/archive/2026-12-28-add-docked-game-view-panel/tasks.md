## 1. C++ 布局与焦点输入底座（`IMGUIContext` / `WindowSystem`）

- [x] 1.1 [US1] 在 `IMGUIContext/IMGUIContext.cpp` 中定义 `kGameViewWindow = "Game"`，在 `SubmitDockingFrame()` 将 `"Game"` 停靠至中央节点与 `"SceneView"` 同节点页签，并在 `DockBuilderFinish` 前显式设置中央节点 `SelectedTabId` 为 `"SceneView"`（不依赖 `Begin` 顺序，保持左右栏对称与底栏默认选中资产页签）。
- [x] 1.2 [P] [US2] 在 `WindowSystem/private/Window_Impl.cpp` 的 `WindowImpl::DispatchInput` 中，将焦点窗口键盘转换计数 `keys_` 的更新从 `else if` 改为独立 `if`，使挂载 `inputSink` 的编辑器主窗口在聚焦且未触发文本输入时也能提供低延迟键盘计数（失焦自动清空，零接口封装破坏）。

## 2. 内嵌 `Game` 视口渲染、宽高比预设与试玩模式切换（C# 托管层）

- [x] 2.1 [US1] 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs` 新增独立离屏目标 `s_gameTarget`（`sceneId = 2`）与编辑态预览 `RenderViewport(ViewportPurpose.Game)`：
  - 绘制 `Game` 面板及其紧凑顶部控制条（宽高比/分辨率预设 `Free`、`16:9`、`16:10`、`4:3`、`1280x720`，当前分辨率读数，及 `内嵌 / 独立窗` 试玩目标切换，试玩期禁改）；
  - 仅在 `Game` 页签可见且宽高 > 0 时渲染并按预设等比内接居中显示，隐藏时零 GPU 提交；无文档或未注册 `ViewportPurpose.Game` 管线时展示明确提示且不崩溃。
- [x] 2.2 [US2] 在 `Scripting/Managed/Editor/EditorScenePlay.cs`、`Scripting/Managed/GameSession.cs` 与 `Scripting/Managed/Host.cs` 实现默认内嵌试玩通路（`DockedMode = true`，保留 `CASCADED_EDITOR_PLAY_POPUP=1` 与面板切换回独立 OS 窗口）：
  - 点击顶部工具栏 Play 启动内嵌试玩并调用 `IImGui.FocusWindow("Game")` 自动切至并聚焦 `Game` 页签；
  - `Host.cs` 与 `ImGuiEditorShell.DrawGameView()` 保持单一渲染所有权（内嵌模式直接渲染进 `s_gameTarget`，零弹出 OS 窗、零重复提交）；
  - 实现 `GameSession.RouteDockedInput(hostWindow, allowInput)`：仅当 `Game` 视口聚焦且非文本输入态时接入主窗键盘计数，焦点离开 `Game` 立即切回 `null` 触发失焦释放；
  - 联动工具栏 `Pause` / `Step`，且试玩期间可见的 `SceneView` 实时显示 `SceneRuntime.Active` 只读快照，停止后完整恢复原编辑文档与脏标记。
- [x] 2.3 [US1] [US2] 在 `ImGuiEditorShell` 读数与 `AgentShellSnapshot()` 暴露 `shell_window_game`、`shell_rect_game`、`shell_game_rt`、`shell_game_visible`、`shell_game_focused`、`scene_play_mode`，同步更新 `窗口 (Window)` 菜单加入 `Game` 面板开关项。

## 3. 回归适配、真桌面双门禁验收与构建验证

- [x] 3.1 [US1] [US2] 适配 `Test/GPUBackendTester/Main.cpp`：确保 `TestEditorImGuiShell` 验证中央节点 `SceneView` 默认选中且左右对称，为既有依赖独立 OS 试玩窗的 `TestEditorAgentControl` 子段设置 `CASCADED_EDITOR_PLAY_POPUP=1` 并补齐内嵌 `Game` 视口试玩与失焦隔离验证，双后端全绿。
- [x] 3.2 [US1] [US2] 升级 `Tools/check_editor_launcher.py`：在双后端 `--interactive` 真桌面门禁中验证默认内嵌 `Game` 试玩闭环（点击 `toolbar_play_rect` → 自动聚焦 `Game` 且 0 弹出窗 → `SendInput` `W`/`Space` 驱动 `scene_play_transforms_digest` 与 `Game` 视口像素显著变化 → `Pause` 冻结与 `Step` 单步 → 切出焦点按键隔离 → `Stop` 还原），并保留独立窗模式冒烟，且人工目检全部关键态截图。
- [x] 3.3 运行全量编译与回归验证：执行 `python -B build.py --config RelWithDebInfo --render-fixtures`、`python -B build.py --config Debug --render-fixtures` 与 `python -B Samples/PhysicsSandbox3D/build.py`（或等价 `build.bat`），若失败则分析并修复直到 `BUILD SUCCESSFUL`，并跑通 `CoreTests`、`GameInputTests`、`check_interface_encapsulation.py`、`run_gpu_regression.py` 及双配置双门禁 `check_editor_launcher.py`，在 `evidence/verification.md` 记录完整实测结果。
