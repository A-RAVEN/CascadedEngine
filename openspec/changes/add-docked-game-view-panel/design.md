## Context

完成 `ED-03` 后，编辑器已经具备 Unity 风格的顶部 `File/Window` 菜单、居中 `Play / Pause / Step` 工具栏和无死胡同场景生命周期，但点击 `Play` 仍然弹出一个独立的操作系统原生窗口（`C# 场景窗口`）：
- 编辑态无法在主窗口里直接看到游戏主相机的真实构图（只能看自由观察的 `SceneView`）。
- 试玩态弹出的独立窗遮挡编辑器，无法像 Unity 那样将 `SceneView` 与 `Game` 视口左右分屏、一边操作玩法一边在 `SceneView` 中实时观察碰撞/角色/刚体运动或同步查看 `Hierarchy`。
- 同时，阶段 7 独立游戏播放器（`CascadedPlayer`）和部分既有独立窗回归用例仍需要复用 `GameSession` 的原生独立窗口能力，因此不能暴力删掉 `GameSession.GetPresentationWindow`，而应让内嵌停靠 `Game` 视口成为编辑器默认试玩呈现目标，并将独立窗口保留为可选模式。

本设计严格保持维度无关（2D/3D 共用 `ViewportPurpose.Game`）、不向 C# 暴露任何 docking 节点 API、不破坏模块封装。

## Goals / Non-Goals

**Goals:**
- 在 C++ `IMGUIContext` 默认 Unity 布局中将 `"Game"` 停靠在中央节点与 `"SceneView"` 同节点页签（显式设置默认选中 `"SceneView"`），支持用户原生拖出左右分屏或浮动平台视口，保持左右栏对称（±1px）与底栏资产/Console 结构不变。
- 为 `Game` 视口建立独立离屏 `DockingSceneTarget`（`sceneId = 2`），编辑态按需（仅页签可见时）以 `ViewportPurpose.Game` 预览主相机画面，页签隐藏时零 GPU 提交；内置宽高比/分辨率预设条（`Free`、`16:9`、`16:10`、`4:3`、`1280x720`）和 `内嵌 / 独立窗` 试玩目标切换。
- 点击工具栏 `Play` 默认进入内嵌 `Game` 试玩并自动调用 `FocusWindow("Game")` 切到并聚焦 `Game` 页签；通过焦点门控的通用键盘输入路由让 `W/A/S/D/Space` 直接驱动内嵌试玩（协同中文 IME 门控，离开 `Game` 焦点立即安全释放按键）；联动 `Pause` / `Step`，且试玩期间 `SceneView` 同屏可见时实时渲染运行中场景、停止后完整恢复原编辑文档。
- 保留独立 OS 窗口试玩模式（可选切换 + 供 `TestEditorAgentControl` 旧独立窗用例与未来阶段 7 复用），确保全量回归零破坏。

**Non-Goals:**
- 不实现鼠标指针锁定（FPS Cursor Lock）、多显示器全屏运行、音频静音控制或帧率统计悬浮层。
- 不实现阶段 7 独立播放器可执行程序或导出工具。
- 不在引擎 C++ 或 `ImGuiEditorShell` 中硬编码任何 3D 相机或物理概念。

## Decisions

### D1. 中央节点双页签布局（C++ `IMGUIContext` 独有所有权）
- 在 `IMGUIContext.cpp` 中定义 `kGameViewWindow = "Game"`：
  - `SubmitDockingFrame()` 在 `DockBuilderDockWindow(kSceneViewWindow, center)` 之后追加 `DockBuilderDockWindow(kGameViewWindow, center)`。
  - 在 `DockBuilderFinish` 前显式设置中央节点 `centerNode->SelectedTabId = ImHashStr("#TAB", 0, ImHashStr(kSceneViewWindow))`（与底栏显式选中资产页签的既有机制完全同构，不依赖 `Begin` 顺序）。
  - `kSceneView2Window` 仍停靠于 `sceneView2Right`，在未绘制时自动隐藏，不破坏双 `SceneView` 既有回归。
  - 读数侧通过 `ImGuiEditorShell` 与 `AgentShellSnapshot()` 暴露 `shell_window_game`、`shell_rect_game`、`shell_game_rt`、`shell_game_visible`、`shell_game_focused`、`scene_play_mode`。

