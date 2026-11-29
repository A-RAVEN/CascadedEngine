# Design: imgui-webview-spike

## Context

- **composition 路线已证伪**（对抗审查三面团证）：`WebView2.h`（NuGet 1.0.4370.26，2951155 字节）中 `SwapChain`/`IDXGI`/`D3D11` 零命中；`RootVisualTarget` 只收视觉（IUnknown）；官方 WinComp 示例无交换链无读回；[WebView2Feedback#20](https://github.com/MicrosoftEdge/WebView2Feedback/issues/20)（要 DXGI surface）open。composition 只把网页视觉树挂 DComp 由 DWM 合成，**宿主拿不到像素**。
- **已验证零件**（全部本仓库在跑）：C# 窗口模式 WebView2 宿主（EditorWindow.cs:183-261 环境/控制器/导航模式；SpikeWindow.cs 同款）；`CapturePreviewAsync` 抓 WebView2 内容（EditorWindow.cs:337 已在用，headless 下工作）；纯 C# PNG 解码（source-importers-png-obj 批）；C# `CreateGPUTexture`+上传（C# 渲染管线）；`IImGui.SceneView(title,id,shared_ptr<GPUTexture>)` 显示（`IMGUITextureViewContext::m_ExternalTexture` 外部路径，IMGUIContext.cpp:1418-1425 直接采样）；门控帧路径 + C# IImGuiUI.OnFrame 探针模式（docking 批）；headless 消息泵（每帧 UpdateSystem→glfwPollEvents，编辑器 WebView2 用例同路径，40s 上限+5ms sleep）。
- 运行时：活动版本 **158.0.4370.45**（157 目录在机但非活动）；UDF 既有模式 `%TEMP%\cascaded-editor-webview2[-spike]`。
- Unity 生态佐证：CEF 系（Vuplex）D3D12 下用 CPU 缓冲是生产路径；Unity 官方叠层 WebView「way too bugged」弃用——叠层路线不走。

## Goals / Non-Goals

**Goals:**
- C# 离屏窗口模式 WebView2 宿主 + CapturePreview 像素桥 + PNG 解码上传 + SceneView 显示，双后端。
- PostMessage 鼠标转发（移动/左键/滚轮）+ ExecuteScript 页面握手 oracle。
- headless 红绿（写死色/点击变色/三红态）+ 交互截图。

**Non-Goals:**
composition 控制器（已证伪）、GraphicsCapture 实时帧（生产升级后置）、资产浏览器移植、键盘/IME/光标、resize 跟随（spike 固定面板尺寸）、C# API 面、零拷贝。

## Decisions

**D1 宿主（C# 探针，复用既有模式）**：窗口模式 `CreateCoreWebView2ControllerAsync(主窗 Hwnd)`，子 HWND 用 SetWindowPos 摆屏外（如 x=10000，保持 visible——DWM 对屏外可见窗照常渲染，CapturePreview 与位置无关）；尺寸固定 **480x320**（写死，spike 不做 resize）；UDF=`%TEMP%\cascaded-imgui-webview-spike`（spike 专用，与编辑器默认目录隔离）；等待模式=既有编辑器用例（40s 上限+每帧 5ms sleep+任务轮询）；关闭走 controller.Close()+UDF 残留检查。

**D2 像素桥**：`CapturePreviewAsync(PNG)` 时机=NavigationCompleted 后 + 输入注入后 + 每 30 帧定期（帧号写死）；PNG 字节→纯 C# 解码（source-importers 解码器）→ `CreateGPUTexture`(RGBA8 480x320)+上传 → `IImGui.SceneView("WebView", id, tex)` 显示。捕获成功/失败/跳帧计数带日志键（`webview_capture_ok/fail/skip`），最后捕获帧号落读数。纹理生命周期：固定尺寸不重建；失败保留上一帧纹理并计数（不静默）。

**D3 输入转发（CDP，PostMessage 已证伪）**：ImGui 窗悬停（IsWindowHovered）时，鼠标事件经 **CDP `Input.dispatchMouseEvent`**（`CoreWebView2.CallDevToolsProtocolMethodAsync`，mouseMoved/mousePressed/mouseReleased，button=left，clickCount=1；滚轮 mouseWheel）转发；坐标=io.MousePos−内容区原点（DPI=1，CSS px）；非悬停不转发。**PostMessage 路线已实测证伪**（U1' 读数：坐标命中按钮、forward_down/up=1，页面计数仍 0——Chromium 不响应队列合成消息；SendMessage 同病）。CDP 是 Puppeteer 同款官方自动化通道，走浏览器输入管线，与窗口可见性/位置无关。**防假绿**：测试页按钮 hover 不变色（只 click 变），只转发 move 不得变色。

**D4 测试页与 oracle**：data: URL 内嵌 HTML（无临时文件）：底 `#0000FF`、按钮 `#FF0000` 固定 `left:20px;top:20px;width:120px;height:60px`、点击→`#00FF00`+计数++、hover 无样式。三色均≠ImGui 窗背景(14,14,14)≠清屏色。**独立 oracle**：`ExecuteScriptAsync` 读 `getBoundingClientRect()`（按钮中心坐标来源）与点击计数（区分「没转发」vs「点歪」）。

**D5 判据与红态**：绿=区域像素=写死蓝底/红钮、点击后计数==1 且按钮区变绿。红①门控不建 WebView2→区域=窗背景(14,14,14)≠页面色；红②不转发→计数==0 且按钮仍红；红③空白页（about:blank）→区域=空白白≠测试页蓝（证明像素来自网页非宿主自绘）。

**D6 U1'（已答：PostMessage 证伪→CDP）**：PostMessage 合成鼠标消息 WebView2 不响应（实测：坐标命中、down/up 转发、计数仍 0）；SendMessage 同病（Chromium 走 raw input/浏览器输入管线，不读队列消息）。改用 CDP `Input.dispatchMouseEvent`（官方自动化通道）。若 CDP 也不响应（预期不会），报主循环议 GraphicsCapture+真实输入或 JS 合成事件兜底，不静默降级。CapturePreview headless 可行性已被既有编辑器用例回答，不再是未知。

**D7 线程**：WebView2 创建/关闭在引擎主线程（既有模式）；C# 探针跑 Host.Tick；与 C# 编辑器不同进程不同 UDF，零互扰。

## Risks / Trade-offs

- **CapturePreview 帧率**：异步往返，面板级刷新（导航/输入后+定期）够用；实时视频级不够——读数说话，生产升级 GraphicsCapture。
- **屏外子窗节流**：Chromium 对屏外/遮挡窗可能降帧——像素到达判据（D5 绿态）直接暴露。
- **PostMessage 注入**：若 Chromium 忽略合成消息则输入路径重议（D6）。
- **固定尺寸**：spike 不做 resize（kill 尺寸闭环问题）；跟随 ImGui 窗 resize 后置。
- **DPI=1 写死**：spike 单显示器；多显示器 DPI 换算后置。