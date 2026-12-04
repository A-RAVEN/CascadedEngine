## MODIFIED Requirements

### Requirement: Scene view 必须由渲染后端真实渲染并证明展示

**当 `CASCADED_EDITOR_UI=webview`（默认）时**，scene view MUST 由 C# 经糖层在窗口左侧视口区域真实渲染（三红顶点三角 + TestSimpleTriangle + 清屏 (0,0.5,0,1)），并有同尺寸离屏捕获目标与窗口 backbuffer 呈现前受控读回（resource-readback 规范）作两层像素证据。**当 `CASCADED_EDITOR_UI=imgui` 时**，scene view MUST 改经 ImGui 壳的 SceneView 外部纹理路径渲染（同渲染内容：三红顶点三角 + TestSimpleTriangle + 清屏 (0,0.5,0,1)，经 DockingSceneTarget 外部 GPUTexture、不 Present，尺寸 1:1 跟随 SceneView 内容区），像素判据为 SceneView 区域背景 `(0,128,0)`、三角 `(255,0,0)`（容差 ±2，多点采样）；此路径 MUST NOT 要求窗口 backbuffer 捕获目标。`CASCADED_EDITOR_UI=imgui` 时 EditorService MUST 走仅后端模式（SHELL=off，不建 WebView2 壳窗，HTTP/WS 供数）——此为合法模式，不与「SHELL=on（默认）MUST 用 NewWindow 建原生窗口」冲突（该 MUST 仅在 SHELL=on 时适用）。

#### Scenario: webview 默认 scene view 不变

- **WHEN** 不设 `CASCADED_EDITOR_UI`（或 =webview）跑 TestEditorWindowPanel
- **THEN** 左侧视口渲染、捕获目标、backbuffer 读回像素 MUST 与基线零差异

#### Scenario: imgui 路径 scene view 外部纹理

- **WHEN** `CASCADED_EDITOR_UI=imgui` 起编辑器并捕获 SceneView 区域
- **THEN** 区域背景 MUST=`(0,128,0)`、三角 MUST=`(255,0,0)`（容差 ±2，多点采样）；无窗口 backbuffer 捕获目标（imgui 路径不要求）

#### Scenario: UI=imgui 强制仅后端合法

- **WHEN** `CASCADED_EDITOR_UI=imgui` 起编辑器
- **THEN** EditorService MUST 为仅后端模式（state=running、shell=off、无 WebView2 壳窗），MUST NOT 因「SHELL=on MUST 建窗」判冲突
