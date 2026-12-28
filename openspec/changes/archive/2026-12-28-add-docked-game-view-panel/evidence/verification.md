# ED-04 验收记录：`add-docked-game-view-panel`

日期：2026-12-28

## 1. 交付摘要

- **C++ 中央节点双页签与等比内接显示（`IMGUIContext`）**：
  - `IMGUIContext.cpp` 新增 `kGameViewWindow = "Game"` 并停靠于中央节点与 `SceneView` 同节点页签，在 `DockBuilderFinish` 前显式写入 `centerNode->SelectedTabId = ImHashStr("#TAB", 0, ImHashStr(kSceneViewWindow))`（默认选中 `SceneView`，不依赖 `Begin` 顺序）。
  - `DrawExternalTextureInCurrentWindow(..., fitInside)` 为 `Game` 视口提供无拉伸等比内接居中显示（四周保留深色信箱背景，返回完整可用内容区尺寸供 C# 计算目标 RT），同时 `DrawSceneView` 对 `kSceneViewNavFocused` 叠加 `!io.WantTextInput` 门控；`AnswerAgentQuery` 暴露 `shell_dock_node_sceneview`、`shell_dock_node_game`、`shell_dock_tab_sceneview`、`shell_rect_game_image` 与 `shell_winrect_game`。
- **C++ 焦点窗口键盘计数（`WindowSystem`）**：
  - `Window_Impl.cpp` `WindowImpl::DispatchInput` 将 `keys_` 更新由 `else if` 改为独立 `if`，使带 `inputSink` 的编辑器主窗口同样维护低延迟键盘转换计数，失焦时自动清空，零跨模块封装破坏。
- **C# 停靠 `Game` 视口与默认内嵌试玩（`ImGuiEditorShell` / `EditorScenePlay` / `GameSession` / `Host`）**：
  - `ImGuiEditorShell.cs` 新增延迟分配离屏目标 `s_gameTarget`（`sceneId = 2`）与编辑态预览 `RenderViewport(ViewportPurpose.Game)`；`Game` 页签未选中或首帧布局收敛前跳过 GPU 分配与提交（实测 `shell_game_visible=0`、`shell_game_renders=0`、`shell_game_rt=0x0`）；顶部控制条支持 `Free` / `16:9` / `16:10` / `4:3` / `1280x720` 预设与 `模式:内嵌 / 模式:独立窗` 切换（试玩期禁改）；无文档或未注册 `ViewportPurpose.Game` 管线时展示明确提示；`窗口` 菜单新增 `Game` 开关项。
  - `EditorScenePlay.cs`、`GameSession.cs`、`Host.cs` 实现默认内嵌试玩（`DockedMode = true`，保留 `CASCADED_EDITOR_PLAY_POPUP=1` 与面板切换回独立窗模式）：点击工具栏 `运行` 自动调用 `FocusWindow("Game")` 切至并聚焦 `Game` 页签、零弹出 OS 窗、`ImGuiEditorShell.DrawGameView()` 独占内嵌试玩渲染（`Host.cs` 跳过重复渲染）、`GameSession.RouteDockedInput` 仅在 `Game` 聚焦且非文本输入态下路由主窗键盘计数并在失焦时立即安全释放、联动 `Pause` / `Step`，试玩期间同屏可见的 `SceneView` 只读观察 `SceneRuntime.Active`，停玩后完整恢复原编辑文档。
- **测试与双门禁升级**：
  - `Test/GameInputTests/EditorPlayTests.cs` 覆盖弹窗失败回滚与默认内嵌模式零弹窗启动/释放。
  - `Test/GPUBackendTester/Main.cpp` 保留 `CASCADED_EDITOR_PLAY_POPUP=1` 独立窗回归并新增内嵌 `Game` 视口试玩（0 弹出窗、自动聚焦、键盘输入到达、点击 Inspector 失焦隔离、停玩与切回 `SceneView` 隐藏恢复）。
  - `Tools/check_editor_launcher.py --interactive` 升级 Stage 1（中央节点同节点 + 默认 `SceneView`）、Stage 7a（默认内嵌 `Game` 试玩：隐藏期 0 渲染 → 自动聚焦且 0 弹出窗 → 真 `SendInput W/Space` 变换摘要与像素差分 → Pause 冻结 & Step 单步 → 点击 Inspector 失焦隔离 → Stop 恢复）及 Stage 7b（编辑态 `Game` 预览 + `16:9`/`1280x720`/`Free` 预设切换 + 独立弹窗模式冒烟）。

