# editor-docked-game-view Specification

## Purpose

定义 ImGui 编辑器壳中与 `SceneView` 停靠于同一中央节点页签的维度无关 `Game` 视口（`sceneId = 2`），覆盖编辑态按需主相机预览、宽高比/分辨率预设与居中信箱显示、默认内嵌试玩自动聚焦与焦点门控键盘输入路由、以及可选独立 OS 窗口试玩模式。

## Requirements

### Requirement: 内嵌停靠 `Game` 视口与按需编辑态预览

ImGui 编辑器壳 MUST 提供维度无关的停靠 `Game` 视口（`sceneId = 2`），默认由 C++ `IMGUIContext` 停靠在中央节点与 `SceneView` 同节点页签且显式默认选中 `SceneView`；用户 MUST 可通过原生 ImGui 停靠将 `Game` 拖出与 `SceneView` 分屏并排或浮动。编辑态下，`Game` 页签可见时 MUST 通过工程注册的 `ViewportPurpose.Game` 管线预览当前编辑文档（无文档或未注册管线时展示显式提示且不崩溃）；`Game` 页签未选中或尺寸为零时 MUST 跳过离屏绘制（零冗余 GPU 提交）。`Game` 视口顶部 MUST 提供宽高比/分辨率预设切换（至少包含 `Free`、`16:9`、`4:3`、`1280x720`）并按等比内接居中显示。

#### Scenario: 编辑态切换至 `Game` 页签预览与宽高比切换

- **WHEN** 在装入 3D 物理沙盒工程的编辑器启动后，先验证默认选中 `SceneView` 且 `shell_game_visible=0`，再点击 `Game` 页签并切换预设从 `Free` 到 `16:9` 与 `1280x720`
- **THEN** 启动默认帧 `Game` 未执行冗余渲染；切到 `Game` 后 `shell_game_visible=1`、画面显示游戏主相机渲染的非空白 3D 场景且随预设按等比居中显示；切回 `SceneView` 后 `shell_game_visible=0`

#### Scenario: 将 `Game` 与 `SceneView` 并排停靠

- **WHEN** 用户将 `Game` 页签拖至中央节点右侧拆分为并排停靠并在 `SceneView` 中编辑实体位置
- **THEN** `SceneView` 与 `Game` 同屏可见且各自按自身内容区渲染，`Game` 实时反映编辑后的实体位置

### Requirement: 默认内嵌 `Game` 试玩、自动聚焦与焦点门控输入

点击顶部工具栏「运行」时，默认模式（`scene_play_mode=docked`）MUST 在内嵌 `Game` 视口中运行试玩会话而不强制弹出独立操作系统窗口，并自动将焦点切至 `Game` 视口（`shell_game_visible=1`、`shell_game_focused=1`）。内嵌试玩期间，键盘玩法输入 MUST 仅在 `Game` 视口聚焦且编辑器非文本输入态时路由至 `GameInput`（兼容中文 Windows IME 自动禁用）；当焦点离开 `Game` 视口或主窗失焦时 MUST 立即释放已按下的玩法按键。同时，试玩期间同屏可见的 `SceneView` MUST 实时显示运行中的试玩场景且保持编辑只读，退出试玩后完整恢复试玩前编辑文档。

#### Scenario: 内嵌试玩自动聚焦并响应真实键盘输入

- **WHEN** 在真实桌面下点击顶部工具栏 `toolbar_play_rect` 启动试玩，不弹出独立 OS 窗口，随后直接通过 `SendInput` 发送 `W` 与 `Space`
- **THEN** `Game` 页签自动激活聚焦，`scene_play=1`、`scene_play_mode=docked`、`scene_play_transforms_digest` 变化且 `Game` 视口 GPU 截屏像素发生可见位移；随后点击工具栏 `Pause` 冻结画面、`Step` 推进单步位移、`Stop` 后 `scene_play=0` 并恢复试玩前编辑文档

#### Scenario: 焦点离开 `Game` 视口时隔离并释放玩法输入

- **WHEN** 内嵌试玩进行中，用户点击 `SceneView` 或 `Inspector` 使 `Game` 视口失去焦点后再发送 `W`/`Space`
- **THEN** `shell_game_focused=0`，已按住的按键立即释放且后续按键不再驱动试玩角色，重新点击 `Game` 视口后恢复响应
