# Proposal: editor-imgui-shell

## Why

ImGui 编辑器路线的零件已全部验证并归档（C# 绑定、docking+SceneView 跨图、多原生窗口、网页嵌 ImGui、资产浏览器移植），但只活在测试夹具窗口里——用户实测三连翻车（鼠标被注入接管、重帧循环饿死消息泵「未响应」、测试壳不是产品）。本批把 ImGui 壳做成**真编辑器**。

经五面对抗审查（20 claim，9 blocking）修正的关键事实：① **编辑器路径没有 ImGui 的 C++ 帧宿主**——IMGUIContext 的 Initialize/UpdateIMGUI/Draw 只在测试函数里被调，编辑器（EditorService.Tick）不碰它，本批的核心集成活就是把帧宿主接进编辑器路径；② 现生产编辑器的 scene view 本来就是占位三角（EditorSceneView 渲三红顶点三角+绿清屏 (0,0.5,0)），ImGui 壳渲同款内容即持平；③ SHELL=off 时检查器（index.html）对象列表必为空（RegisterObject 只在建壳时调）——检查器连带命令协议另立批，本批不做。

## What Changes

- **C++ 帧宿主进编辑器路径**（核心）：编辑器载体（现 GPUBackendTester 编辑器模式）在 `CASCADED_EDITOR_UI=imgui` 时初始化 IMGUIContext 并每帧驱动门控 docking 帧循环（NewFrame→dockspace→OnFrame→Render→PrepareDrawData→Draw→Present），OnFrame 回调给 C# 壳。这是本批最大新增（原设计误称「IMGUIContext 无需改」）。
- **门控** `CASCADED_EDITOR_UI`（`webview` 默认 / `imgui`）+ `CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL`（默认 **30**，沿用既有 `CaptureIntervalTicks=30` 出处），两键进 CSharpHost README 配置表 + 全部环境清理守卫。UI=imgui ⇒ EditorService 仅后端（SHELL=off）+ 启 ImGui 壳；webview（默认）零回归（含负控：UI 未设 ⇒ ImGui 壳未创建）。
- **ImGuiEditorShell**（C#，IImGuiUI 实现坐 OnFrame）：**SceneView**（id=0，渲占位三角进外部纹理，DockingSceneTarget 路径——非 EditorSceneView 的窗口+Present 路径，复用的是渲染内容不是那条路径）+ **资产浏览器**（id=1，复用 AssetBrowserProbe 加载 assets.html）+ Hierarchy/Console 占位窗。
- **交互帧节奏**：SceneView 每帧渲；网页面板捕获默认每 30 帧（有出处）+ 输入后立即补（记输入帧号读数）；异步等待不阻塞帧循环；消息泵不被饿死（**IsHungAppWindow==0** 判据，非测试循环自证）。
- **真实鼠标 + 拖出原生窗口**：真实鼠标可点资产树（完整转发链）；拖出原生窗口（程序摆位已验证、**用户拖拽本批首验**，红态：拖拽不生成平台视口判红）。
- **可测**：新用例 `TestEditorImGuiShell` 注册进 --list/分派/testing.md/回归清单；新壳有读数通道（五窗存在/内容区/捕获计数/平台视口/泵计数）；交互截图 present 给用户。
- **后置**：检查器面板（需对象登记+命令协议接线，SHELL=off 时它必空壳）、命令协议（set-title/set-size/undo）、真场景框架、真 Hierarchy、默认 UI 翻转、独立编辑器 exe、键盘/IME、GraphicsCapture、零拷贝。

## Capabilities

### New Capabilities
- `editor-imgui-shell`: ImGui docking 壳作为生产编辑器——C++ 帧宿主进编辑器路径、门控选用、SceneView 场景渲染（外部纹理跨图）、资产浏览器网页面板、面板节奏捕获（默认 30 帧有出处）、真实鼠标、拖出原生窗口（用户拖拽首验）、消息泵不饿死（IsHungAppWindow 判据）；EditorService 仅后端供数，WebView2 壳默认零回归。

### Modified Capabilities
- `editor-window-panel`: Scene view 要求从「无条件左侧视口+捕获目标+backbuffer 读回」改为 `webview`（默认）路径；新增 imgui 路径（SceneView 外部纹理跨图，无窗口 backbuffer 捕获）；UI=imgui 强制仅后端（SHELL=off）的合法性写明（不再与「SHELL=on MUST 建窗」冲突）。

## Impact

- `Test/GPUBackendTester/Main.cpp`（编辑器载体）：UI=imgui 时的 C++ 帧宿主接线（初始化 IMGUIContext + 每帧门控帧循环 + 呈现）；新用例 TestEditorImGuiShell（注册 --list/分派）。
- `IMGUIContext/`：复用现有门控帧路径（UpdateDockingFrame/SetFrameCallback），无需改机制。
- `Scripting/Managed/Editor/`：新 `ImGuiEditorShell`；`EditorService` 加 UI 门控（imgui 时仅后端 + 启壳）；`WebViewPanelHost` 复用（面板节奏配置）；场景渲染复用 DockingSceneTarget 内容（不改 EditorSceneView 语义）。
- `CSharpHost/README.md`：新门控 `CASCADED_EDITOR_UI` 与 `CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 登记。
- `docs/testing.md`：清单加 TestEditorImGuiShell。
- **不改**：WebView2 壳编辑器（webview 默认）、assets.html/index.html/协议、绑定面、docking 机制、EditorSceneView 语义、AssetBrowserProbe 的 SceneId=1。

## 风险与未知

- **C++ 帧宿主接线**是最大新增与风险：编辑器载体的帧循环要同时驱动引擎渲染与 ImGui 帧，节奏/呈现顺序需实测；这是审查挖出的核心集成点。
- **面板捕获节奏**：默认 30 帧（≈现有面板刷新率）+ 输入补捕；CapturePreview 异步往返慢，面板非视频可接受；陈旧画面有读数标记（最后捕获帧号），动态降频须记实际间隔。
- **两离屏 WebView2 面板**（资产浏览器 + spike 若同进程）：关停/UDF/进程数需显式条目（有漏挂 partial:5 与 0xC0000005 先例）。
- **用户拖拽出视口未验证过**：机制（ViewportsEnable+UpdatePlatformWindows）在，但拖标签出手势是首验，可能暴露命中/阈值问题。
- **v1 场景是占位三角**（与现壳持平）、无检查器/命令协议：明确边界，后续批补齐。