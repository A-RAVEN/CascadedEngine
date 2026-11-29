# Proposal: imgui-webview-spike

## Why

编辑器架构已定：ImGui 当壳（docking/SceneView 已落地），富内容面板（资产浏览器等）用网页写。把网页嵌进 ImGui 窗要两个硬点：**网页像素进 ImGui 窗** + **输入转发进网页**。

初版设计走 WebView2 composition 控制器 + 读回宿主 D3D11 交换链，对抗审查三面独立证伪：`WebView2.h` 中 `SwapChain`/`IDXGI`/`D3D11` **零命中**，composition 只把网页视觉树挂进 DComp 由 DWM 合成（[官方示例](https://raw.githubusercontent.com/MicrosoftEdge/WebView2Samples/main/SampleApps/WebView2SampleWinComp/CompositionHost.cpp)无交换链无读回；[issue #20](https://github.com/MicrosoftEdge/WebView2Feedback/issues/20) 要 DXGI surface 至今 open）。**composition 路线拿不到像素，废弃。**

改走**全 C#、全已验证零件**的路线：窗口模式 WebView2（现有宿主模式）+ `CapturePreviewAsync` 取像素（EditorWindow.cs:337 已在用）→ 纯 C# PNG 解码（source-importers 批已有）→ `CreateGPUTexture` 上传（C# 渲染管线）→ `IImGui.SceneView` 显示（`m_ExternalTexture` 路径，docking 批已验证）。输入走 PostMessage 到 WebView2 子 HWND（唯一新未知）。资产浏览器移植（最终目标）前先用本 spike 钉死这两件事。

## What Changes

- **C# WebView2 离屏宿主**（测试探针）：窗口模式控制器挂主窗 HWND、子窗摆屏外（DWM 照常渲染），UDF 用 spike 专用 `%TEMP%\cascaded-imgui-webview-spike`；等待模式复用既有编辑器用例（40 秒上限 + 每帧 5ms sleep）。
- **像素桥**：`CapturePreviewAsync`(PNG) → 纯 C# PNG 解码 → `CreateGPUTexture`+上传 → `IImGui.SceneView` 画进 ImGui 窗；捕获时机=导航完成+输入注入后+定期刷新（帧号写死）；捕获/跳帧计数带日志键。
- **输入转发**：ImGui 窗悬停时 `PostMessage`（移动/左键/滚轮）到 WebView2 子 HWND，坐标从 ImGui 内容区换算；**页面握手**用 `ExecuteScriptAsync` 读按钮矩形+点击计数（独立 oracle，不靠像素猜）。
- **测试页与判据**：内嵌 HTML 写死色（底 #0000FF、按钮 #FF0000→点击 #00FF00，均≠ImGui 窗背景 14,14,14）；空白页负控证明像素来自网页。
- **后置**：GraphicsCapture 实时帧（生产升级，issue #20 未解前的正解）、资产浏览器移植、键盘/IME/光标、resize 跟随、C# API 面。

## Capabilities

### New Capabilities
- `imgui-webview-panel`: ImGui 窗口内嵌 WebView2 网页——离屏窗口模式宿主 + CapturePreview 像素桥 + PostMessage 输入转发 + ExecuteScript 页面握手；像素来自网页渲染、输入从 ImGui 转发。

### Modified Capabilities
（无：零新绑定、零 C++ 产品代码改动；SceneView/ docking 既有路径只消费不改。）

## Impact

- `Scripting/Managed/`：新测试探针（WebView2 宿主+像素桥+输入转发，复用 EditorWindow/SpikeWindow 模式、PNG 解码、CreateGPUTexture、IImGui.SceneView）。
- `Test/GPUBackendTester/`：新独立进程用例（headless 红绿 + 交互截图）。
- **不改**：绑定面、IMGUIContext、C# 编辑器壳、composition API（已证不可用）。
- **符号订正**（审查）：活动运行时 158.0.4370.45；C++ composition 创建无 Async 名；`SendKeyboardInput` 不存在（键盘本批非目标）；`put_Bounds` 经 QueryInterface（本路线不用 composition，仅记录）。

## 风险与未知（spike 要回答的）

- **U1'（唯一新未知）**：PostMessage 合成鼠标消息 WebView2 是否响应（Chromium 自动化标准做法，预期可行；不响应则报主循环议 SendMessage/其它注入）。
- CapturePreview 帧率上限（异步往返）——面板级刷新是否够用，读数说话。
- 离屏子窗的渲染节流（ Chromium 对屏外窗可能降帧）——像素到达判据会暴露。