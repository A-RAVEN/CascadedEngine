# tasks：删除拖回兜底，原生停靠接管（根因修复）

> 初版兜底路线任务作废（路线被诊断为误诊产物，修订记录 5）；其中可见性/输入隔离（旧 1.3）成果保留。当前工作区仍含完整兜底层——崩溃后撤掉的只是「延迟一帧」增量，兜底层本体由本清单 1.1 删除（修订记录 6 澄清）。

## 1. 删除兜底层

- [x] 1.1 按 design D2 清单整层删除（含 r2 补漏的三个站点：Main.cpp 默认态断言段 E_EDITORSHELL_DROP_RESULT_DEFAULT、Main.cpp 门控读取点、访问器实名 `LastDropResult`）。验收（代码域 grep，docs 由 3.3 清）：`git grep -n -F "ApplyDockDropRetarget" -- IMGUIContext Test Scripting` = 0；`git grep -n -F "NO_DROP_RETARGET" -- IMGUIContext Test Scripting` = 0；`git grep -n -F "shell_dock_drop_result" -- IMGUIContext Test Scripting` = 0；`git grep -n -F "ResolveDockDropTargetFromRects" -- IMGUIContext Test Scripting` = 0——四条命令与命中数逐字落 evidence/1.1-删除清单.txt；构建 exit 0。
- [x] 1.2 保留项核对：`GetWindowDockNodeId`/`shell_dock_node_asset`/`shell_dock_node_console`/`cef_tab_visible`/`ShouldForwardPanelInput` 仍在且有消费者；`TestEditorImGuiShell --backend d3d12 --headless 10` exit 0 且四键读数正常（evidence/1.2-*.txt）。

## 2. 回归用例改造

- [x] 2.1 TestDockDropRetarget 改造为「原生停靠请求下一帧被处理」（design D4：BeginFrameForTest 之后、当帧窗口提交之前 `DockContextQueueDock` 入队 → 断言当帧未并入 → 下一次 NewFrame 后并入、节点 ID 相等）。红态：同帧手动再调一次 `DockContextNewFrameUpdateDocking`（时序破坏构造）→「当帧未并入」断言必须红，红态输出入证据。范围照 design D4 声明（不测交付门）。验收：绿 exit 0、红 exit≠0 点名（evidence/2.1-*.txt）。

## 3. 回归、交互验收与文档

- [x] 3.1 全量回归：两后端全量与基线（evidence/2.1-基线-*.json）逐条 name/status 一致；`TestEditorImGuiShell` 两后端单独 exit 0；CoreTests exit 0（evidence/3.1-*.txt）。
- [x] 3.2 交互验收（主循环，SendInput + 截图 present；脚本改版后存 evidence/3.2-drag-dock.ps1，等待条件改为节点相等、不再等已删键）：① 拖资产页签出主窗再拖到 Console 中心**停稳 ≥400ms**（现有脚本实测达到拖放目标连续 ≥2 帧相同）后松手，记录松手时 `shell_frame`=R → 并入完成帧 ≤ R+2（原生下一帧 + 1 帧读数余量）：两节点 ID 相等、viewports 2→1、`cef_tab_visible=1`、日志无兜底措辞；截图见页签；② 切 Console 页签后点节点区域 → `cef_tab_visible=0`、`cef_forward_inject` 不增、`cef_pump_ticks` 仍涨；③ 边界实测（r2 影响-001）：快速甩入即松手 → 不交付（窗口浮着）、不崩溃、无兜底日志，再拖一次成功并入；④ 用户亲手复测通过。截图 present（evidence/3.2-*.png/txt）。
- [x] 3.3 文档与归档交接：docs/testing.md（TestDockDropRetarget 新形态、删门控说明、清 docs 里的四个已删名字、--list 对账）；归档交接三条照旧（editor-imgui-shell「拖回 MUST 还原」按「原生机制还原」同步、ADDED 入 editor-imgui-docking-sceneview、归档顺序 cef 先本 change 后）（evidence/3.3-*.txt）。
- [x] 3.4 最终构建：exit 0 且逐字 BUILD SUCCESSFUL；TestEditorImGuiShell **headless 默认态**（无交互）复跑两次，`shell_dock_node_asset`/`shell_dock_node_console`/`cef_tab_visible` 三键按**共同帧逐帧逐字比较 0 处不符 + 每轮取值集合为单值**，证据写明各轮实际帧数与差异原因（用例内按 CEF 异步进度等帧的既有循环会致总长不同，修订记录 7）——目的=构建复跑取值可复现（evidence/3.4-*.txt）。

## 修订记录

