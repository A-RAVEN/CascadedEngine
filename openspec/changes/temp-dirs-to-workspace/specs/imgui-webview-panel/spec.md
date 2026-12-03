# imgui-webview-panel 增量

## MODIFIED Requirements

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
