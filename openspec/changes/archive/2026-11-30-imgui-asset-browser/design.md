# Design: imgui-asset-browser

## Context

- **数据后端**：`EditorService`——HttpListener 仅 localhost + `/ws`；`list-assets`→{path,kind}（分派 :878）；`assets-changed` 广播**只在 list-assets 处理时**（:1045→:1623，**非磁盘监听**，FileSystemWatcher=0）；静态服务 `/assets.html`（缺失时 503 错误页）。监听线程（:281-286）与壳（`CreateEditorWindow` :474）是两步；off 时 `state=` 只有窗口非空才 running（:2332）——需补正就绪读数。
- **前端**：`EditorWeb/assets.html`（已自适应：body 100%+flex-wrap+#asset-tree overflow:auto）+ `src/assets.ts`——**目录默认全展开**（:102 `details.open=true` 无条件，点击=折叠）、**无文件选中**（全文无 selected，唯一监听=刷新按钮 :275）、刷新只发 list-assets（无重载计数/时间戳）、summary「共 N 条」不随折叠变。
- **spike 宿主栈**：`WebViewSpikeHost`（传输：离屏子窗/CapturePreview/PNG 解码/上传/CDP/导航）+ `WebViewPanelProbe`（显示 `SceneView` :484、计数键 :552-554、**写死 #btn 握手脚本** :476）；`Host.cs` Tick(:331)/Shutdown(:249) 挂探针。导航判据现状只有 IsSuccess——既有壳对 4xx/5xx 一律失败（EditorWindow.cs:576-581），503 错误页不能当成功。
- **docking**：DockBuilder 名单 **C++ 写死**（IMGUIContext.cpp:490-494：Hierarchy/Inspector/SceneView/SceneView2/Console），新窗必须登记；页签只有选中页渲染（DockTabIsVisible=false 内容跳过）。
- **既有测试模式**：TestEditorAssetBrowser 用**临时工程根**+写探针文件+remove_all（Main.cpp:6976-7015/7324）——写测试不碰仓库根。四个编辑器用例就绪判据都要 controller=1+nav=1+dockController=1+dockNav=1（靠默认 on 壳）。端口 18390-18396 全占，184xx 实测 0 命中、低于动态端口起点 49152。

## Goals / Non-Goals

**Goals:**
- EditorService 仅后端模式（SHELL 门控，默认 on 零回归）+ off 正就绪读数 + 门控进环境清理清单；MODIFIED editor-window-panel。
- 通用 WebViewPanelHost（传输+每面板可配 oracle）；WebViewPanelProbe 改用之（spike 零回归=稳定键集）；Host.cs 挂两个探针。
- 资产浏览器窗 `SceneView("资产浏览器", id, tex)` 进 dock 底部独立节点（C++ 名单登记）；480x320。
- 可点面=折叠/刷新/滚动，全走 ImGui 鼠标→CDP 转发链；真实根只读显示 + 临时根刷新/WS 端到端。
- headless 红绿 + 交互 HOLD 截图。

**Non-Goals:**
文件选中（页面无此交互，要加需前端另立批）、替换 WebView2 壳、生产编辑器接入、CSS 改动（前端零改动）、键盘/IME、GraphicsCapture、resize、零拷贝、多面板并存。

## Decisions

**D1 仅后端模式 + MODIFIED**：`CASCADED_EDITOR_SHELL=off` 跳过 CreateEditorWindow；off 时补正就绪读数（state=running 不依赖窗非空，读数键写明 shell=off）；门控进 DockingEnvGuard/各用例环境清理清单（残留 =off 会让四个壳依赖用例 40s 超时且不点名门控）。默认 on：TestEditorWindowPanel 等四用例零差异。**MODIFIED editor-window-panel**：壳创建 MUST 条件改为 SHELL=on（默认）；off 允许仅后端（监听/协议/源显示照常、无壳窗无控制器、有正就绪读数）。

