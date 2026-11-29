# Tasks: imgui-webview-spike

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。构建唯一 python build.py --config Debug。临时文件 %TEMP% 用完即清（UDF=`%TEMP%\cascaded-imgui-webview-spike` 用后清理检查），证据只进本 change evidence/。实现类子 agent，构建/测试/视觉主循环。**本批全 C# 探针 + 测试用例，零新绑定、零 C++ 产品代码改动。**

## 1. 离屏宿主 + 像素到达
- [x] 1.1 C# 探针（复用 EditorWindow/SpikeWindow 模式）：窗口模式 WebView2 挂主窗 HWND、子窗 SetWindowPos 屏外 visible、尺寸 480x320、UDF spike 专用、40s 上限+5ms sleep 等待；加载 data: URL 测试页（底 #0000FF、按钮 #FF0000 @20,20 120x60、click→#00FF00+计数、hover 无样式）；CapturePreviewAsync 取 PNG。验收：解码后中心=(0,0,255)（**红态①：门控不建 WebView2→区域=窗背景 (17,17,17,240)**（实测校准，见修订记录 10））；显式白底负控页=空白白；运行时缺失自检显式报错（门控名+错误码）（evidence/1.1-*.txt）。

## 2. 像素桥 + SceneView 显示
- [x] 2.1 PNG 纯 C# 解码→CreateGPUTexture(480x320)→IImGui.SceneView 画进 ImGui 窗（门控帧路径 OnFrame 探针）；捕获时机=导航完成+注入后+每 30 帧；计数日志键 webview_capture_ok/fail/skip + 最后捕获帧号。验收：headless 捕获窗区域按钮=(255,0,0)/底=(0,0,255)（写死值以实测校准一次后锁定）；Vulkan 与 D3D12 各跑一次一致；读数含计数键（**缺键判红**）（evidence/2.1-*.txt）。

## 3. 输入转发 + 页面握手
- [x] 3.1 悬停时经 **CDP `Input.dispatchMouseEvent`**（CallDevToolsProtocolMethodAsync，mouseMoved/mousePressed/mouseReleased/left/clickCount=1，滚轮 mouseWheel）转发，坐标=io.MousePos−内容区原点（DPI=1，CSS px）；ExecuteScriptAsync 读按钮 getBoundingClientRect+点击计数。验收：按读到的按钮中心 CDP 注入点击→计数==1 且按钮区=(0,255,0)（**红态②：不转发→计数==0 且仍红**）；其它窗点击计数不变；只移动不点击按钮仍红（防假绿）（evidence/3.1-*.txt）。

## 4. 验收（主循环）
- [x] 4.1 回归：run-all 两后端零差异 + CoreTests + TestImGuiDockingSceneView/TestImGuiMultiViewport 不回归（evidence/4.1-*.txt）。
- [x] 4.2 截图视觉（PrintWindow 不置前）：交互模式 ImGui 窗内蓝底红按钮、注入点击后按钮变绿，前后两张对照（evidence/4.2-qian.png/4.2-hou.png + 核对记录）。
- [x] 4.3 编译验证（最后）：BUILD SUCCESSFUL（evidence/4.3-构建.txt）。

## 修订记录（对抗审查首轮，五面 19 claim，主循环复核）
1. **路线换血**（影响-001/存在-001/溯源-001，三面团证 blocking）：composition 控制器+读回宿主 D3D11 交换链——WebView2.h 中 SwapChain/IDXGI/D3D11 零命中、官方 WinComp 示例无交换链、issue #20 open，物理上拿不到像素。改前：composition+swapchain 读回；改后：**窗口模式 WebView2 + CapturePreviewAsync（EditorWindow.cs:337 已验证）→纯 C# PNG 解码（source-importers 已有）→CreateGPUTexture→IImGui.SceneView（m_ExternalTexture 路径，存在-004 证实）**，全 C# 零新绑定零 C++ 产品代码。composition/SendMouseInput 路线废弃记录于 proposal。
2. **符号订正**（存在-002/003、溯源-002/003）：C++ 创建是 `ICoreWebView2Environment3::CreateCoreWebView2CompositionController`（无 Async）；`SendKeyboardInput` 不存在（键盘非目标）；`put_Bounds` 经 QueryInterface；活动运行时 158.0.4370.45（非 157）。新路线不用 composition，仅作记录。
3. **判据硬化**（验收-001/002/003/004）：测试页写死三色（≠窗背景 14,14,14）；按钮矩形/点击计数经 ExecuteScriptAsync 页面握手（独立 oracle，区分没转发 vs 点歪）；按钮 hover 不变色防 move 假绿；空白页负控；计数带日志键+缺键判红；运行时缺失门控名+错误码。
4. **U1 重定义**（影响-002、验收-003）：离屏 DComp 问题随路线消失；CapturePreview headless 可行性已由既有编辑器用例证明；新 U1'=PostMessage 注入（D6，不响应报主循环）。STA/消息泵/40s+5ms 等待复用既有模式。
5. **落地细节**（影响-003/004）：UDF spike 专用+残留检查；关闭 controller.Close()；计数 getter/日志键/期望值。
6. **尺寸闭环**（一致-002）：spike 固定 480x320 不做 resize（交换链/resize/BGRA 问题随路线消失）；跟随 resize 后置。
7. **测试页定稿**（一致-003）：data: URL 内嵌，无临时文件；写死色值进 spec。
8. **spec/tasks 映射补全**（一致-004）：R1 创建失败显式失败进门控自检；R3 移动/滚轮进 3.1 转发清单与「只移动不变色」场景；SceneView 入口点名 IImGui.SceneView（C# 调，非 C++ 直调 DrawSceneView）。
9. **U1' 实测证伪 PostMessage → 改 CDP**（实现期 S1 读数）：PostMessage 注入坐标确认命中按钮（hovered=1、forward_down/up=1）但页面计数仍 0——Chromium 不响应队列合成消息，SendMessage 同病。改前：PostMessage(WM_MOUSE*)；改后：**CDP `Input.dispatchMouseEvent`**（CallDevToolsProtocolMethodAsync，Puppeteer 同款官方自动化通道，走浏览器输入管线）。spec R3/design D3/D6/tasks 3.1 同步。
10. **写死值实测校准**（实现期 S1 读数，§7 留对照）：窗背景 (14,14,14)→**(17,17,17,240)**（实测=ImGuiCol_WindowBg 0.06/0.94 合成值，坐标系修复后测得；不放松，仍精确相等）；页面视口 480x320 经 `ShouldDetectMonitorScaleChanges=false`+RasterizationScale=1.0 钉住（125% DPI 下 CSS=物理）；页面蓝经 `--force-color-profile=srgb` 钉住 sRGB (0,0,255)。
11. **负控页改显式白底**（实现期 S2 读数）：about:blank 被 Chromium 深色模式渲成 #121212(=18,18,18)，改 data: URL 显式 `background:#FFFFFF` 负控页，期望 (255,255,255) 与浏览器色彩方案解耦。spec 红③同步。
12. **tasks 文字同步**（主循环 §7）：1.1 行红①窗背景 14,14,14→(17,17,17,240)（同修订 10 校准）；2.1 行笔误「底=(0,255,0)」→「底=(0,0,255)」（按钮红/底蓝，与 spec/证据一致）。