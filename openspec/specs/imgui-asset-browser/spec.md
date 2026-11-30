# imgui-asset-browser Specification

## Purpose

资产浏览器作为 ImGui dock 窗内嵌网页的移植切片（本能力由 `imgui-asset-browser` 落地并归档）：同一个
`EditorWeb/assets.html` 经 spike 钉死的宿主栈（CapturePreview 像素桥 + CDP 鼠标转发）嵌进 ImGui 编辑器
底部的「资产浏览器」窗，数据仍由 `EditorService` 的 `list-assets`/`assets-changed` 协议 v1 供给，
`assets.html`/`assets.ts`、协议与数据路径零改动。宿主从 spike 的写死实现提炼为通用
`WebViewPanelHost`：传输层（离屏子窗 / CapturePreview 桥 / CDP 输入 / 导航 4xx/5xx 一律失败）与每面板
配置（URL / 尺寸 / UDF / 门控前缀 / 握手脚本 / oracle 解析 / 读数 writer）分离。资产树判据由
`ExecuteScriptAsync` 读页面真实值构成 oracle（条目数、顶层目录名、`details.open`、可见行数）；可点面只
覆盖页面真实存在的折叠 / 刷新 / 滚动，点击必须走「oracle 元素矩形 → ImGui 内容区坐标 → io 鼠标注入 →
探针 CDP 转发」完整链，不直发 CDP 绕过。显示判据用真实 `CAResources` 只读根（顶层目录含
Shaders/Game/Images、条目数 ==30，即 29 文件 + 1 条 source-omitted 标记，`SOURCE_DISPLAY=on` 口径；off
则 29）；刷新与 WS 端到端判据用临时 fixture 根（镜像结构、写后 remove_all、仓库零写入）。
`EditorService` 增加仅后端模式 `CASCADED_EDITOR_SHELL=off`：跳过 WebView2 壳窗与控制器，保留 HTTP/WS
监听、`list-assets`/`assets-changed` 协议与源显示注册，并有 state=running + shell=off 正就绪读数（默认
on 零回归），壳创建条件相应写进 `editor-window-panel` 规范。**不在本能力内**：文件选中（页面无此交互，
要加需前端另立批）、生产编辑器接入、检查器 / 层级面板、键盘 / IME、GraphicsCapture、窗口 resize 跟随、
零拷贝、多面板并存。

## Requirements

### Requirement: EditorService 仅后端模式必须有正就绪读数且默认零回归

MUST 有门控 `CASCADED_EDITOR_SHELL`（默认 on）：off 时 HTTP/WS 监听、`list-assets`/`assets-changed` 协议、源显示注册照常，不创建 WebView2 壳窗与控制器，且 MUST 有正就绪读数（state=running 不依赖窗非空、读数含 shell=off 标记）；on 时行为与现状完全一致。门控 MUST 进测试环境清理清单。off 时 HTTP `list-assets` MUST 返回真实条目且无壳窗无控制器（枚举可核）。

#### Scenario: 仅后端供数有正读数

- **WHEN** `CASCADED_EDITOR_SHELL=off` 起服务并请求 `list-assets`
- **THEN** MUST 返回真实条目、无壳窗无 WebView2 控制器、就绪读数 state=running 且含 shell=off；**红态：off 仍建壳则窗口枚举判红；无正读数（永远 starting）判红**

#### Scenario: 默认 on 不回归

- **WHEN** 不设门控跑 TestEditorWindowPanel
- **THEN** 壳窗/双控制器/协议行为 MUST 与基线零差异

### Requirement: 通用宿主必须传输与面板配置分离且 spike 零回归

MUST 有 `WebViewPanelHost`：传输层（离屏子窗/CapturePreview 桥/CDP 输入/导航 **4xx/5xx 一律失败**）+ 每面板配置（URL/尺寸/UDF/门控前缀/握手脚本/oracle 解析/读数 writer）。`WebViewPanelProbe` MUST 改用它并保留 spike 读数键；`Host.cs` Tick/Shutdown MUST 挂全部探针。spike 用例零回归判据=**稳定键集**（通过/失败集合+capture/click/nav 键，排除帧号/耗时/UDF 收尾）。

#### Scenario: spike 零回归稳定键集

- **WHEN** 提炼后跑 TestImGuiWebViewPanel 绿/红全序列
- **THEN** 通过/失败集合与 capture/click/nav 键 MUST 与归档基线一致（帧号/耗时/UDF 收尾不比对）

#### Scenario: 导航失败含 5xx

- **WHEN** 导航目标返回 503（页面未构建错误页）
- **THEN** 宿主 MUST 判导航失败并显式报错，MUST NOT 当成功继续

### Requirement: 资产浏览器 ImGui 窗必须显示真实资产树且可点走完整转发链

MUST 有「资产浏览器」窗（`SceneView("资产浏览器", id, tex)` 单调用）经 C++ DockBuilder 名单登记进**底部独立节点**（不与 Console 同页签）。显示（真实 CAResources 只读）：顶层目录 MUST 含 Shaders/Game/Images，条目数==30（SOURCE_DISPLAY=on 口径：29 文件+1 source-omitted）。可点面=折叠/刷新/滚动（页面无文件选中交互，本批不做）；点击 MUST 走「oracle 元素矩形→ImGui 内容区坐标→io 鼠标注入→探针 CDP 转发」完整链，MUST NOT 直发 CDP 绕过。oracle MUST 为 ExecuteScript 读页面真实值（条目数/顶层目录名/details.open/可见行数）。

#### Scenario: 真实资产树可见

- **WHEN** headless 起仅后端服务（真实根）+资产浏览器窗
- **THEN** oracle 读顶层目录 MUST 含 Shaders/Game/Images、条目数==30；**红③：显式白底页则区域像素=(255,255,255) 且读不到这些目录名（双条件）**

#### Scenario: 点击折叠走转发链

- **WHEN** 按 oracle 矩形把 io 鼠标移到 Shaders 行并点击（探针转发）
- **THEN** 该目录 `details.open` MUST true→false 且可见行数减少；**红②：不转发则 open 不变**

#### Scenario: 刷新与 WS 端到端（临时根）

- **WHEN** 临时 fixture 根（镜像结构）写入 `Shaders/__probe__.slang` 后点刷新
- **THEN** 列表 MUST 出现该条目（重列+广播端到端）；删除后点刷新 MUST 消失；仓库 CAResources MUST 零写入（git status 可核）

### Requirement: 移植必须交互可见且截图验收

交互 HOLD 模式 MUST 持续显示资产浏览器窗内真实资产树；PrintWindow 抓窗截图 MUST 见真实目录名与真实文件名（写死：Shaders/Game/Images + GameEntry.cs）。

#### Scenario: 截图见真实资产树

- **WHEN** 交互 HOLD 模式 PrintWindow 抓窗 read_image 核对
- **THEN** MUST 见 Shaders/Game/Images 目录与 GameEntry.cs（写死，非「有内容」恒真）
