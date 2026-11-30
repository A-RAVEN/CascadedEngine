# Proposal: imgui-asset-browser

## Why

资产浏览器是 ImGui 编辑器路线的第一个真实网页面板。spike（`imgui-webview-spike`，已归档）已钉死两个硬点：网页像素经 CapturePreview 桥进 ImGui 窗、输入经 CDP 转发进网页。现有资产浏览器是 WebView2 壳编辑器底部 dock 面板：`EditorService`（C# HttpListener + WebSocket）供数据、`EditorWeb/assets.html` 前端、协议 v1（list-assets/assets-changed、AssetEntry={path,kind}）。**后端数据路径与前端都不改**——把同一个 assets.html 用 spike 宿主栈嵌进 ImGui dock 窗就是移植。

经五面对抗审查（19 claim）修正的关键事实：① 页面**无文件选中交互**（assets.ts 全文无 selected，唯一监听是刷新按钮）；② 目录**默认全展开**（`details.open=true` 无条件），点击是折叠不是展开；③ DockBuilder 窗口名单是 **C++ 写死**的，新窗必须登记；④ assets-changed **不是磁盘监听推送**（只在 list-assets 处理时广播），刷新验证必须走「点刷新→重列」；⑤ 真实内容根**不能被测试写入**（用临时 fixture 根做写测试）。

## What Changes

- **EditorService 仅后端模式**（门控 `CASCADED_EDITOR_SHELL`，默认 on）：off 时监听/协议/源显示照常、不建 WebView2 壳；off 模式有正就绪读数（state=running 不依赖窗）；门控进测试环境清理清单（残留 =off 会让四个既有用例超时）。**配套 MODIFIED `editor-window-panel`**：壳创建挂到 SHELL=on 条件。
- **通用 `WebViewPanelHost` 提炼**（从 WebViewSpikeHost）：传输层（离屏子窗/CapturePreview 桥/CDP 输入/导航 **4xx/5xx 一律失败**）+ 每面板配置（URL/尺寸/UDF/门控前缀/**握手脚本/oracle 解析/读数 writer**——spike 写死的 #btn 脚本不外泄）。消费方同步改：`WebViewPanelProbe` 改用通用宿主（spike 零回归＝稳定键集），新 `AssetBrowserProbe`，`Host.cs` Tick/Shutdown 挂两个探针（漏挂则控制器/UDF 不关）。
- **资产浏览器 ImGui 窗**：`SceneView("资产浏览器", id, tex)` 单调用（三参，内部自带 Begin/End）；**C++ DockBuilder 名单加「资产浏览器」→ 底部独立节点**（不与 Console 同节点页签——页签只有选中页渲染）；尺寸写死 480x320。
- **可点面＝折叠/刷新/滚动**（页面真实交互）：点击文件夹 `details.open` true→false（折叠，oracle=open 属性+可见行数减）；临时 fixture 根写新文件→点刷新→新条目出现（重列+广播端到端），删后刷新→消失；**不做文件选中**（页面没有）。
- **点击走完整转发链**：oracle 元素矩形→换算 ImGui 内容区坐标→注入 io 鼠标→探针 CDP 转发（不直发 CDP 绕过）。
- **测试双根**：显示/目录名判据用**真实 CAResources 只读**（不写）；刷新/WS 判据用**临时 fixture 根**（镜像结构，写完 remove_all，既有 TestEditorAssetBrowser 模式）。端口新选 184xx（实测 0 命中、低于动态端口起点 49152）。
- **后置**：生产编辑器接入、检查器/层级面板、文件选中（需前端加交互，另立批）、键盘、GraphicsCapture、resize、零拷贝。

## Capabilities

### New Capabilities
- `imgui-asset-browser`: 资产浏览器作为 ImGui dock 窗内嵌网页——EditorService 仅后端供数、通用 WebView 面板宿主（CapturePreview 桥 + CDP 输入 + 可配 oracle）、真实内容根只读资产树（目录写死期望）+ 临时根刷新/WS 端到端；assets.html/协议/前端零改动。

### Modified Capabilities
- `editor-window-panel`: 壳窗创建从无条件 MUST 改为 `CASCADED_EDITOR_SHELL=on`（默认）时 MUST；off 时允许仅后端运行（监听/协议照常、无壳窗无控制器、有正就绪读数）。

## Impact

- `Scripting/Managed/Editor/`：EditorService 仅后端门控 + off 就绪读数；`WebViewPanelHost` 通用宿主（新）；`WebViewPanelProbe` 改用通用宿主；新 `AssetBrowserProbe`；`Host.cs` Tick/Shutdown 挂点。
- `IMGUIContext/IMGUIContext.cpp`：DockBuilder 名单加「资产浏览器」（底部独立节点）——**用机制不加机制**，但是 C++ 产品代码改动。
- `Test/GPUBackendTester/`：新独立用例 TestImGuiAssetBrowser；`CASCADED_EDITOR_SHELL` 进环境清理清单。
- `openspec/specs/editor-window-panel/spec.md`：MODIFIED 同步。
- `docs/testing.md`：清单加用例。
- **不改**：assets.html / assets.ts / 协议 v1 / EditorService 数据路径 / WebView2 壳编辑器默认行为 / 绑定面 / DockBuilder 机制本身。

## 风险与未知

- **提炼重构面**：WebViewSpikeHost 拆分动到 spike 探针——spike 零回归（稳定键集：通过/失败集合+capture/click/nav 键，排除帧号/耗时/UDF 收尾）作判据。
- **页面块形适配**：assets.html 已自适应（body 100%+flex-wrap+overflow:auto），480x320 块形窗预期可直接渲染；不预设 CSS 改动（前端零改动），若实测布局破再另立批。
- **off 模式误用**：门控残留 =off 会让依赖壳的用例超时——进环境清理清单 + off 正就绪读数双重防。
- **临时根保真**：fixture 根镜像真实结构（Game/GameEntry.cs、Shaders/*.slang、Images/*.png），目录名判据与真实根一致；写测试不碰仓库 CAResources。