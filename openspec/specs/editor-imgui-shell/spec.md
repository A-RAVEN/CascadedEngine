# editor-imgui-shell Specification

## Purpose

ImGui docking 壳作为生产编辑器的第一切片（本能力由 `editor-imgui-shell` 落地并归档）：`CASCADED_EDITOR_UI=imgui` 时由 C++ 帧宿主每帧驱动门控 docking 帧循环并经 `SetFrameCallback` 回调 C# `ImGuiEditorShell`，壳内五个窗（SceneView / 资产浏览器 / Hierarchy / Console 与 dock 主机）真实出现；SceneView 走外部纹理跨图路径渲占位三角，资产浏览器窗嵌网页，交互节奏为 SceneView 每帧渲、网页面板按可配间隔捕获且输入后补捕，消息泵判据用 `IsHungAppWindow`；真实鼠标可点资产树，资产浏览器可拖出成平台视口并拖回。webview（默认）路径零回归，imgui 时 EditorService 走仅后端（SHELL=off）供数。检查器面板、命令协议、真场景框架、键盘/IME 不在本能力内。

## Requirements

### Requirement: 编辑器必须有 C++ ImGui 帧宿主驱动门控帧循环

`CASCADED_EDITOR_UI=imgui` 时，编辑器载体 MUST 初始化 IMGUIContext 并每帧驱动门控 docking 帧循环（NewFrame→dockspace→OnFrame→Render→PrepareDrawData→Draw→Present→ExecuteGraph），经 SetFrameCallback 把 OnFrame 回调给 C# ImGuiEditorShell；同时开 `CASCADED_IMGUI_DOCKING_FRAME=1`。webview（默认）MUST NOT 初始化该帧宿主（零回归）。ImGui 壳的五窗（SceneView/资产浏览器/Hierarchy/Console + dock 主机）MUST 真实出现并可读数。

#### Scenario: imgui 壳帧宿主驱动五窗

- **WHEN** UI=imgui 起编辑器跑若干帧
- **THEN** OnFrame 每帧被调（帧号递增）、ImGui 五窗存在（读数可核）、呈现正常；**红态：无帧宿主（OnFrame 不调）则五窗不存在判红**

#### Scenario: webview 默认无帧宿主

- **WHEN** 不设 UI 门控起编辑器
- **THEN** ImGui 壳 MUST NOT 被创建（负控：壳窗不存在），WebView2 壳行为零差异

### Requirement: ImGui 壳必须显示场景与资产浏览器且拖出原生窗口

ImGui 壳 MUST 含：SceneView 窗（id=0，渲三红顶点三角+清屏 (0,0.5,0,1) 进外部纹理，尺寸 1:1 跟随内容区）、资产浏览器窗（id=1，复用 AssetBrowserProbe 加载 assets.html，真实 30 条含 Shaders/Game/Images）、Hierarchy/Console 占位窗；dock 用 C++ 名单现有英文名（不新增名单项、不用中文「检查器」——检查器面板本批不做）。真实鼠标 MUST 可点资产树（完整转发链，details.open 变化）；拖资产浏览器出主窗 MUST 生成新平台视口（用户拖拽首验，红态：拖拽不生成视口判红）。

#### Scenario: 三面板显示正确

- **WHEN** imgui 壳起来后捕获各窗区域
- **THEN** SceneView 区域背景 MUST=`(0,128,0)`、三角=`(255,0,0)`（容差 ±2 多点采样）；资产树 MUST=真实 30 条含 Shaders/Game/Images

#### Scenario: 点资产树折叠

- **WHEN** 真实鼠标点击 Shaders 目录行
- **THEN** 该目录 details.open MUST true→false（经完整转发链，非直发 CDP）

#### Scenario: 拖拽出原生窗口

- **WHEN** 真实鼠标拖资产浏览器标签出主窗边界
- **THEN** 平台视口数 MUST +1（新原生 OS 窗口）；拖回 MUST 经 ImGui 原生停靠机制还原（下一帧生效）

### Requirement: 交互节奏必须不饿死消息泵且有读数通道

SceneView MUST 每帧渲；面板捕获默认每 30 帧（`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 可配，沿用 CaptureIntervalTicks=30 出处）+ 输入后立即补（补捕帧号−输入帧号≤1）；捕获异步不阻塞帧循环；动态降频 MUST 记实际间隔。连续交互后 `IsHungAppWindow==0`。ImGui 壳 MUST 有读数文件（五窗存在/各内容区/捕获 ok/fail/skip/最后捕获帧号/平台视口数/消息泵计数），缺一键判红。两新门控键 MUST 进全部环境清理守卫；两离屏面板 MUST 有关停落点（控制器 Close+UDF 残留检查）；捕获失败保留旧纹理且读数标记最后捕获帧（陈旧可见）。

#### Scenario: 节奏与输入补捕

- **WHEN** 连续运行且中途点一下资产树
- **THEN** 面板捕获计数按 30 帧间隔增长（非每帧），点击后补捕帧号−输入帧号≤1

#### Scenario: 连续交互不未响应

- **WHEN** 连续模拟输入持续 6 秒
- **THEN** `IsHungAppWindow(主窗)==0` 且帧号持续递增、消息泵计数持续增长

#### Scenario: 读数通道与守卫

- **WHEN** imgui 壳运行中读数并检查清理清单
- **THEN** 读数含五窗/内容区/捕获计数/平台视口/泵计数键（缺一键判红）；`CASCADED_EDITOR_UI` 与 `CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 在全部环境清理守卫

### Requirement: 集成用例必须注册且视觉验收给用户看

`TestEditorImGuiShell` MUST 注册进 GPUBackendTester `--list`、`--test` 分派、`docs/testing.md` 清单与回归清单。交互模式 MUST 可持续运行供截图；PrintWindow 抓主窗 MUST 见 SceneView 场景、资产树（写死特征），截图 MUST 用 present 展示给用户（AGENTS §2 规则）。

#### Scenario: 用例注册齐全

- **WHEN** 检查 GPUBackendTester --list、--test 分派、docs/testing.md、回归清单
- **THEN** TestEditorImGuiShell MUST 四处都在（缺一处判红）

#### Scenario: 截图见三面板并给用户看

- **WHEN** 交互模式 PrintWindow 抓窗 read_image 核对并 present 给用户
- **THEN** MUST 见绿底红三角、资产树目录名与 GameEntry.cs（写死，非「有内容」恒真），且截图经 present 展示给用户
