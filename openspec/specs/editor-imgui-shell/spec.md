# editor-imgui-shell Specification

## Purpose

ImGui docking 壳作为生产编辑器的第一切片（本能力由 `editor-imgui-shell` 落地并归档）：`CASCADED_EDITOR_UI=imgui` 时由 C++ 帧宿主每帧驱动门控 docking 帧循环并经 `SetFrameCallback` 回调 C# `ImGuiEditorShell`，壳内六个窗（SceneView / 资产浏览器 / Hierarchy / Console / Inspector 与 dock 主机）真实出现（六窗与 Unity 风格默认布局由 `editor-unity-layout` 落地：左 Hierarchy / 右 Inspector / 中 SceneView / 底部资产+Console 同节点页签）；SceneView 走外部纹理跨图路径渲占位三角，资产浏览器窗嵌网页（CEF 实时帧），交互节奏为 SceneView 每帧渲，消息泵判据用 `IsHungAppWindow`；真实鼠标可点资产树，资产浏览器可拖出成平台视口并拖回。webview（默认）路径零回归，imgui 时 EditorService 走仅后端（SHELL=off）供数。真实检查器内容、命令协议、真场景框架、键盘/IME 不在本能力内。
## Requirements
### Requirement: 编辑器必须有 C++ ImGui 帧宿主驱动门控帧循环

`CASCADED_EDITOR_UI=imgui` 时，编辑器载体 MUST 初始化 IMGUIContext 并每帧驱动门控 docking 帧循环（NewFrame→dockspace→OnFrame→Render→PrepareDrawData→Draw→Present→ExecuteGraph），经 SetFrameCallback 把 OnFrame 回调给 C# ImGuiEditorShell；同时开 `CASCADED_IMGUI_DOCKING_FRAME=1`。webview（默认）MUST NOT 初始化该帧宿主（零回归）。ImGui 壳的六窗（SceneView/资产浏览器/Hierarchy/Console/Inspector + dock 主机）MUST 真实出现并可读数。

#### Scenario: imgui 壳帧宿主驱动六窗

- **WHEN** UI=imgui 起编辑器跑若干帧
- **THEN** OnFrame 每帧被调（帧号递增）、ImGui 六窗存在（读数可核）、呈现正常；**红态：无帧宿主（OnFrame 不调）则六窗不存在判红**

#### Scenario: webview 默认无帧宿主

- **WHEN** 不设 UI 门控起编辑器
- **THEN** ImGui 壳 MUST NOT 被创建（负控：壳窗不存在），WebView2 壳行为零差异

### Requirement: ImGui 壳必须显示场景与资产浏览器且拖出原生窗口

ImGui 壳 MUST 含：SceneView 窗（id=0，有注册时显示工程写入宿主可采样外部纹理的画面，无注册时保持空视口，尺寸 1:1 跟随内容区）、Game 窗（id=2，停靠于中央节点与 SceneView 同节点页签，按需显示 `ViewportPurpose.Game` 预览与默认内嵌试玩画面）、资产浏览器窗（id=1，CEF 实时面板，展示当前工程的真实目录与条目数）、Hierarchy 窗、Console 窗、Inspector 窗（聚焦当前选中实体或资产的属性编辑）。**默认布局 MUST 为 Unity 风格**（结构参照 Unity 官方手册默认布局）：Hierarchy 通高左栏、Inspector 通高右栏、中央节点内 SceneView 与 Game 同节点页签且**默认选中 SceneView 页签**（显式设节点选中页签，不依赖 Begin 顺序兜底）、底部单节点内资产浏览器与 Console 同节点页签且**默认选中资产页签**；栏宽比例：左 0.25（既有值）、右=根宽 0.25（拆分比例 1/3，对称）、底 0.55（既有值），左右栏宽 MUST 相等（±1 物理像素）。默认态读数 MUST 满足：`shell_dock_node_asset==shell_dock_node_console`、`cef_tab_visible=1`、Hierarchy 矩形在左、Inspector 矩形在右、SceneView 居中且默认可见。真实鼠标 MUST 可点资产树（完整转发链，details.open 变化）；拖资产浏览器或 Game 页签出主窗 MUST 生成新平台视口（红态：拖拽不生成视口判红）；拖回经 ImGui 原生停靠并入目标节点。