**D2 通用宿主 `WebViewPanelHost`**：传输层（离屏子窗/ShouldDetectMonitorScaleChanges=false+RasterizationScale=1.0/srgb/CapturePreview 桥/CDP 输入/**导航 4xx/5xx 一律失败**——对齐壳口径，503 错误页=失败）+ 每面板配置（URL/尺寸/UDF/门控前缀/**握手脚本/oracle 解析/读数 writer**）。`WebViewPanelProbe` 改用通用宿主、保留其 #btn 脚本与读数键（spike 零回归=**稳定键集**：通过/失败集合+capture/click/nav 键，排除帧号/耗时/UDF 收尾——归档基线含运行相关值不可逐项比对）；新 `AssetBrowserProbe` 自带资产树 oracle 脚本；`Host.cs` Tick/Shutdown 挂两个探针（漏挂则控制器/UDF 残留——spike 收尾曾实测 partial:5）。

**D3 资产浏览器窗**：`SceneView("资产浏览器", id, tex)` 单调用（三参，内部自带 Begin/End，不外包）；**C++ DockBuilder 名单加「资产浏览器」→ 底部独立节点**（不与 Console 同节点页签——页签只有选中页渲染，截图会拍到 Console）；尺寸写死 **480x320**（沿用 spike 常量；页面已自适应，块形可直接渲染，不做 CSS 改动）。坐标映射：页面 CSS px（CSS=物理 480x320）↔ ImGui 内容区（spike 的 ToPage 同款）。

**D4 输入与 oracle（走完整转发链）**：点击=oracle 元素矩形→换算 ImGui 内容区坐标→注入 io.MousePos/按钮→探针 CDP 转发（**不直发 CDP 绕过转发链**）。oracle（ExecuteScript 读页面真实值）：条目总数（.tree-file 等 DOM 计数）、顶层目录名列表、各目录 `details.open` 属性、可见行数、summary 文本。

**D5 判据（全部可失败）**：
- **显示**（真实根只读）：顶层目录含 Shaders/Game/Images；条目数==30（口径：`CASCADED_EDITOR_SOURCE_DISPLAY=on` 默认，29 文件+1 条 source-omitted 标记；off 则 29，工件注明）。
- **折叠**：点击 Shaders（默认 open=true）→ `details.open` 变 false 且可见行数减少；**红②不转发→open 不变**。
- **刷新+WS 端到端**（临时 fixture 根，镜像结构含 Game/GameEntry.cs、Shaders/、Images/）：写入 `Shaders/__probe__.slang`→点刷新→新条目出现（重列+广播）；删除→点刷新→消失；remove_all 清理。**不碰仓库 CAResources**。
- **红①无服务**：导航失败显式报错（命名错误码；4xx/5xx=失败，503 错误页≠成功）。
- **红③显式白底页**：区域像素=(255,255,255) 且读不到 Shaders/Game/Images（像素+目录名双条件）。

**D6 服务生命周期**：测试进程内起仅后端服务（端口 184xx 新选——实测 0 命中、<49152；UDF=`%TEMP%\cascaded-imgui-asset-browser`）；Shutdown 关监听+控制器+UDF 残留检查；与 C# 编辑器不同进程。

## Risks / Trade-offs

- **提炼重构面**：动 WebViewSpikeHost+WebViewPanelProbe——spike 零回归（稳定键集）作判据；复制旧类充数由「两探针共用宿主」的代码结构核查兜底（评审读 Host.cs 挂点）。
- **off 模式误用**：门控残留=off 让壳依赖用例超时——环境清理清单+off 正就绪读数双防。
- **临时根保真**：fixture 镜像真实结构，目录名判据与真实根一致；若真实根结构变化，显示判据（真实根）先红提示校准。
- **30 条目口径**：依赖 SOURCE_DISPLAY=on；测试显式设 on 并注明，off 时 29。
- **折叠判据方向**：页面默认全展开，点击=折叠——判据按真实行为写（open true→false），不臆造「展开」。