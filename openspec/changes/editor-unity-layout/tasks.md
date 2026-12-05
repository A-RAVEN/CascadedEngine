# tasks：默认布局改 Unity 风格

## 1. 布局与占位窗

- [ ] 1.1 C++ 默认布局改 Unity 风格（IMGUIContext.cpp 默认布局块，design D1）：拆分顺序=左 0.25（Hierarchy 通高）→ 余量拆右 **1/3**（=根宽 0.25，Inspector 通高）→ 中央拆底 0.55 单节点（资产浏览器+Console 同节点页签）；`DockBuilderFinish` 前显式设底节点 `SelectedTabId`=资产窗 ID（不许依赖 BeginOrder 兜底——兜底会选中 Console，design D1）。读数链三处落点（Main.cpp `windows[]`/两处 `requireReadings`/枚举循环）加 `shell_winrect_inspector`。验收（**值断言**，非键存在）：默认态 `shell_dock_node_asset==shell_dock_node_console`、`cef_tab_visible=="1"`、`hierarchy.x < sceneview.x < inspector.x`、左右栏宽相等 ±1px；`TestEditorImGuiShell --backend d3d12 --headless 10` exit 0；红态四条（design D4：改回双节点/删 SelectedTabId/不 Begin Inspector/右栏比例 0.25）逐一判红（evidence/1.1-*.txt）。
- [ ] 1.2 C# Inspector 占位窗（ImGuiEditorShell）：Begin `Inspector` + 占位文本「未选中对象」；与 1.1 同批构建验证（inspector 读数键依赖本 Begin）。验收：窗口枚举含 Inspector、矩形在右栏；红态=不 Begin 则右栏值断言红（evidence/1.2-*.txt）。

## 2. 测试、验收与文档

- [ ] 2.1 受影响断言逐处更新（design D3，改前改后值入修订记录）：**TestImGuiDockingLayout**（E_DOCK_TABS 期望改 Unity 布局：Inspector 右栏、底部同节点页签；:14444 日志措辞同步——它不进全量不在四独立用例，必须单列跑）；**TestDockDropRetarget** 自建布局同步新布局（否则测的不是生产形态）；TestEditorImGuiShell 默认态断言改值断言；dock-drop 3.4 三键序列基线按实更新；归档脚本 3.2-drag-dock.ps1 标注「不维护」。验收：全量两后端与基线逐条一致 + **五个**独立用例单列（+TestImGuiDockingLayout）exit 0 + CoreTests exit 0（evidence/2.1-*.txt）。
- [ ] 2.2 截图视觉（主循环，两张 present）：① 默认布局全景——左 Hierarchy/中 SceneView/右 Inspector/底部页签条（资产选中）四区可辨；② 点 Console 页签后 Console 可见。截法=`capture.ps1 -Mode full` 抓屏幕现状（编辑器可见与否由用户决定）或用户亲看，MUST NOT 置前（design D6）（evidence/2.2-*.png）。
- [ ] 2.3 文档：docs/testing.md（新断言与 TestImGuiDockingLayout 期望变更）、ROADMAP 阶段 6 本 change 段（归档时）（evidence/2.3-*.txt）。
- [ ] 2.4 最终构建：exit 0 且逐字 BUILD SUCCESSFUL；2.1 用例复跑一致（evidence/2.4-*.txt）。

## 修订记录

1. 初版（2026-12-05）：依据用户裁定「你这个默认布局不是我定的我也不喜欢，给我参考unity做」立项；旧布局为 imgui-asset-browser 批测试便利所定、未经用户认可；比例只复用既有值，不发明新数字。
2. 对抗验证一轮修订（两面 8 条全 blocking 级处置）：
   - 验收-003/存在-001（blocking）：默认选中机制重做——imgui 1.91.6 无 `DockBuilderSetNodeSelectedTab`，BeginOrder 兜底会选中 Console（C# 先画资产后画 Console，Tabs.back() 兜底）；改显式设 `SelectedTabId`（imgui_internal.h:1908），配 `cef_tab_visible=="1"` 值断言红态。
   - 存在-002/验收-004（blocking）：「右 0.25 对称复用」几何错误（SplitNode 比例相对被拆节点，后拆 0.25=18.75%）——改拆分比例 1/3（=根宽 0.25），加左右栏等宽 ±1px 值断言；拆分顺序定为左→右→底（Unity 结构：左右通高、底栏跨中央）。
   - 验收-001（blocking）：读数验收从「键存在」全部升级为**值断言**（节点相等/visible==1/矩形次序/等宽）；`shell_winrect_inspector` 的 Main.cpp 三处落点点名；1.1/1.2 构建顺序耦合写明。
   - 验收-002（blocking）：影响面补漏——TestImGuiDockingLayout（E_DOCK_TABS 与本次改动直接相反，不进全量必须单列）、TestDockDropRetarget 自建旧布局同步、归档 drag 脚本标注不维护。
   - 存在-003/004（misleading/minor）：spec 替换版补回「含 Shaders/Game/Images」「名单不新增」；计数写「随资产批基线（当前 62）」；第一条 Requirement「五窗」→「六窗」一并 MODIFIED（两个 Scenario 同步）。
   - 验收-004（blocking）：2.2 删「置前须先告知」——AGENTS 绝对禁止置前，改抓屏幕现状或用户亲看；Unity 描述标注「官方手册默认布局，常识性描述，结构以 design 为准」。
