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

资产浏览器 ImGui 窗 MUST 显示真实 CAResources 资产树（30 条、顶层 Game/Images/Models/Shaders）。**转发链分两层（本 change 修订）**：
- **输入**（点击/滚轮/移动）：MUST 经 CEF 原生 `SendMouseClickEvent`/`SendMouseWheelEvent` 注入（坐标用主视口相对坐标系，含浮窗态换算）；MUST NOT 再走 WebView2 CDP `Input.dispatchMouseEvent` 合成输入。
- **oracle**（`details.open`/条目数/rects 等 DOM 读取）：MUST 经 CDP 读取（CEF 开 `--remote-debugging-port`，复用 AssetBrowserProbe 的读取链）；MUST NOT 要求 CEF 门面提供脚本求值。

纹理源 MUST 为 CEF 实时帧（`CefPanelHost`），MUST NOT 再经 WebView2 CapturePreview 快照。

#### Scenario: 点 Shaders 折叠走完整链

- **WHEN** 真实鼠标（SendInput 链）点击资产树 Shaders 节点
- **THEN** CEF 原生输入注入 → 页面折叠 → CDP oracle 读回 `details.open` 1→0；**红态：退回 WebView2 快照纹理或 CDP 合成输入判红**

#### Scenario: 实时帧可判

- **WHEN** 面板连续显示 ≥120 帧（D1a 动态测试页）
- **THEN** 帧计数器条纹连续前进（静态缓存帧无法伪造）；任何一帧纹理不更新 MUST 显式报错，MUST NOT 静默显示旧帧

### Requirement: 移植必须交互可见且截图验收

交互 HOLD 模式 MUST 持续显示资产浏览器窗内真实资产树；PrintWindow 抓窗截图 MUST 见真实目录名与真实文件名（写死：Shaders/Game/Images + GameEntry.cs）。

#### Scenario: 截图见真实资产树

- **WHEN** 交互 HOLD 模式 PrintWindow 抓窗 read_image 核对
- **THEN** MUST 见 Shaders/Game/Images 目录与 GameEntry.cs（写死，非「有内容」恒真）
