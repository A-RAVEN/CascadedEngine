# design：删除拖回兜底，原生停靠接管（根因修复）

## D1 根因（诊断实锤，机理报告 tmp/原生停靠机理报告.md）

- 原生跨视口拖回时序：松手帧 `DockNodeUpdate`→`BeginDockableDragDropTarget`→`DockContextQueueDock`（imgui.cpp:18141/20167/20244）入队 → **下一帧** `NewFrame` 内 `DockContextNewFrameUpdateDocking`（调用点 5514，函数体 16836/16858）→`DockContextProcessDock`（17127）→`DockNodeAddWindow`（17248）完成并入。（r2 影响-004 勘误：5518 是行表邻值，调用点在 5514。）
- 交付条件：上一帧与这一帧**拖放目标 ID** 相同（14793/14812-14814；同帧更小目标优先 14796-14797）——注意目标是 **dockspace 宿主窗 ID**（20176/18141），不是某个具体面板节点；「拖到 Console 中心」之所以并入 Console，是入队请求里带了命中节点。目标未连续两帧相同（快速甩入/目标切换帧松手）= 不交付，窗口停在松手处——上游边界。
- 顺序依赖（r2 影响-004）：交付要求 payload 窗口提交晚于宿主窗（18566/20093，`BeginOrderWithinContext` 每帧重排）——当前 dockspace 在 OnFrame 之前提交所以通过；D4 用例按生产顺序搭建，注释此依赖。
- 崩溃机理：兜底在松手帧先 `SetWindowDock` 并同帧 Begin 绑定，下一帧原生请求再 `DockNodeAddWindow` 同一节点 → imgui.cpp:17450 断言（转储栈 NewFrame:5518→16858→17248→17450 逐帧核对）。
- 帧循环顺序与官方 example（multi-viewport）一致：NewFrame→绘制→Render→UpdatePlatformWindows，无顺序缺陷。

## D2 删除清单（一处不留）

| 删什么 | 位置 |
|---|---|
| 浮窗拖拽跟踪段（`m_FloatingWindowDragActive`/`m_FloatingDragWasAsset` 及松手判定） | IMGUIContext.cpp UpdateDockingFrame |
| `ApplyDockDropRetarget`（含两行诊断日志、两句结果日志） | IMGUIContext.cpp/.h |
| 落点解析纯函数 `ResolveDockDropTargetFromRects` 与 `DockDropRetarget.h` | IMGUIContext/header |
| `m_LastDropResult` 与访问器 `LastDropResult`（实名，r2 存在-002 勘误） | IMGUIContext.h |
| `shell_dock_drop_result` 读数键写出 + 两处 `requireReadings` 名单条目 + **默认态断言段（E_EDITORSHELL_DROP_RESULT_DEFAULT，Main.cpp:19051-19058，r2 存在-002 补漏）** | Main.cpp |
| 门控 `CASCADED_IMGUI_DOCKING_NO_DROP_RETARGET`（含 **Main.cpp:18627 的读取点**，r2 验收-001 补漏） | IMGUIContext.cpp + Main.cpp + docs |
| `TestDockDropRetarget` 落点解析段与停靠动作段 | Main.cpp（用例改造见 D4） |

保留：`GetWindowDockNodeId` 访问器与 `shell_dock_node_asset`/`shell_dock_node_console` 读数键（验收用）、`cef_tab_visible` 与输入隔离（D3）。

## D3 保留：页签可见性与输入隔离（初版 1.3，与兜底无关）

并入后原生把并入窗设为选中页签（`node->VisibleWindow=payload`）→ 并入当刻 `cef_tab_visible=1`；用户切到 Console 页签后 =0，`PumpInput` 不转发（纯函数 `ShouldForwardPanelInput` 已有单测）。`SceneViewRect.visible` 过界不变。CEF 帧泵不看可见性（特性，代码指针：`CefPanelHost.Tick` 每帧无条件 `Pump()`）。已知一帧形变（r2 影响-003）：并入首帧 `ApplyViewSize` 在 Draw 之后才执行，首帧用旧尺寸纹理拉伸进新节点矩形、下一帧 `WasResized+Invalidate` 收敛——上游时序，接受并记录，不做补偿。

## D4 回归用例改造（TestDockDropRetarget 新形态）

「帧循环保证原生停靠请求下一帧被处理」：探针窗 + 与生产同名 dockspace/同构布局（复用现有探针骨架，按生产顺序提交：dockspace 先于窗口——18566/20093 顺序依赖）→ 在 BeginFrameForTest 之后、当帧窗口提交之前调 `DockContextQueueDock`（7 参，imgui_internal.h:3488；实参=探针资产窗 ID + Console 节点 ID）模拟原生入队 → 断言**当帧**未并入、**下一次 NewFrame 后**并入（节点 ID 相等）。红态（r2 验收-002 定为可操作构造）：同帧手动再调一次 `DockContextNewFrameUpdateDocking`（等价于「请求当帧被处理」的时序破坏）→「当帧未并入」断言必须红。范围声明：本用例只测「队列→下一帧 NewFrame 处理」时序与帧循环顺序，不测交付门（IsDelivery 的真实鼠标交付由 3.2 交互验收覆盖）。

## D5 风险与边界

- 原生「晚一帧」意味着松手后有一帧浮窗残影——上游正常行为，接受。
- 目标切换帧松手不交付——上游边界，proposal 已声明接受；用户再拖一次即可。
- 删除后 4.1 的旧证据（拖回用例）语义变化：editor-imgui-shell 归档时其「拖回 MUST 还原」措辞按「原生机制还原」同步（归档交接）。
- 归档顺序不变：cef-realtime-web-panel 先、本 change 后。
