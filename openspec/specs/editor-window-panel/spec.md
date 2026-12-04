# editor-window-panel

## Purpose

网页编辑器首切片：单窗口分栏壳、本机服务线程边界、对象编号与失效、协议 v1、命令级撤销、scene view 渲染与 backbuffer 展示证明、C++ 读回往返验收。

## Requirements

### Requirement: 编辑器服务必须守住监听线程与主线程的边界
编辑器服务（`Scripting/Managed/Editor/`，同 Scripting.Managed 程序集，`CASCADED_EDITOR=1` 门控）MUST 只有一个后台监听线程负责 HttpListener 接收、WebSocket 收帧、JSON 解析校验与入队；该线程 MUST NOT 调用任何引擎绑定 API。引擎调用 MUST 全部在主线程 `Host.Tick` drain 命令队列时执行；**结果 MUST 按 requestId 回发起客户端，事件 MUST 广播给所有已连接客户端**。`Host.Shutdown` MUST 停监听、关连接、join 线程、处置 WebView2，全部先于 hostfxr_close；**测试跑后清理 MUST 经 EditorService.Stop() 主动停服务（不依赖进程结束），隔离后续用例**。门控未设时 MUST 零行为：不建线程、不建窗口、不占端口、不打编辑器日志。

#### Scenario: 网络到达不提前改变引擎状态
- **WHEN** 客户端发送 set-title 命令、**确认监听线程已收帧入队（cmdRequest 计数递增）后**、主线程下一次 Tick drain 之前读取 C++ 侧目标窗口标题
- **THEN** 标题 MUST 仍是旧值；drain 之后 MUST 变为新值——MUST NOT 出现网络线程直接调用引擎导致的提前变更（先确认到达，排除"命令未到达"假阴）

