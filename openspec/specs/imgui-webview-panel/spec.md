# imgui-webview-panel Specification

## Purpose

ImGui 窗口内嵌 WebView2 网页的像素与输入通路（本能力由 `imgui-webview-spike` 钉死并归档）。宿主走窗口模式
`CreateCoreWebView2ControllerAsync`，子 HWND 用 `SetWindowPos` 摆屏外并保持 visible（DWM 对屏外可见窗照常
渲染，捕获与窗口位置无关），UDF 用 spike 专用的 `<统一临时根>\cascaded-imgui-webview-spike`（`CASCADED_TMP_DIR` 优先；未设时 `<仓库根>\tmp`）；像素经
`CapturePreviewAsync` 取 PNG，纯 C# 解码 → `CreateGPUTexture`(RGBA8 480x320) 上传 → `IImGui.SceneView`
的外部纹理路径画进目标 ImGui 窗；鼠标输入经 CDP `Input.dispatchMouseEvent`
（`CoreWebView2.CallDevToolsProtocolMethodAsync`）转发，页面按钮矩形与点击计数用 `ExecuteScriptAsync`
读、当独立 oracle。两条替代路线均已实测证伪：`PostMessage` 合成鼠标消息坐标命中按钮、转发计数正常，但
页面点击计数仍为 0（Chromium 不读队列消息），故不走窗口消息注入；composition 控制器 + 读回宿主交换链
拿不到像素（`WebView2.h` 中 `SwapChain`/`IDXGI`/`D3D11` 零命中、官方 WinComp 示例无交换链、
WebView2Feedback issue #20 至今 open），故不走 composition。本能力只覆盖窗口模式离屏捕获桥，验证口径是
headless 结构化读数（写死像素色、捕获计数键、点击计数）与三种互异红态加交互截图；资产浏览器移植、
GraphicsCapture 实时帧、键盘/IME/光标、resize 跟随、C# API 面**不在本能力内**（spike 后置）。

## Requirements

### Requirement: 宿主必须离屏建 WebView2 并取回网页像素

MUST 用窗口模式 `CreateCoreWebView2ControllerAsync` 建 WebView2（子 HWND 摆屏外保持 visible），UDF 用 spike 专用子目录 `cascaded-imgui-webview-spike`，**根目录 MUST 为统一临时根（环境变量 `CASCADED_TMP_DIR`；未设时从模块位置向上找仓库根取 `<仓库根>\tmp`；找不到仓库根 MUST 显式报错，MUST NOT 静默退回 `%TEMP%`）**，等待上限 40 秒+每帧 5ms sleep。MUST 经 `CapturePreviewAsync`(PNG) 取回网页像素：解码后 MUST 含测试页写死特征色（底 #0000FF）。运行时缺失/控制器创建失败 MUST 显式报错点名原因（错误码+门控名），MUST NOT 静默。

#### Scenario: 网页像素到达

- **WHEN** 宿主加载测试页（底 #0000FF）并等捕获完成
- **THEN** CapturePreview PNG 解码后中心区域像素 MUST=(0,0,255)（写死）；**红态①：门控不建 WebView2 则 ImGui 窗区域=窗背景 (17,17,17,240)≠页面色**（实测校准：ImGuiCol_WindowBg 0.06/0.94）；UDF 读数路径 MUST 位于统一临时根下

#### Scenario: 空白页负控

- **WHEN** 加载显式白底负控页（data: URL，`background:#FFFFFF`；不用 about:blank——Chromium 深色模式会把它渲成 #121212）
- **THEN** 区域像素 MUST=空白白 (255,255,255)≠测试页蓝——证明像素来自网页而非宿主自绘

#### Scenario: 运行时缺失显式失败

- **WHEN** 自检门控模拟 WebView2 运行时缺失
- **THEN** MUST 显式报错（错误码+原因），MUST NOT 静默黑屏

### Requirement: 像素桥必须经 PNG 解码上传进 SceneView 显示且计数可观测

MUST 把 CapturePreview PNG 经纯 C# 解码→`CreateGPUTexture`(RGBA8 480x320)上传→`IImGui.SceneView` 画进目标 ImGui 窗；两后端一致。捕获成功/失败/跳帧 MUST 有计数与日志键（webview_capture_ok/fail/skip），最后捕获帧号落读数；失败保留上一帧纹理并计数，MUST NOT 静默。

#### Scenario: ImGui 窗内见网页内容

- **WHEN** headless 捕获目标 ImGui 窗区域
- **THEN** 按钮区像素 MUST=(255,0,0)、底区=(0,0,255)（写死期望）；**红态：不上传纹理则区域=窗背景**

#### Scenario: 双后端一致

- **WHEN** 同一用例分别在 Vulkan 与 D3D12 跑
- **THEN** 两后端区域写死色 MUST 一致（CPU 桥后端无关）

#### Scenario: 计数可观测

- **WHEN** 读取数文件
- **THEN** MUST 含 webview_capture_ok/fail/skip 计数与最后捕获帧号；计数键缺失判红

### Requirement: 鼠标输入必须经 CDP 转发且页面握手可核

目标 ImGui 窗悬停时 MUST 把鼠标移动/左键按下释放/滚轮经 **CDP `Input.dispatchMouseEvent`**（`CoreWebView2.CallDevToolsProtocolMethodAsync`，mouseMoved/mousePressed/mouseReleased，button=left，clickCount=1）转发到 WebView2——PostMessage 合成消息已被实测证伪（Chromium 不响应，U1' 读数：坐标命中但计数=0）。坐标=io.MousePos−内容区原点（DPI=1，CSS px）；非悬停 MUST NOT 转发。测试页按钮 hover 不变色、只 click 变色。按钮矩形与点击计数 MUST 经 `ExecuteScriptAsync` 读页面真实值（独立 oracle，不靠像素猜）。

#### Scenario: 点击转发页面响应

- **WHEN** 按 ExecuteScript 读到的按钮中心经 CDP 注入 mousePressed+mouseReleased
- **THEN** ExecuteScript 读点击计数 MUST==1，且按钮区像素 MUST=(0,255,0)；**红态②：不转发则计数==0 且按钮仍 (255,0,0)**

#### Scenario: 非悬停不转发

- **WHEN** 鼠标在其它 ImGui 窗上点击
- **THEN** 页面点击计数 MUST 不变

#### Scenario: 只移动不变色

- **WHEN** 只转发鼠标移动到按钮上（无点击）
- **THEN** 按钮 MUST 保持 (255,0,0)（防「只转发 move 假绿」）

### Requirement: spike 必须交互可见且截图验收

交互模式 MUST 持续显示 ImGui 窗内网页；PrintWindow 抓窗截图 MUST 见测试页写死内容（蓝底+红按钮），注入点击后截图按钮变绿。

#### Scenario: 截图见网页内容

- **WHEN** 交互模式 PrintWindow 抓窗 read_image 核对
- **THEN** MUST 见蓝底+红按钮（写死内容）；点击后 MUST 见按钮变绿（前后两张截图对照）
