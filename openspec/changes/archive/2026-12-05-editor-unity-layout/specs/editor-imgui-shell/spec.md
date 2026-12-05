# editor-imgui-shell 增量

## MODIFIED Requirements

### Requirement: 编辑器必须有 C++ ImGui 帧宿主驱动门控帧循环

`CASCADED_EDITOR_UI=imgui` 时，编辑器载体 MUST 初始化 IMGUIContext 并每帧驱动门控 docking 帧循环（NewFrame→dockspace→OnFrame→Render→PrepareDrawData→Draw→Present→ExecuteGraph），经 SetFrameCallback 把 OnFrame 回调给 C# ImGuiEditorShell；同时开 `CASCADED_IMGUI_DOCKING_FRAME=1`。webview（默认）MUST NOT 初始化该帧宿主（零回归）。ImGui 壳的六窗（SceneView/资产浏览器/Hierarchy/Console/Inspector + dock 主机）MUST 真实出现并可读数。

#### Scenario: imgui 壳帧宿主驱动六窗

- **WHEN** UI=imgui 起编辑器跑若干帧
- **THEN** OnFrame 每帧被调（帧号递增）、ImGui 六窗存在（读数可核）、呈现正常；**红态：无帧宿主（OnFrame 不调）则六窗不存在判红**

#### Scenario: webview 默认无帧宿主

- **WHEN** 不设 UI 门控起编辑器
- **THEN** ImGui 壳 MUST NOT 被创建（负控：壳窗不存在），WebView2 壳行为零差异

### Requirement: ImGui 壳必须显示场景与资产浏览器且拖出原生窗口

ImGui 壳 MUST 含：SceneView 窗（id=0，渲三红顶点三角+清屏 (0,0.5,0,1) 进外部纹理，尺寸 1:1 跟随内容区）、资产浏览器窗（id=1，CEF 实时面板，真实资产树含 Shaders/Game/Images，计数随资产批基线——当前 62）、Hierarchy 窗、Console 窗、**Inspector 占位窗**（窗口名用 C++ 名单既有 `Inspector` 契约、名单不新增，内容占位「未选中对象」，真实检查器内容留后续）。**默认布局 MUST 为 Unity 风格**（用户 2026-12-05 裁定「给我参考unity做」；结构参照 Unity 官方手册默认布局）：Hierarchy 通高左栏、Inspector 通高右栏、SceneView 居中、底部单节点内资产浏览器与 Console 同节点页签且**默认选中资产页签**（显式设节点选中页签，不依赖 Begin 顺序兜底）；栏宽比例：左 0.25（既有值）、右=根宽 0.25（拆分比例 1/3，对称）、底 0.55（既有值），左右栏宽 MUST 相等（±1 物理像素）。默认态读数 MUST 满足：`shell_dock_node_asset==shell_dock_node_console`、`cef_tab_visible=1`、Hierarchy 矩形在左、Inspector 矩形在右、SceneView 居中。真实鼠标 MUST 可点资产树（完整转发链，details.open 变化）；拖资产浏览器出主窗 MUST 生成新平台视口（红态：拖拽不生成视口判红）；拖回经 ImGui 原生停靠并入目标节点。

#### Scenario: 四区布局与页签默认态

- **WHEN** imgui 壳起来后读窗口矩形与节点读数
- **THEN** Hierarchy 在左栏、Inspector 在右栏、SceneView 居中、左右栏宽相等（±1px）；资产与 Console 节点 ID 相等且 `cef_tab_visible=1`；SceneView 区域背景 MUST=`(0,128,0)`、三角=`(255,0,0)`（容差 ±2 多点采样）；资产树 MUST=真实条目含 Shaders/Game/Images；**红态：底部改回双独立节点则同节点值断言判红；默认选中落到 Console 则 `cef_tab_visible=1` 值断言判红；Inspector 不 Begin 则右栏断言判红；右栏比例错（左右不等宽）则对称断言判红**

#### Scenario: 切 Console 页签

- **WHEN** 真实鼠标点底部 Console 页签
- **THEN** Console 可见、`cef_tab_visible=0`、资产面板输入隔离生效（既有机制）；点回资产页签恢复

#### Scenario: 点资产树折叠

- **WHEN** 真实鼠标点击 Shaders 目录行
- **THEN** 该目录 details.open MUST true→false（经完整转发链，非直发 CDP）

#### Scenario: 拖拽出原生窗口

- **WHEN** 真实鼠标拖资产浏览器标签出主窗边界
- **THEN** 平台视口数 MUST +1（新原生 OS 窗口）；拖回 MUST 经 ImGui 原生停靠机制还原（下一帧生效）