#### Scenario: 四区布局与页签默认态

- **WHEN** imgui 壳起来后读窗口矩形与节点读数
- **THEN** Hierarchy 在左栏、Inspector 在右栏、SceneView 居中且默认选中（`Game` 同在中央节点且初始未选中）、左右栏宽相等（±1px）；资产与 Console 节点 ID 相等且 `cef_tab_visible=1`；显式装入网格验收工程并打开已知场景时，SceneView 区域的实体内部和背景 MUST 与夹具预期颜色匹配（容差 ±2，多点采样）；资产树 MUST 与当前工程清单一致，网格夹具含 Shaders/Game/Images；**红态：底部改回双独立节点则同节点值断言判红；默认选中落到 Console 或 Game 则默认页签值断言判红；Inspector 不 Begin 则右栏断言判红；右栏比例错（左右不等宽）则对称断言判红**

#### Scenario: 切 Console 页签

- **WHEN** 真实鼠标点底部 Console 页签
- **THEN** Console 可见、`cef_tab_visible=0`、资产面板输入隔离生效（既有机制）；点回资产页签恢复

#### Scenario: 点资产树折叠

- **WHEN** 在含 Shaders 目录的测试工程中用真实鼠标点击该目录行
- **THEN** 该目录 details.open MUST true→false（经完整转发链，非直发 CDP）

#### Scenario: 拖拽出原生窗口

- **WHEN** 真实鼠标拖资产浏览器标签出主窗边界
- **THEN** 平台视口数 MUST +1（新原生 OS 窗口）；拖回 MUST 经 ImGui 原生停靠机制还原（下一帧生效）

### Requirement: 交互节奏必须不饿死消息泵且有读数通道

SceneView MUST 每帧渲；资产面板为 CEF 实时帧（实时性/输入延迟判据由 `cef-webview` 能力承载，快照捕获机制与 `CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 已随 `cef-realtime-web-panel` 退役删除）。连续交互后 `IsHungAppWindow==0`。ImGui 壳 MUST 有读数文件（六窗存在/各内容区/平台视口数/消息泵计数/`cef_tab_visible`/`shell_dock_node_asset`/`shell_dock_node_console`），缺一键判红。门控键 MUST 进全部环境清理守卫；CEF 面板 MUST 有关停落点（CefPanelHost 关闭+UDF 残留检查）。

#### Scenario: 连续交互不未响应

- **WHEN** 连续模拟输入持续 6 秒
- **THEN** `IsHungAppWindow(主窗)==0` 且帧号持续递增、消息泵计数持续增长

#### Scenario: 读数通道与守卫

- **WHEN** imgui 壳运行中读数并检查清理清单
- **THEN** 读数含六窗/内容区/平台视口/泵计数/页签可见性/节点 ID 键（缺一键判红）；`CASCADED_EDITOR_UI` 在全部环境清理守卫

### Requirement: 集成用例必须注册且视觉验收给用户看

包含场景画面的截图验收 MUST 显式装入示例工程。

`TestEditorImGuiShell` MUST 注册进 GPUBackendTester `--list`、`--test` 分派、`docs/testing.md` 清单与回归清单。交互模式 MUST 可持续运行供截图；PrintWindow 抓主窗 MUST 见 SceneView 场景、资产树（写死特征），截图 MUST 用 present 展示给用户（AGENTS §2 规则）。

#### Scenario: 用例注册齐全

- **WHEN** 检查 GPUBackendTester --list、--test 分派、docs/testing.md、回归清单
- **THEN** TestEditorImGuiShell MUST 四处都在（缺一处判红）

#### Scenario: 截图见三面板并给用户看

- **WHEN** 交互模式 PrintWindow 抓窗 read_image 核对并 present 给用户
- **THEN** MUST 见已打开场景中的夹具网格、资产树目录名与 GameEntry.cs（写死，非「有内容」恒真），且截图经 present 展示给用户