#### Scenario: 默认关闭零行为
- **WHEN** 不设 CASCADED_EDITOR 跑现有全部 tester 用例
- **THEN** 17 用例 status MUST 全 pass；日志（test_output/*.log 与 stderr）grep「[编辑器]」MUST 0 命中；TcpClient 连 localhost:18390 MUST 失败（无监听）——MUST NOT 出现编辑器窗口、监听端口或编辑器日志行

#### Scenario: 关闭顺序先于运行时关闭
- **WHEN** 引擎关闭触发 Host.Shutdown
- **THEN** 监听线程 MUST 已 join、WebSocket MUST 已关、WebView2 MUST 已处置，之后才 hostfxr_close；MUST NOT 出现运行时关闭后监听线程仍访问托管对象

### Requirement: 编辑器对象编号必须可失效且失效后零原生调用
服务 MUST 以单调递增整数编号登记其创建的目标窗口（首切片一个，编号从 1），编号不复用；面板是同一窗口的子 HWND，MUST NOT 有第二个登记对象。**失效检测 MUST 靠每帧 WindowShouldClose 轮询**（CloseWindow 只设 shouldClose 标志、不派发 close 回调，C# 租约无存活查询入口——实测核实）：轮询为真 MUST 使编号失效、移出注册表并广播 object-invalidated 事件。对未知编号的命令 MUST 返回 E_UNKNOWN_OBJECT，对已失效编号的命令 MUST 返回 E_OBJECT_INVALIDATED，两者 MUST 零原生引擎调用（以托管原生调用计数器读数为判据；**计数器 MUST 有正控：真实命令使计数递增证明计数器接上，增量 0 断言才有意义**）。

#### Scenario: 外部关闭目标后旧编号报失效
- **WHEN** C++ 侧在编辑器服务之外 CloseWindow 关闭目标窗口，下一帧轮询后客户端再用旧编号发命令
- **THEN** MUST 先收到 object-invalidated 事件，命令结果 MUST 为 E_OBJECT_INVALIDATED，进程 MUST NOT 崩溃，原生调用计数增量 MUST 为 0（此前正控已证明计数器递增）

#### Scenario: 未知编号不触碰引擎
- **WHEN** 客户端用从未存在的编号发 set-title
- **THEN** 结果 MUST 为 E_UNKNOWN_OBJECT，目标窗口状态 MUST 不变，原生调用计数增量 MUST 为 0

### Requirement: 命令协议 v1 必须以 PROTOCOL.md 为唯一事实源
协议 MUST 为 JSON 文本帧：hello/welcome 握手携带 protocolVersion（当前 1），版本不符 MUST 回 E_PROTOCOL_VERSION 并关连接；命令（get-object / list-objects / set-title / set-size / undo / **list-assets**）携带 requestId，**对象作用域命令**（get-object / set-title / set-size / undo）另携带 objectId，**非对象作用域命令**（list-objects / list-assets）无 objectId 也合法；结果携带 requestId 与 ok/value 或 error{code,message}，**按 requestId 回发起客户端**；事件（object-changed / object-invalidated / **assets-changed**）广播给所有已连接客户端（assets-changed 无 objectId）。set-size 的宽 MUST > 面板宽、高 MUST > dock 高（默认 240，否则视口高 = 高 − dock 高 ≤ 0），否则 E_INVALID_ARG。错误码 MUST 限于 E_PROTOCOL_VERSION / E_UNKNOWN_OBJECT / E_OBJECT_INVALIDATED / E_INVALID_ARG / E_UNDO_EMPTY / E_BAD_MESSAGE / **E_ASSET_ROOT**（资产根不可用：门面未绑/根非法/目录不存在/枚举 IO 错误）。形状错或未知命令 MUST 回 E_BAD_MESSAGE 且不入引擎队列。`Scripting/Managed/Editor/PROTOCOL.md` MUST 是 C# 与 TS 两侧类型的唯一事实源，两侧逐字段镜像。协议版本保持 1（命令/事件/错误码加法扩展，既有五条命令与六条错误码的形状与语义不变）。

#### Scenario: 协议版本不符被拒绝
- **WHEN** 客户端 hello 携带 protocolVersion=999
- **THEN** MUST 收到 E_PROTOCOL_VERSION 错误且连接被关闭；MUST NOT 进入命令处理

#### Scenario: 形状错不入引擎队列
- **WHEN** 客户端发送缺 requestId 或未知 command 名的消息
- **THEN** MUST 回 E_BAD_MESSAGE，原生调用计数增量 MUST 为 0

#### Scenario: 改尺寸参数非法被拒
- **WHEN** set-size 携带 width≤面板宽（含 0/负数，视口宽将≤0）或 height≤dock 高（含 0/负数，视口高将≤0）
- **THEN** MUST 回 E_INVALID_ARG，目标窗口尺寸 MUST 不变，零原生调用

#### Scenario: 非对象作用域命令无 objectId 合法
- **WHEN** 客户端发 list-objects 或 list-assets（不带 objectId）
- **THEN** MUST 正常处理（list-assets 回资产条目数组），MUST NOT 因缺 objectId 回 E_BAD_MESSAGE

### Requirement: 编辑器必须是引擎创建的单窗口分栏壳
**当 `CASCADED_EDITOR_SHELL=on`（默认）时**，服务 MUST 用 NewWindow 创建**一个**原生窗口（登记为对象 1，即 scene view），壳内 MUST 为**三分区**铺满客户区（仍单壳窗口，MUST NOT 出现第二个壳窗口）：① **场景视口**（左上）原生渲染占位，宽 = 客户区宽 − 面板宽、高 = 客户区高 − dock 高，经 SetViewPort/SetScissor（糖层 additive 重载、既有整目标默认不变且有正控判据）；② **对象检查器**（右上）WebView2 以子 HWND 嵌入右侧面板条（**面板宽默认 320，CASCADED_EDITOR_PANEL_WIDTH 可配，范围 1..客户区宽−1，README 配置表登记**；GetNativeWindowHandle 返回 HWND*，须再解引用取 HWND 值），控制器 Bounds = (ViewportWidth, 0, PanelWidth, ClientHeight − DockHeight)；③ **资产浏览器 dock**（底部通栏）**第二个 WebView2 控制器**，Bounds = (0, ClientHeight − DockHeight, ClientWidth, DockHeight)，加载独立资产浏览器页面（**dock 高默认 240，CASCADED_EDITOR_DOCK_HEIGHT 可配，范围 1..客户区高−1，上界校验与越界禁用照面板宽先例 EditorWindow.cs:248-251，README 配置表登记**；运行期固定）。窗口尺寸变化 MUST 同步两个子 HWND 布局、两个控制器 Bounds 与视口区域，并按新视口区域（高 = ClientHeight − DockHeight）重建捕获目标与图；**窗口关闭经每帧 WindowShouldClose 轮询发现** MUST 失效对象并处置两个控制器。WebView2 UI 线程路径 MUST 由实测探针决定并在读数行标明模式（0.2 实测 main-thread 成立，专用 UI 线程回退保留为防御），托管读数行 MUST 含面板矩形、视口区域与 dock 矩形。WebView2 运行时缺失或任一控制器创建失败 MUST 明确报错并禁用编辑器（停服务线程），进程 MUST NOT 崩溃；**MUST 提供构造开关 CASCADED_EDITOR_SELFTEST=no-runtime 强制走运行时缺失路径（于 NewWindow 前返回，覆盖运行时缺失）、CASCADED_EDITOR_SELFTEST=no-dock-controller 强制走「运行时正常、第二控制器创建失败」路径（no-runtime 不覆盖此分支）供红态实测**。第二控制器失败/导航失败 MUST 经独立 Error/导航检查通道触发禁用（就绪读数行含 dock 控制器字段）；窗口关闭 MUST 处置两个控制器。面板或 dock 静态资源缺失 MUST 返回明确错误页说明原因并写日志，MUST NOT 静默；**assets.html 单独缺失（index.html 在）MUST 返回错误页而非 404 纯文本，dock 导航判据 MUST 把 4xx 当失败**。**当 `CASCADED_EDITOR_SHELL=off` 时**（imgui-asset-browser 引入的仅后端模式）：服务 MUST 保持 HTTP/WS 监听、`list-assets`/`assets-changed` 协议与源显示注册照常，MUST NOT 创建壳窗与 WebView2 控制器，且 MUST 有正就绪读数（state=running 不依赖窗非空、读数含 shell=off 标记，MUST NOT 停在 starting 与「还没建好」同形）；该门控 MUST 进测试环境清理清单（残留 =off 会使依赖壳的用例超时）。

#### Scenario: 三分区同窗铺满客户区
- **WHEN** 编辑器开启后读取窗口计数与托管读数行
- **THEN** GetWindowCount 增量 MUST 为 1，读数行 MUST 含面板矩形、视口区域与 dock 矩形且三者铺满客户区（视口左上 + 检查器右上 + dock 底部通栏）——MUST NOT 出现第二个壳窗口

#### Scenario: 单窗口尺寸同步
- **WHEN** C++ 侧 SetWindowSize 修改该窗口尺寸
- **THEN** 托管读数行 MUST 显示两个控制器 Bounds 与视口区域同步为新三分区布局

#### Scenario: 运行时缺失明确禁用
- **WHEN** 设 CASCADED_EDITOR_SELFTEST=no-runtime 强制走运行时缺失路径（或真实运行时不可用）
- **THEN** MUST 有明确错误日志且编辑器禁用，进程 MUST NOT 崩溃；错误码 MUST 与端口冲突/数据目录失败可区分

#### Scenario: 第二控制器创建失败明确禁用
- **WHEN** 设 CASCADED_EDITOR_SELFTEST=no-dock-controller（运行时正常、第一控制器建成、第二控制器创建失败）
- **THEN** MUST 有明确错误日志且编辑器禁用，进程 MUST NOT 崩溃；就绪读数行 MUST 反映 dock 控制器失败（非仅第一控制器 controller=1/nav=1 即判就绪）

#### Scenario: 资源缺失明确错误页
- **WHEN** bin/editor-web/ 无面板或 dock 资源时请求对应页（含 index.html 在而 assets.html 单独缺失）
- **THEN** MUST 返回说明"资源未构建"的错误页并写日志，MUST NOT 静默 404 纯文本或空白；dock 导航 MUST 把 4xx 当失败

#### Scenario: 仅后端模式（SHELL=off）供数且无壳
- **WHEN** 设 CASCADED_EDITOR_SHELL=off 起服务并请求 list-assets
- **THEN** MUST 返回真实条目、无壳窗无 WebView2 控制器、就绪读数 state=running 且含 shell=off；**红态：off 仍建壳则窗口枚举判红；读数停 starting 判红**

### Requirement: 撤销必须覆盖改标题与改尺寸且失效对象报错
每对象 MUST 有单层 undo 槽：set-title/set-size 成功执行时记录旧值；undo MUST 经同一执行路径重放旧值并产生 object-changed 事件，随后清槽。空槽 undo MUST 回 E_UNDO_EMPTY；失效对象 undo MUST 回 E_OBJECT_INVALIDATED。

#### Scenario: 撤销恢复旧标题
- **WHEN** set-title 把标题从 A 改为 B 后发送 undo
- **THEN** C++ 侧读回标题 MUST 为 A，且收到 object-changed 事件；再 undo MUST 回 E_UNDO_EMPTY

#### Scenario: 失效对象撤销报错
- **WHEN** 目标窗口已失效后发送 undo
- **THEN** MUST 回 E_OBJECT_INVALIDATED，零原生调用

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

### Requirement: 首切片往返必须以 C++ 读回为验收
set-title/set-size 命令成功结果返回后，C++ 侧对同一目标窗口 GetWindowName/GetWindowSize 的读回 MUST 与请求值逐字/逐值相同；结果 MUST 来自真实执行而非本地乐观显示。tester MUST 新增 TestEditorWindowPanel 用例以进程内 WebSocket 客户端覆盖上述往返与全部负向场景，**注册在 TestCSharpWindowCallbacks 之前**（该用例后托管关闭，编辑器用例须在其前跑），docs/testing.md 清单 MUST 同步。

#### Scenario: 改标题 C++ 读回逐字相同
- **WHEN** 客户端 set-title 为本次测试生成的唯一字符串并收到 ok 结果
- **THEN** C++ 侧 GetWindowName 读回 MUST 与该字符串逐字相同

#### Scenario: 改尺寸 C++ 读回相等
- **WHEN** 客户端 set-size 为与当前不同的合法宽高并收到 ok 结果
- **THEN** C++ 侧 GetWindowSize 读回的宽和高 MUST 等于请求值
