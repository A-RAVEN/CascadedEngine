# dock-drop-retarget：删除拖回兜底层，让 ImGui 原生停靠接管（根因修复）

## 为什么

用户 2026-12-03 实测报告（原话）：「dock好像有问题，我把两个窗口叠在一块，怎么变成了并排排列」；追问落点时用户确认拖的就是目标窗正中心（本会话对话）。修复过程中又实测炸出崩溃（转储 tmp/crash-dock-merge.dmp）。根因诊断（机理报告 tmp/原生停靠机理报告.md，含逐帧时序与符号化栈）：

1. **ImGui 原生跨视口拖回一直是通的，天然晚一帧**：松手帧窗口提交阶段入队停靠请求（DockContextQueueDock），下一帧 NewFrame 处理并入。4.1 观察到的「不触发」是过度概括——交付条件是「上一帧与这一帧拖放目标 ID 相同」，在目标切换的那一帧松手才不交付。
2. **两层兜底都是误诊的产物**：4.1 的「重建默认布局」吞掉用户落点意图（拖到中心变并排，用户第一次投诉）；本 change 初版的「按落点 SetWindowDock」与晚一帧的原生请求撞车（DockNodeAddWindow 断言 0xC0000602，用户第二次投诉=崩溃）。
3. 帧循环与官方 multi-viewport 示例顺序一致，无顺序缺陷——**唯一多余的东西就是兜底本身**。

用户明令（2026-12-03）：「禁止把临时补救当修复方案」。补救路线已记入 docs/failed-approaches.md。

## 做什么

1. **删除整个拖回兜底层**：`m_FloatingWindowDragActive`/`m_FloatingDragWasAsset` 跟踪段、`ApplyDockDropRetarget`、落点解析纯函数 `ResolveDockDropTargetFromRects` 与其用例段、`m_LastDropResult` 与 `shell_dock_drop_result` 读数键、`CASCADED_IMGUI_DOCKING_NO_DROP_RETARGET` 门控、两句兜底日志——一处不留。
2. 拖回行为由 ImGui 原生机制完成：松手后下一帧并入目标节点（页签合并，原生会把并入窗设为选中页签）。
3. **保留**页签可见性与输入隔离（初版 1.3，与兜底无关）：并入后用户切到其它页签时，不可见的 CEF 面板 MUST NOT 吃输入。
4. TestDockDropRetarget 改造成「帧循环保证原生停靠请求下一帧被处理」的回归用例（防未来改坏帧循环顺序）。

## 不做什么

- 不改 ImGui 上游语义：「目标切换帧松手不交付（窗口停在松手处）」是原生边界，接受；用户再拖一次即可。
- 不动默认布局与其余壳窗行为；`shell_dock_node_asset`/`shell_dock_node_console`/`cef_tab_visible` 读数键保留（验收与诊断用）。

## 验收总纲

- headless：改造后的 TestDockDropRetarget（原生请求入队 → 下一帧并入断言）；TestEditorImGuiShell 两后端 exit 0（读数键名单同步删 drop_result）。
- 交互（主循环）：拖资产页签到 Console 中心松手 → 下一帧原生并入（节点 ID 相等、平台视口 2→1、原生选中并入页签）；切 Console 页签后输入隔离生效；截图 present。用户亲手复测通过才算完。
- 回归：全量两后端与基线逐条一致。
