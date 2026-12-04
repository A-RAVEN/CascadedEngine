# editor-imgui-docking-sceneview 增量

## ADDED Requirements

### Requirement: 资产浏览器跨视口拖回必须经 ImGui 原生停靠完成，引擎不得自建兜底

浮在平台视口的**资产浏览器**被拖回主窗松手时，并入目标节点 MUST 由 ImGui 原生停靠机制完成（松手帧入队、下一帧 NewFrame 处理生效）；引擎 MUST NOT 自建任何兜底停靠/布局重建动作（历史两层兜底均已实测失败：吞落点意图、与原生请求竞态崩溃——docs/failed-approaches.md）。引擎 MUST 保证帧循环顺序使原生停靠请求在下一帧被处理（回归用例钉死）。上游边界 MUST 如实接受并文档化：在拖放目标切换的那一帧松手不交付（窗口停在松手处），不做引擎侧补偿。壳读数 MUST 含资产浏览器/Console 当前节点 ID 键（`shell_dock_node_asset`/`shell_dock_node_console`）与页签可见性键（`cef_tab_visible`）；并入后资产页签未选中（DockTabIsVisible=false）时鼠标输入 MUST NOT 转发给该面板，CEF 帧泵 MUST NOT 因不可见停帧。

#### Scenario: 拖到目标窗中心原生并入

- **WHEN** 真实鼠标把资产浏览器标签拖出成平台视口（platform_viewports 1→2），拖到 Console 窗口中心停稳（拖放目标连续两帧相同）后松手
- **THEN** 下一帧原生并入 Console 所在节点：`shell_dock_node_asset == shell_dock_node_console`、platform_viewports 2→1、原生把并入页签设为选中（`cef_tab_visible=1`）；日志 MUST NOT 含任何兜底措辞（「重建默认 docking」「落点停靠」均不得出现——兜底已删除）；**红态：回归用例破坏「下一帧处理」时序时必须判红（TestDockDropRetarget 新形态）**

#### Scenario: 松手时目标未连续两帧相同则不交付（上游边界）

- **WHEN** 松手时拖放目标未满足「连续两帧相同」（快速甩入即松手、或目标切换帧松手——同一机理：交付要求 DragDropAcceptIdPrev==目标，imgui.cpp:14793）
- **THEN** 原生不交付，窗口停在松手处保持浮动、不崩溃；引擎 MUST NOT 补偿动作（无兜底日志）；用户再次拖拽可正常并入

#### Scenario: 不可见页签不吃输入

- **WHEN** 资产浏览器已并入 Console 节点且用户切到 Console 页签（`cef_tab_visible=0`）
- **THEN** 在该节点区域内点击/滚轮 MUST NOT 增加 CEF 转发计数（`cef_forward_inject` 不变）；CEF 帧泵读数（`cef_pump_ticks`）MUST 继续增长（静态页无新回调帧属正常）；切回资产页签后输入恢复转发