### D2. 独立 `Game` 离屏渲染目标与宽高比预设（`sceneId = 2`）
- `ImGuiEditorShell` 新增第二个 `DockingSceneTarget` 实例 `s_gameTarget`（`GameViewSceneId = 2`）及独立预览 `RenderViewport(ViewportPurpose.Game)` `s_gamePreview`（编辑态用；试玩态直接使用 `Document.Play.Session.Viewport`）。
- 渲染尺寸计算遵循所选预设：
  - `Free`：1:1 匹配 `Game` 内容区可用宽高（下限 1x1）。
  - 比例预设（`16:9` / `16:10` / `4:3`）：按可用内容区等比内接（fit-inside），在内容区内居中显示（四周保留深色信箱背景，无拉伸变形）。
  - 固定分辨率预设（`1280x720`）：离屏 RT 固定为 `1280x720`，显示时按比例内接缩放进内容区。
- **隐藏即零开销**：当 `!s_lastGameRect.visible || width < 1 || height < 1` 时：
  - 编辑态跳过 `s_gamePreview.Draw`，零 GPU 提交；
  - 试玩态物理/逻辑仍正常推进（除非暂停），仅跳过零尺寸离屏绘制避免无效 RT 重建。
- **试玩期 `SceneView` 同步观察**：
  - 当 `Document.Play.Busy == true` 且 `SceneView` 可见（例如用户将 `Game` 拖到右侧分屏），`SceneView` 的 `Snapshot()` 读取 `SceneRuntime.Active?.Snapshot()`，实时呈现试玩世界的变化；`onSelect` / `onTransformEdit` 仍为 `null`（只读观察，不污染编辑文档），且点击 `Stop` 后立即无缝切回 `Document.Instance` 的试玩前快照。

### D3. 内嵌 `Game` 试玩的焦点门控输入路由（零封装破坏）
- 审视现有输入链（`WindowSystem/private/Window_Impl.cpp:82-95`）：
  - 当前 `WindowImpl::DispatchInput` 在 `if (inputSink)` 分支执行后走了 `else if` 才更新 `keys_[event.physicalKey]`，因此带 `IMGUIContext` `inputSink` 的编辑器主窗口从未维护 `keys_` 转换计数。
- **洁净通用改动（1 行逻辑调整，零新跨模块接口）**：
  - 在 `WindowImpl::DispatchInput` 中，将 `keys_` 更新从 `else if` 改为独立 `if`（当 `inputFocused_ && event.source == InputSource::Keyboard && event.kind == InputKind::Key && event.physicalKey >= 0 && event.physicalKey <= GLFW_KEY_LAST && event.action != GLFW_REPEAT` 时始终更新 `keys_`；失焦时已有 `for (auto& key : keys_) key.Set(false)` 复位）。
  - 在 `GameSession` 中新增 `RouteDockedInput(IWindow hostWindow, bool allowInput)`：
    - 当内嵌试玩激活、且 `Game` 视口处于聚焦态（`(s_lastGameRect.navFlags & kSceneViewNavFocused) != 0` 且 `s_lastGameRect.visible`）且主窗口未处于文本输入（`!WantTextInput`，`IMGUIContext` 已保证此时中文 IME 关闭）时，调用 `input.RouteTo(hostWindow.GetKeyTransitionCount)`。
    - 只要焦点离开 `Game` 视口（用户点向 `SceneView`、`Hierarchy`、`Inspector`、`Console`、`资产浏览器` 或主窗失焦），立即调用 `input.RouteTo(null, previousTargetAlive: true)`，复用 `GameInput` 既有失焦释放逻辑，保证零卡键、零串扰。
  - **中文 IME 协同**：因为 `Game` 视口聚焦时 `ImGui::GetIO().WantTextInput == false` 且 `OwnsComposition == false`，`WindowImpl::SyncImeState()` 自动保持 IME 关闭，`W/A/S/D/Space` 在中文 Windows 桌面同样 100% 稳定到达 `GameInput`！

