# editor-imgui-docking-sceneview Specification

## Purpose

ImGui 编辑器宿主侧的 docking 与 SceneView。门控新帧路径由 C++ 驱动（NewFrame → C++ dockspace/布局 →
反向回调 `imgui_display::IImGuiUI::OnFrame` → Render → Draw，单一 C# 回调、主线程），docking 布局全部由
C++ `DockBuilder` 摆默认节点并按窗口名分配、不经绑定暴露 C#；`IImGui.SceneView` 收 C# 经
`CreateGPUTexture` 建的外部 `GPUTexture`（`castl::shared_ptr<GPUTexture> const&` 入参）、采样显示并返回
`imgui_display::SceneViewRect`（四 float 纯标量记录），C# 在 OnFrame 内用 `ScriptRenderTarget` 渲自有 RT、
同帧先于 ImGui 采样，支持同帧多个独立 SceneView 同 dock。验收口径是 headless 结构化读数（窗矩形、中心
像素、RT 哈希、pass 数、帧号）与三种互异红态。生产 `UpdateIMGUI` 帧路径切换、C# EditorWindow 框架、
布局 ini 持久化**不在本能力内**（由后续 change 承载）。

## Requirements

### Requirement: 门控新帧路径必须 C++ 驱动且单一 OnFrame 在 dockspace 后 Render 前

MUST 有反向接口 `IImGuiUI`（`CA_BIND_REVERSE`，`void OnFrame()`），C# 实现，MUST 在主线程被调。门控新帧路径 MUST 为 NewFrame → C++ dockspace/布局 → OnFrame → Render → Draw，**单一 C# 回调**。相位 MUST 由 C++ 独立标记+共享帧号合成可核（不经被测函数自报）。门控默认关 MUST 保持现有 UpdateIMGUI/demo 不变（TestIMGUI 不回归）。未注册回调 MUST 明确空态不崩。

#### Scenario: 相位序列正确

- **WHEN** 门控开、注册 C# 实现跑一帧，读独立相位读数
- **THEN** 序列 MUST NewFrame→dockspace→OnFrame→Render；**红态：OnFrame 挪到 dockspace 前或 Render 后则序列红**

#### Scenario: 门控关不回归

- **WHEN** 门控关跑 TestIMGUI
- **THEN** 现有 demo 行为 MUST 不变（run-all 零差异）；未注册回调门控开 MUST 不崩+空态日志

### Requirement: docking 布局必须全 C++ 且不暴露 C#

IMGUIContext MUST 用 `DockBuilderAddNode/DockBuilderSplitNode/DockBuilderDockWindow` 摆默认节点、按窗口名分配 C# 窗；docking MUST NOT 经绑定暴露 C#。跑前 MUST 清 imgui.ini 避免旧布局干扰。

#### Scenario: 默认布局生效

- **WHEN** 门控开跑一帧，C# 画 SceneView+其余窗
- **THEN** 窗矩形 MUST 落在 C++ 默认 dock 节点内（结构化读数窗矩形可核）；**红态：去 C++ dockspace 提交则窗矩形不在节点内（浮动）**

#### Scenario: C# 绑定表面无 docking

- **WHEN** 检查 IImGui/IImGuiUI 生成绑定表面
- **THEN** MUST 无 DockSpace/DockBuilder/布局参数方法（OnFrame 仅 void 无参）

### Requirement: SceneView 必须收 C# 外部 GPUTexture 作入参并返回 SceneViewRect

`IImGui.SceneView(castl::string const& title, int32 id, castl::shared_ptr<GPUTexture> const& tex)→imgui_display::SceneViewRect` MUST 记录窗矩形+scene index、把 tex 绑采样显示、返回活窗矩形。GPUTexture MUST 作 `castl::shared_ptr<GPUTexture> const&` 入参（对象句柄入参现有支持）；返回 MUST 为 `imgui_display::SceneViewRect`（IImGui.h 内声明四 float 纯标量记录，CodeGen 实测退出 0）；MUST NOT 用裸接口 const& 入参或 typedef `cawindow::FloatRect` 返回（生成器拒绝）、MUST NOT 返回值类/含句柄字段记录、MUST NOT 改生成器。RT MUST 为 C# 经 CreateGPUTexture 创建的外部 GPUTexture（后端全局登记、跨图共享）。

#### Scenario: 外部 GPUTexture 跨图显示

- **WHEN** C# 创建 GPUTexture 渲场景后调 SceneView 传入
- **THEN** C++ ImGui MUST 采样到该外部纹理（捕获见真实像素）；返回 SceneViewRect 四 float MUST 等于活窗内容区矩形（独立 oracle 核对）

#### Scenario: 不返回值类不改生成器

- **WHEN** 检查 SceneView 绑定投影与生成器源码
- **THEN** MUST 无值类返回位置（ImageHandle 不作返回）；生成器本体 MUST 零改动

### Requirement: C# 渲染自有 RT 必须同帧先于 ImGui 采样且零尺寸显式

C# MUST 在 OnFrame 内用 ScriptRenderTarget 渲场景进自有 GPUTexture 并立即 ExecuteGraph（先于 Render/Draw）。rect 宽或高≤0 MUST 显式跳过+日志标记，MUST NOT 静默绑字体纹理。

#### Scenario: 排序正确见真实像素

- **WHEN** C# OnFrame 内渲场景（动态场景当帧颜色）后 SceneView 提交，捕获
- **THEN** SceneView 中心像素 MUST 等于写死的当帧期望 RGBA（动态场景使旧帧≠当帧）

#### Scenario: 零尺寸显式态

- **WHEN** 折叠窗/零尺寸节点使 rect≤0
- **THEN** MUST 有显式跳过日志标记，MUST NOT 静默采样字体纹理

### Requirement: 多 SceneView 必须各自独立 RT 与相机且可同 dock

MUST 支持同帧创建≥2 个 SceneView 窗（不同 title/id/外部 GPUTexture），各自渲染独立场景/相机色；C++ MUST 按窗口名把多个 SceneView 分配进 dock（同节点页签或拆分子节点），各窗矩形/像素互不串。

#### Scenario: 双 SceneView 独立显示

- **WHEN** C# 同帧调 SceneView 两次（SceneView/SceneView2，两张 GPUTexture、两种当帧色）
- **THEN** 两窗 MUST 均 docked、各自捕获中心=各自当帧色（互异）；**红态：两窗共用一张 RT 则中心同色判红**

### Requirement: 可测 demo 三红态必须读数互异且结构化

headless 用例 MUST 读结构化读数｛窗矩形、SceneView 中心像素 RGBA、RT 哈希、场景 pass 数、帧号｝。三红态 MUST 互异且异于绿态：未渲＝**场景 RT 中心 (0,0,0,0) + RT 空哈希 + 捕获中心≠绿态当帧色**（捕获中心不要求 0：全零纹理 alpha=0 透明，ImGui 窗背景会透出，故以「无当帧场景色」判）；后渲＝旧帧颜色≠当帧；无 dockspace＝窗矩形不在节点内。

#### Scenario: 三红态互异

- **WHEN** 分别构造 C# 未渲/C# 后渲/无 dockspace
- **THEN** 三者结构化读数 MUST 互不相同且均异于绿态（未渲 RT 零+捕获无场景色、后渲旧色、无 dock 窗矩形浮动）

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
