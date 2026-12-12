## MODIFIED Requirements

### Requirement: ImGui 壳必须显示场景与资产浏览器且拖出原生窗口

ImGui 壳 MUST 含：SceneView 窗（id=0，有注册时显示工程写入宿主可采样外部纹理的画面，无注册时保持空视口，尺寸 1:1 跟随内容区）、资产浏览器窗（id=1，CEF 实时面板，展示当前工程的真实目录与条目数）、Hierarchy 窗、Console 窗、Inspector 窗（沿用既有名称，选择实体时可编辑 Position，无选择时提示如何打开场景或选择对象）。**默认布局 MUST 为 Unity 风格**（用户 2026-12-05 裁定「给我参考unity做」；结构参照 Unity 官方手册默认布局）：Hierarchy 通高左栏、Inspector 通高右栏、SceneView 居中、底部单节点内资产浏览器与 Console 同节点页签且**默认选中资产页签**（显式设节点选中页签，不依赖 Begin 顺序兜底）；栏宽比例：左 0.25（既有值）、右=根宽 0.25（拆分比例 1/3，对称）、底 0.55（既有值），左右栏宽 MUST 相等（±1 物理像素）。默认态读数 MUST 满足：`shell_dock_node_asset==shell_dock_node_console`、`cef_tab_visible=1`、Hierarchy 矩形在左、Inspector 矩形在右、SceneView 居中。真实鼠标 MUST 可点资产树（完整转发链，details.open 变化）；拖资产浏览器出主窗 MUST 生成新平台视口（红态：拖拽不生成视口判红）；拖回经 ImGui 原生停靠并入目标节点。

#### Scenario: 四区布局与页签默认态

- **WHEN** imgui 壳起来后读窗口矩形与节点读数
- **THEN** Hierarchy 在左栏、Inspector 在右栏、SceneView 居中、左右栏宽相等（±1px）；资产与 Console 节点 ID 相等且 `cef_tab_visible=1`；显式装入网格验收工程并打开已知场景时，SceneView 区域的实体内部和背景 MUST 与夹具预期颜色匹配（容差 ±2，多点采样）；资产树 MUST 与当前工程清单一致，网格夹具含 Shaders/Game/Images；**红态：底部改回双独立节点则同节点值断言判红；默认选中落到 Console 则 `cef_tab_visible=1` 值断言判红；Inspector 不 Begin 则右栏断言判红；右栏比例错（左右不等宽）则对称断言判红**

#### Scenario: 切 Console 页签

- **WHEN** 真实鼠标点底部 Console 页签
- **THEN** Console 可见、`cef_tab_visible=0`、资产面板输入隔离生效（既有机制）；点回资产页签恢复

#### Scenario: 点资产树折叠

- **WHEN** 在含 Shaders 目录的测试工程中用真实鼠标点击该目录行
- **THEN** 该目录 details.open MUST true→false（经完整转发链，非直发 CDP）

#### Scenario: 拖拽出原生窗口

- **WHEN** 真实鼠标拖资产浏览器标签出主窗边界
- **THEN** 平台视口数 MUST +1（新原生 OS 窗口）；拖回 MUST 经 ImGui 原生停靠机制还原（下一帧生效）

### Requirement: 集成用例必须注册且视觉验收给用户看

包含场景画面的截图验收 MUST 显式装入示例工程。

`TestEditorImGuiShell` MUST 注册进 GPUBackendTester `--list`、`--test` 分派、`docs/testing.md` 清单与回归清单。交互模式 MUST 可持续运行供截图；PrintWindow 抓主窗 MUST 见 SceneView 场景、资产树（写死特征），截图 MUST 用 present 展示给用户（AGENTS §2 规则）。

#### Scenario: 用例注册齐全

- **WHEN** 检查 GPUBackendTester --list、--test 分派、docs/testing.md、回归清单
- **THEN** TestEditorImGuiShell MUST 四处都在（缺一处判红）

#### Scenario: 截图见三面板并给用户看

- **WHEN** 交互模式 PrintWindow 抓窗 read_image 核对并 present 给用户
- **THEN** MUST 见已打开场景中的夹具网格、资产树目录名与 GameEntry.cs（写死，非「有内容」恒真），且截图经 present 展示给用户