1. 初版（2026-12-03）：按「按落点停靠兜底」路线立项（依据用户实测报告「dock好像有问题，我把两个窗口叠在一块，怎么变成了并排排列」；落点为用户确认的目标窗正中心）。
2. 对抗验证一轮修订（16 条，15 采纳 1 部分驳回）：可见性/输入隔离、读数键生产者、API 实名、判据可失败化等——1.3 成果在本版保留。
3. 执行期缺陷修复：兜底把 target.name（Console）当停靠目标=空操作，修为 kAssetBrowserWindow（后被修订记录 5 整体取代）。
4. 验收期判据修正：「帧计数仍涨」改「cef_pump_ticks 仍涨」（静态页无新帧属正常）。
5. **路线推翻（2026-12-03，用户明令「禁止把临时补救当修复方案」）**：用户实测合并崩溃（tmp/crash-dock-merge.dmp，DockNodeAddWindow 断言 0xC0000602）→ 根因诊断（tmp/原生停靠机理报告.md）实锤：原生拖回一直通、天然晚一帧，4.1「不触发」为过度概括，两层兜底均为误诊产物。处置：崩溃后写的「延迟一帧」增量已撤回（差分核验净删 61+5 行、build-13 BUILD SUCCESSFUL、TestDockDropRetarget 复跑 pass）；**兜底层本体仍在工作区，由本版 1.1 删除**；任务清单整体改为「删除兜底层 + 原生接管 + 时序回归用例」；失败路线记入 docs/failed-approaches.md。
6. **二轮对抗验证修订（2026-12-03，三面 12 条全处置）**：
   - r2验收-001/r2存在-002（blocking）：1.1 grep 加代码域路径限定（docs 归 3.3）；D2 补三个漏站点（默认态断言段、门控 Main.cpp 读取点、访问器实名 LastDropResult）；证据改独立命名并要求四条命令命中数落盘。
   - r2验收-002（blocking）：2.1 写死入队时点（BeginFrameForTest 后、窗口提交前）、实参来源、可操作红态（同帧手动 DockContextNewFrameUpdateDocking）；范围声明不测交付门。
   - r2验收-003（blocking）：3.2「停稳」量化 ≥400ms（实测连续 ≥2 帧）、并入时限 = 松手帧 R+2（按 shell_frame 判读）、脚本改版入 evidence/；spec 键名笔误 shell_dock_console_node→shell_dock_node_console 已改。
   - r2验收-004（misleading）：3.4 写明比的是 headless 默认态逐帧序列（不折叠）、只比三键、证据改名 3.4-*。
   - r2存在-004（blocking）：tasks 首行「全部作废」措辞改为「兜底路线作废、1.3 成果保留」；修订记录 5 澄清「撤回的是增量、兜底层由 1.1 删」；spec 边界场景补验收（见下条）。
   - r2影响-001（misleading）：边界场景扩写为「目标未连续两帧相同」（含快速甩入，同一交付机理）；3.2 新增第③步边界实测（甩入松手→不交付不崩→再拖成功）。
   - r2影响-002（blocking）：proposal 第二句引语改「用户确认拖的是正中心（本会话对话）」；「两层兜底均失败」的第一次证据补引用链（editor-imgui-shell evidence/4.1-拖拽.txt 重建默认布局日志 + 4.1-拖回.png 并排截图 + 用户投诉原话）。
   - r2影响-003（minor）：design D3 补并入首帧一帧形变说明（ApplyViewSize 在 Draw 后，上游时序，接受）与帧泵代码指针。
   - r2影响-004（misleading）：design D1 勘误——调用点 5514（非 5518）、交付目标是宿主窗 ID（非节点）、补 14796-14797 同帧优先规则与 18566/20093 顺序依赖；D4 注明用例按生产顺序搭建。

7. 3.4 判据口径裁定（2026-12-03，主循环）：原「两次逐帧序列逐字一致」隐含总长相同，但用例内按 CEF 异步进度等帧的既有循环（如 while cef_frame_count<60）使各轮总长天然不同（实测 A=230/B=229/C=226/D=228/E=236）。裁定为「共同帧逐帧逐字比较 0 处不符 + 每轮取值集合单值 + 证据写明帧数与原因」——判据意图（复跑取值可复现）不松，总长从来不是问题本体。溯源=五轮实测帧数；对照=本条目。

8. **3.2「不交付」假象复盘（2026-12-03，主循环 + 用户复测前）**：删兜底版首跑 3.2 时「拖到 Console 中心停稳 400ms 松手不并入」，一度被判为「原生链路不交付」并冻结工件。补诊断（`tmp/原生停靠机理报告-补.md` 第十节，真实壳只读字段 `shell_drag_probe=` 逐帧，拖拽段 18 帧、松手帧 411）逐项对账：hover/接受链完好——`mouseVpMain=1`、资产视口 `NoInputs=1`、`underMoving=Console`、WINDOW 载荷 active、`acceptPrev=acceptCurr=0xD4F79C42` 连 ≥13 帧；唯一差异是松手帧没有 `DockContextQueueDock`（`reqs=0`，而同条件下的合成探针 T7 `reqs=1`）。几何实锤：验收脚本用**拖拽前**读的 Console 矩形（`318,543 531x263`，中心 x=583.5）；资产窗拖出后 Console 节点扩到 `318,543 819x263`、中心右移到 727.5，松手点 (584,675) 离新中心 143.5 px，不在中心/四边投放区也不在页签条 ⇒ `DockNodePreviewDockSetup` 的 `IsDropAllowed=false`（imgui.cpp:18797–18800）⇒ 不入队（交付本身已发生，payload 被清）。4.1 的「原生跨视口停靠不触发」观察同源（同一套脚本的旧坐标）。脚本改为「拖出后重读 Console 矩形再算中心」后 3.2 三步全过：① 停稳合并 `nodeAsset=4=nodeConsole=4`、`platform_viewports 2→1`、原生选中并入页签；② 输入隔离 `cef_forward_inject 1075→1075`、`cef_pump_ticks` 照涨；③ 瞬移即松=未交付不崩、再拖成功。结论：原生链接管无缺陷，假象根因=验收脚本旧坐标；根因路线（删兜底、原生接管）成立。证据：报告-补第十节、build-23 读数（`test_output\TestEditorImGuiShell_editor.txt`，由主循环运行）、3.2 截图为证（主循环补齐）。
