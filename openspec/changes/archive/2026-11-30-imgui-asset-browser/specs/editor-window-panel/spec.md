## MODIFIED Requirements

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