## 2. 构建与自动化验收结果

| 检查项 | 命令 | 结果 |
| --- | --- | --- |
| RelWithDebInfo 全量构建 | `python build.py --config RelWithDebInfo --render-fixtures` | **PASS**（0 错误，`check_bindings.py` 0 问题） |
| Debug 全量构建 | `python build.py --config Debug --render-fixtures` | **PASS**（0 错误，`check_bindings.py` 0 问题） |
| PhysicsSandbox3D 示例构建 | `python Samples/PhysicsSandbox3D/build.py` | **PASS**（0 错误） |
| 接口封装门禁（双配置） | `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-{relWithDebugInfo,debug}` | **PASS**（双配置 0 违规） |
| CoreTests（双配置） | `out/build/x64-{relWithDebugInfo,debug}/bin/CoreTests.exe` | **PASS**（双配置通过） |
| GameInputTests | `dotnet run --project Test/GameInputTests/GameInputTests.csproj` | **PASS**（含内嵌与弹窗双模式单测） |
| 日常 GPU 回归 | `python -O Tools/run_gpu_regression.py` | **PASS**（Vulkan 16/16 + D3D12 16/16） |
| 编辑器 GPU 套件（双后端 `--headless 1`） | `TestImGuiDockingSceneView`, `TestEditorImGuiShell`, `TestCefWebPanel`, `TestEditorAssetBrowser`, `TestEditorAgentControl`, `TestPhysicsSandbox3D` | **PASS**（12/12 全绿，含内嵌 `Game` 试玩与失焦隔离验证） |
| 静默门禁（RelWithDebInfo + Debug） | `python -O Tools/check_editor_launcher.py --exe out/build/x64-{relWithDebugInfo,debug}/bin/CascadedEditor.exe` | **PASS**（2D+3D 双后端全绿、`samples=25`、0 重建、0 可见窗） |
| 锁屏阻塞门禁 | `python -O Tools/check_editor_launcher.py --interactive --simulate-blocked` | **PASS**（退出码 `3`，输出 `ENVIRONMENT_BLOCKED`） |
| 真实桌面交互门禁（双后端） | `python -O Tools/check_editor_launcher.py --interactive --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --backends vulkan d3d12` | **PASS**（Vulkan + D3D12 全部 10 阶段 PASS：7a `digestChanged=True, gamePixelDiff=12.97(vk)/12.60(d3d12), popupWindows=0`；7b `PASS`；8 `0 graph errors`） |

## 3. 人工目检关键态截图确认与复审整改补闭环

已通过多模态读图核对整改后的双后端真桌面关键态高分辨率截图（`tmp/interactive-shots-{vulkan,d3d12}/{06_game_docked_before,07_game_docked_after,09_game_preset_1280x720}.png`）：
- 中央节点 `SceneView` / `Game` 双页签并存，顶部控制条（`Free / 16:9 / 16:10 / 4:3 / 1280x720`、RT 尺寸、`模式:内嵌` 字形完整无 `?`）无遮挡且试玩期正确禁灰模式切换；
- 内嵌试玩无弹出 OS 窗，真实 `SendInput` `W`/`Space` 后角色胶囊清晰前移并跳上黄色箱体，第三人称相机平滑跟随；
- 切换 `1280x720` 预设后，编辑态 `Game` 预览按 16:9 等比居中显示且左右保留对称深色信箱边框，无拉伸变形。
- **双独立复审整改闭环**：修复 `DrawGameView()` 在页签可见但内容区零尺寸（`width < 1 || height < 1`）时跳过全部离屏 GPU 绘制（`zeroSized` 路径 0 提交）；`IMGUIContext.cpp` 每帧清 `m_SceneViewContentRects` 消除隐藏态残留矩形；`check_editor_launcher.py --interactive` Stage 7a 收紧至精确校验 `scene_play_step_index == before + 1`、失焦发送 `W` 摘要零变化及重新点击 `Game` 恢复响应，Stage 7b 补全恢复 `docked` 模式与 `Window -> Console / 重置默认布局` 校验。

