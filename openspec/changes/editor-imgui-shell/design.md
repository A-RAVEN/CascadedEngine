# Design: editor-imgui-shell

## Context

- **现编辑器**：`Host.Tick → EditorService.Tick`（:177）驱动；`CreateEditorWindow`（:512，:204 是调用点）建 WebView2 壳。**EditorSceneView 渲占位三角**（VertexCount=3、顶点色 (1,0,0)、`Shaders/Test/TestSimpleTriangle`、清屏 `(0,0.5,0,1)`→读回背景 `(0,128,0)`、三角红 `(255,0,0)`）——与 CSharpTriangleProbe（清屏 (0,1,0)→(0,255,0)）**不是同一组值**。
- **编辑器路径无 ImGui 帧宿主**（审查 blocking）：IMGUIContext 的 Initialize/UpdateIMGUI/PrepareDrawData/Draw 只在 `Test/GPUBackendTester/Main.cpp` 的测试函数里被调；`SetFrameCallback` 全 8 处调用都在 Main.cpp；IMGUIContext 不在 C# 绑定面；编辑器用例（TestCSharpWindow 段）对 pIMGUIContext 零引用。**OnFrame 在编辑器路径不会被调，除非把帧宿主接进来。**
- **门控帧循环现成**：`UpdateDockingFrame`（IMGUIContext.cpp:526，NewFrame→dockspace→OnFrame→Render→UpdatePlatformWindows）+ `SetFrameCallback`（:98 注入 IImGuiUI）；RunGatedDockingFrame（Main.cpp）演示了完整驱动（UpdateSystem→UpdateIMGUI→PrepareDrawData→Draw→Present→ExecuteGraph）。
- **SHELL=off 仅后端**（imgui-asset-browser）：HTTP/WS 供数、不建壳；但 `RegisterObject` 只在 CreateEditorWindow 内调 ⇒ off 时 index.html 对象列表必空、六控件全禁用（检查器必空壳）。
- **场景外部纹理路径**：`DockingSceneTarget`（DockingSceneSupport.cs，渲 GPUTexture 不 Present）——与 EditorSceneView（窗口 target + capture + Present）是两条路；复用的是**渲染内容**（三角/着色器/清屏），不是 EditorSceneView 那条路径。
- **SceneId**：`AssetBrowserProbe.SceneId = const 1`（0 留给 spike，C++ `m_SceneViewContentRects[id]` 按 id 存矩形，撞号覆盖）。
- **节奏出处**：`WebViewPanelHost.CaptureIntervalTicks = 30`（WebViewPanelHost.cs:123，SpikeWindow/EditorWindow 同 30）——默认沿用 30，不自造 6。
- **未响应判据**：全仓 0 处 `IsHungAppWindow`；测试循环自泵消息不能自证——用 `IsHungAppWindow==0`（Win32）作判据。
- **拖出原生窗口**：多视口机制（ViewportsEnable+UpdatePlatformWindows）在，但只验证过程序摆位（SetNextWindowPos），**用户拖拽标签出 dock 从未验证**。

## Goals / Non-Goals

**Goals:**
- C++ 帧宿主进编辑器路径：UI=imgui 时编辑器载体每帧驱动门控 docking 帧循环，OnFrame 给 C# 壳。
- ImGui 壳：SceneView（占位三角，外部纹理 1:1）+ 资产浏览器（assets.html）+ Hierarchy/Console 占位；dock 用现名单（资产浏览器已在，SceneView/Hierarchy/Console 已在）。
- 交互节奏（默认 30 帧有出处 + 输入补捕）、真实鼠标、拖出原生窗口（首验）、消息泵不饿死（IsHungAppWindow 判据）。
- 可测：TestEditorImGuiShell 注册进 --list/docs/回归；新壳读数通道；webview 默认零回归含负控；交互截图 present 给用户。

**Non-Goals:**
检查器面板（必空壳，连带命令协议另立批）、命令协议（set-title/set-size/undo）、真场景框架、真 Hierarchy、默认 UI 翻转、独立 exe、键盘/IME、GraphicsCapture、零拷贝、动态降频（若要须记实际间隔）。

## Decisions

