## MODIFIED Requirements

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