### D4. 停靠试玩 vs 独立弹窗试玩模式切换
- `EditorScenePlay` 新增 `bool DockedMode { get; set; } = true`（若设置环境变量 `CASCADED_EDITOR_PLAY_POPUP=1` 则默认 `false`，便于既有独立窗测试或用户显式偏好）：
  - `DockedMode == true`：`EditorScenePlay.Advance` 不调用 `Session.GetPresentationWindow`，而是把 `Session` 绑定到 `ImGuiEditorShell` 的 `s_gameTarget` 离屏目标；进入试玩首帧通过 `IImGui.FocusWindow("Game")` 自动切至并聚焦 `Game` 页签；`Host.cs` 的游戏渲染步骤在内嵌模式下由 `ImGuiEditorShell.DrawGameView()` 驱动（确保同一帧内先渲染 `s_gameTarget` 再由 ImGui 采样，与 `SceneView` 跨图顺序严格一致，零双重提交）。
  - `DockedMode == false`：100% 沿用既有 `GameSession.GetPresentationWindow` 独立 OS 窗口通路，确保阶段 7 复用路径与独立窗回归零退化。
  - 试玩进行中禁止切换 `Docked / Popup` 模式（经 `BeginDisabled(Play.Busy)` 明确禁灰）。

### D5. 既有回归与双门禁验收策略
- `TestEditorImGuiShell`：中央节点多出同节点 `Game` 页签，默认仍选中 `SceneView`（`SceneView` 矩形与可见性完全不变），左右栏对称与底栏 `asset==console` 断言零破坏。
- `TestEditorAgentControl`：已有独立试玩窗断言在需要独立 OS 窗口（`FindInputTestGameWindow()`）的子用例中显式设 `CASCADED_EDITOR_PLAY_POPUP=1`，同时新增内嵌 `Game` 视口试玩与聚焦隔离断言。
- `Tools/check_editor_launcher.py --interactive`：升级 Stage 7 验证**默认内嵌 `Game` 视口**（点击顶部 `toolbar_play_rect` → 自动聚焦 `Game` 页签且无多余弹出 OS 窗 → GPU 截屏确认非白/非黑 → 真 `SendInput` `W`/`Space` 验证 `scene_play_transforms_digest` 与 `Game` 裁剪区像素均显著变化 → 测试 `toolbar_pause_rect` 冻结与 `toolbar_step_rect` 单步推进 → 点击 `SceneView` 失焦验证按键不再驱动角色 → 点击 `toolbar_play_rect` 停止并恢复编辑文档），并保留独立窗冒烟验证。

## Risks / Trade-offs

- **[Risk] 试玩渲染顺序若同时在 `Host.Tick` 和 `ImGuiEditorShell.DrawGameView` 执行会导致一帧重复渲染或纹理竞态** → **Mitigation**：明确单一渲染所有权——`DockedMode == true` 时 `Host.cs` 跳过 `session.Render(backend, surface, null)`，由 `ImGuiEditorShell.DrawGameView()` 在 ImGui 提交纹理前同步渲染到 `s_gameTarget`，并确保 `RenderViewport` 跨图同步正确；`DockedMode == false` 时仍由 `Host.cs` 渲染到独立窗口交换链。
- **[Risk] 试玩期间用户把 `Game` 页签拖出成独立 ImGui 平台视口时，窗口失焦或尺寸突变为 0** → **Mitigation**：复用 `ED-01` 零尺寸保护（`targetWidth <= 0 || targetHeight <= 0` 时跳过离屏绘制、不销毁会话），且 `SceneViewRect.navFlags` 的聚焦位由 ImGui `IsWindowFocused(RootAndChildWindows)` 提供，跨平台视口仍能准确感知焦点。
- **[Risk] 编辑态下切到 `Game` 页签预览空场景或未注册 `ViewportPurpose.Game` 管线的工程（如 `Samples/Empty`）** → **Mitigation**：无文档时显示清晰文本提示（「当前未打开场景」）；未注册 `ViewportPurpose.Game` 管线时清为深色背景并展示显式提示，零崩溃、零白屏。
