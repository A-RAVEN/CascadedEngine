## Why

目前在 `CascadedEditor` 中点击「运行」会弹出一个独立的操作系统原生窗口（`C# 场景窗口`），主编辑器内没有 Unity 风格的停靠 `Game` 视口：编辑态无法直接预览游戏主相机构图，试玩态也无法在同一个工作台内边操作 `Game` 边在 `SceneView` / `Hierarchy` 观察实时变化，更无法通过原生停靠将 `SceneView` 与 `Game` 并排分屏。本 change 在 `ED-03`（Unity 风格顶部菜单、工具栏与场景生命周期）之上补齐内嵌停靠 `Game` 视口，让编辑器具备完整的 Unity 式编辑-预览-试玩一体化体验。

## What Changes

- **默认 Unity 布局新增停靠 `Game` 视口（C++ `IMGUIContext` 内部管理）**：
  - 在 `IMGUIContext::SubmitDockingFrame()` 中将 `"Game"` 窗口默认停靠到中央节点（与 `"SceneView"` 同节点页签），并显式将中央节点默认选中页签固定为 `"SceneView"`（不依赖 `Begin` 顺序）；用户可经原生 ImGui 停靠自由将 `Game` 拖出与 `SceneView` 左右分屏或拆成独立平台视口。
- **独立托管 `Game` 视口渲染目标（`sceneId = 2`）与编辑态主相机预览**：
  - `ImGuiEditorShell` 为 `Game` 视口维护独立的离屏 `DockingSceneTarget`（`sceneId = 2`，与 `SceneView` `0`、`资产浏览器` `1` 分离）。
  - 编辑态且 `Game` 页签可见（`visible == true` 且宽高 > 0）时，以 `ViewportPurpose.Game` 渲染当前文档快照；`Game` 页签被遮挡/未选中时跳过 GPU 提交（零额外渲染开销）。
  - `Game` 面板顶部提供紧凑控制条：支持宽高比/分辨率预设（`Free`、`16:9`、`16:10`、`4:3`、`1280x720`）与等比居中黑边/信箱显示、当前渲染分辨率读数，以及试玩目标切换（默认 `内嵌 Game 视口`，可选 `独立窗口`）。
- **试玩默认进入内嵌 `Game` 视口并打通焦点门控输入路由**：
  - 点击顶部工具栏 `Play` 后，默认以**内嵌模式**启动 `EditorScenePlay`（不再强制弹出独立 OS 窗口），并调用 `IImGui.FocusWindow("Game")` 自动切至并聚焦 `Game` 页签；`GameSession.Render` 直接写入 `Game` 的离屏目标。
  - 试玩期间，若 `SceneView` 同屏可见（如用户将 `Game` 拖出分屏），`SceneView` 实时观察运行中的 `SceneRuntime.Active` 快照，同时保持编辑文档不可写且在点击 `Stop` 时完整恢复试玩前状态。
  - **通用焦点门控输入路由**：在 `WindowSystem/private/Window_Impl.cpp` 中，无论窗口是否挂载 `inputSink`，只要窗口处于焦点态均更新键盘状态转换计数 `keys_`；托管侧 `GameSession` 在内嵌模式下仅当 `Game` 面板聚焦且 `!WantTextInput` 时将 `GameInput` 路由至主窗口键盘计数，一旦焦点离开 `Game` 面板（或切到文本输入/失焦）立即切回 `null` 触发既有失焦释放规则，不留卡键且与中文 IME 门控协同生效。
  - **与 `ED-03` 工具栏 `Pause / Step` 联动**：内嵌试玩时 `Pause` 冻结画面并保持最后帧显示，`Step` 推进 1 个固定步长并同步刷新 `Game` 与 `SceneView`。
- **保留独立弹窗试玩模式**：通过 `Game` 面板切换或环境变量（供既有独立窗回归用例与阶段 7 独立播放器复用），保留 `GameSession.GetPresentationWindow` 独立 OS 窗口试玩能力，确保零回归。
- **扩展结构化读数与双门禁验收**：在 `ui-query` 暴露 `shell_rect_game`、`shell_game_rt`、`shell_game_visible`、`shell_game_focused`、`scene_play_mode`（`docked`/`popup`）；升级 `Tools/check_editor_launcher.py --interactive` 在双后端真桌面闭环中验证默认内嵌 `Game` 试玩（聚焦自动切换、真实 `SendInput` `W`/`Space` 驱动角色移动与 `Game` 视口 GPU 像素变化、工具栏 `Pause`/`Step` 冻结与单步、编辑态切换 `Game` 页签预览、拖放/缩放与 `Stop` 还原）。

## Capabilities

### New Capabilities
- `editor-docked-game-view`: Unity 风格内嵌停靠 `Game` 视口（中央同节点默认页签、编辑态按需主相机预览、宽高比预设、内嵌试玩自动聚焦与焦点门控键盘输入、Pause/Step 联调及试玩期 `SceneView` 实时观察）。

### Modified Capabilities
- `editor-imgui-shell`: 默认 Unity 布局中央节点同时停靠 `SceneView` 与 `Game`（显式默认选中 `SceneView`），保持左右栏等宽（±1px）与底部 `资产浏览器`/`Console` 同节点且默认选中资产页签。
- `editor-scene-play`: 默认试玩呈现目标升级为内嵌 `Game` 视口（聚焦门控输入路由、支持 Pause/Step 与 `SceneView` 并行观察），同时保留可选独立 OS 窗口试玩模式与完整文档隔离/退出还原契约。

## Non-goals

- 不在本 change 中实现多显示器全屏运行、音频静音按钮、Stats 帧率叠层或 Game 视口内鼠标锁定（Cursor Lock / FPS 指针捕获）。
- 不实现阶段 7 独立游戏播放器可执行文件（`CascadedPlayer.exe`）与资源打包导出（独立归属阶段 7，本 change 仅保留可复用的 `GameSession` 独立窗通路）。
- 不引入任何 3D 专属相机或物理依赖到引擎 C++ 或 `ImGuiEditorShell`（所有 `Game` 视口渲染均通过维度无关的 `ViewportPurpose.Game` 委托给工程管线）。

## Impact

- **C++ 模块**：`IMGUIContext/IMGUIContext.cpp`（中央节点停靠 `"Game"` 与默认选中 `"SceneView"`、面板可见/聚焦读数）、`WindowSystem/private/Window_Impl.cpp`（焦点窗口始终更新 `keys_` 转换计数供托管焦点门控查询，零接口破坏）。
- **C# 托管层**：`Scripting/Managed/GameSession.cs`、`Scripting/Managed/Host.cs`、`Scripting/Managed/Editor/EditorScenePlay.cs`、`Scripting/Managed/Editor/EditorSceneDocument.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`。
- **测试与验收**：`Test/GPUBackendTester/Main.cpp`（同步 `TestEditorImGuiShell` / `TestEditorAgentControl` 的中央页签与内嵌/独立试玩用例）、`Tools/check_editor_launcher.py`（静默 + `--interactive` 双后端真桌面验收）。