**D1 C++ 帧宿主（核心）**：编辑器载体（GPUBackendTester 编辑器模式，现 TestCSharpWindow 段）在 `CASCADED_EDITOR_UI=imgui` 时：初始化 IMGUIContext（Initialize 一次）→ 每帧跑门控 docking 帧循环（照 RunGatedDockingFrame：UpdateSystem→UpdateIMGUI（内含 NewFrame→dockspace→OnFrame→Render→UpdatePlatformWindows）→PrepareDrawData→Draw→Present→ExecuteGraph）→ OnFrame 经 SetFrameCallback 给 C# ImGuiEditorShell。UI=imgui 同时开 `CASCADED_IMGUI_DOCKING_FRAME=1`（门控帧路径前提）。webview（默认）走现有 EditorSceneView 路径（零改动）。

**D2 门控**：`CASCADED_EDITOR_UI`（webview 默认/imgui）+ `CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL`（默认 **30**，沿用 CaptureIntervalTicks=30 出处），两键进 README 配置表 + 全部环境清理守卫（残留 UI=imgui 会让四个壳依赖用例超时）。UI=imgui ⇒ EditorService 仅后端（SHELL=off）+ 启壳；webview ⇒ 现有壳零回归 + **负控**（UI 未设 ⇒ ImGui 壳未创建，断言壳窗不存在）。

**D3 ImGuiEditorShell（C#，IImGuiUI）**：OnFrame 里：
- `SceneView("SceneView", 0, sceneTex)`——sceneTex 由场景渲染填（D4）；
- `SceneView("资产浏览器", 1, assetTex)`——复用 AssetBrowserProbe（SceneId=1 不动）加载 assets.html；
- Hierarchy/Console 用 Begin/Text/End 画占位文本。
窗口名全用 C++ 名单现有英文名（SceneView/资产浏览器/Hierarchy/Console）；**不新增名单项、不用中文「检查器」**（检查器面板本批不做）。

**D4 SceneView 场景渲染**：复用**渲染内容**（三红顶点 + TestSimpleTriangle + 清屏 (0,0.5,0,1)），经 **DockingSceneTarget**（外部 GPUTexture，不 Present）渲，作入参传 SceneView；尺寸 1:1 跟随内容区（imgui-asset-browser 机制）。**不改 EditorSceneView 语义**（它继续服务 webview 壳的 TestEditorWindowPanel backbuffer 像素证据）。写死像素：背景 `(0,128,0)`、三角 `(255,0,0)`（EditorSceneView 清屏 (0,0.5,0) 的读回值，**非**探针的 (0,255,0)），采样多点（三角覆盖中心，单点各过一半）+ 容差 ±2。

**D5 交互帧节奏**：SceneView 每帧渲；资产面板捕获默认每 30 帧（`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 可配）+ 输入后立即补（记 `asset_inject_frame` 输入帧号，补捕帧号−输入帧号≤1 可核）；捕获异步（发起不 await 同帧，下帧取结果）；动态降频（若实现）必须在读数标实际间隔。消息泵：帧循环先 UpdateSystem；**不未响应判据 = 连续交互后 `IsHungAppWindow(hwnd)==0`**（Win32，非测试自证），辅以泵计数读数。

**D6 真实鼠标 + 拖出**：真实鼠标透传（imgui-asset-browser 机制）点资产树（转发链）；拖出原生窗口=拖资产浏览器标签出主窗 → ViewportsEnable 自动建平台视口（**用户拖拽首验**；红态：拖拽不生成平台视口判红，与程序摆位区分）。

**D7 落地卫生**：两键进环境清理守卫；两离屏面板（资产 + spike 若同进程）关停挂 EditorService.Shutdown/Host.Shutdown（控制器 Close + UDF 残留检查，漏挂有 partial:5/0xC0000005 先例）；新壳读数通道（读数文件：五窗存在/各内容区/捕获 ok/fail/skip/最后捕获帧/平台视口数/泵计数）；捕获失败保留旧纹理 + 读数标记最后捕获帧（陈旧可见）；TestEditorImGuiShell 注册 --list/分派/testing.md/4.2 回归清单。

## Risks / Trade-offs

- **C++ 帧宿主接线**是最大新增：编辑器载体的帧循环要同时驱动引擎渲染与 ImGui 帧（节奏/呈现顺序/与 EditorService.Tick 的先后）需实测——这是审查挖出的核心集成点，也是本批主要工作量。
- **用户拖拽首验**：拖标签出 dock 的手势命中/阈值可能暴露问题（红态判据兜底）。
- **面板捕获 30 帧节奏**：面板刷新约 2Hz（30 帧@60fps 假设不成立时按实测），UI 面板可接受；输入补捕保证交互反馈。
- **两离屏面板资源**：进程数/内存增加，关停落点必须显式（先例有漏）。
- **v1 边界**：占位三角、无检查器/命令协议——明确写清，后续批补齐。