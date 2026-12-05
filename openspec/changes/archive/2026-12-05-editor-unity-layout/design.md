# design：Unity 风格默认布局（对抗验证一轮修订版）

## D1 目标布局（C++ DockBuilder，IMGUIContext.cpp 默认布局块）

Unity 官方手册默认布局（常识性描述，结构以本 design 为准）：Hierarchy 通高左栏、Inspector 通高右栏、Scene 居中、底部面板（Project/Console 页签）横跨中央列。

**拆分顺序与比例**（对抗验证修正——SplitNode 比例相对被拆节点，imgui.cpp:19760）：
1. 根节点拆左 0.25（沿用既有值，IMGUIContext.cpp:483）→ Hierarchy 通高；
2. 余下节点拆右 **1/3**（= 根宽 0.25，与左栏对称——直接写 0.25 只得 18.75%，验收面实测几何）→ Inspector 通高；
3. 中央余量拆底 0.55（沿用既有值 :488）→ 底部单节点；剩余中央 = SceneView（SceneView2 右拆逻辑维持）。
- 底部单节点：`DockBuilderDockWindow(资产浏览器)` + `DockBuilderDockWindow(Console)` 同节点页签。
- **默认选中资产页签**：`DockBuilderFinish` 前显式设 `底部节点->SelectedTabId = 资产窗 ID`（`ImGuiDockNode::SelectedTabId`，imgui_internal.h:1908——C++ 内部结构直接可用）。**不许依赖 BeginOrder 兜底**：1.91.6 无 `DockBuilderSetNodeSelectedTab`；不显式设置时默认页签随 BeginOrder 变（apply 实测：tab bar 建节点时初始化 + `AutoSelectNewTabs` 选第一页签——画窗顺序一变默认选中就变，修订记录 3）。
- 验收几何断言：左右栏宽度相等（±1 物理像素，对称的可失败判据）。

## D2 Inspector 占位窗（C# ImGuiEditorShell）

- 窗口名 = C++ 名单既有契约 `"Inspector"`（IMGUIContext.cpp:69，名单不新增）。
- 内容 = 占位一行「未选中对象」（真实检查器=后续 change 接 asset-browser-v2 选中态）。
- Begin 返回 false 时跳过内容（壳内各窗既有模式）。
- 读数链（验收-001 补落点）：`shell_winrect_inspector` 新键要动 **Main.cpp 三处**——`windows[]`（:18678-18683）、两处 `requireReadings` 名单（:19145-19147、:19709-19713）、窗口枚举循环（:19130）；依赖本条 C# Begin 才有值（与 1.1 同批构建验证）。

## D3 测试影响面（验收-001/002 修订，逐处点名）

- **值断言缺失是既有坑**：TestEditorImGuiShell 对节点/visible/winrect 只做 requireReadings（键存在即过）——本 change 全部改**值断言**：默认态 `shell_dock_node_asset==shell_dock_node_console`（值相等）、`cef_tab_visible=="1"`、`shell_winrect_hierarchy.x < shell_winrect_sceneview.x < shell_winrect_inspector.x`、左右栏宽相等 ±1px。
- **TestImGuiDockingLayout**（不进全量、不在原四独立用例——漏列必红）：`E_DOCK_TABS` 现要求 Inspector 与 Hierarchy 同左节点（:14384-14438），改后必红 → 期望更新为 Unity 布局（Inspector 右栏、底部同节点页签），:14444 日志措辞同步。
- **TestDockDropRetarget**：自建布局（:19872-19885）是旧四节点版 → 同步为新布局，否则测的不是生产形态。
- **归档脚本 3.2-drag-dock.ps1**：按 `asset.x+40` 猜页签，页签化后两窗同矩形会点错——标注「归档脚本不维护」，后续交互验收按节点读数+页签条几何定位。
- dock-drop 3.4 三键序列基线：默认值从 6/5/1 变为 同ID/同ID/1，按实更新留对照。

## D4 红态（全部值断言级）

- 底部改回双独立节点 → `node_asset==node_console` 值断言红。
- 默认选中机制（apply 实测修正，修订记录 3）：字面「删 SelectedTabId」**不判红**——1.91.6 的 `AutoSelectNewTabs` 按 BeginOrder 选第一个页签（资产先画仍选中资产）；有效红态=「删 SelectedTabId + 交换 Begin 顺序（Console 先画）」→ `cef_tab_visible=0` 判红；对照「SelectedTabId 在 + 交换 Begin 顺序」→ 仍选中资产（证明显式设置使选中与画窗顺序解耦）。
- C# 不 Begin Inspector → `shell_winrect_inspector` 缺键/右栏矩形断言红。
- 右栏拆分比例写错（如 0.25）→ 左右栏宽相等断言红。

## D5 风险

- 页签化后 Console 默认不可见（Unity 同款），无未读标记机制（ImGui 无此概念，不做）。
- 底部 0.55 相对新中央列取值，观感偏高等布局配置化（后续）再调。

## D6 截图口径（验收-004）

AGENTS 绝对禁止置前——2.2 截图用 `capture.ps1 -Mode full` 抓屏幕现状（编辑器可见与否由用户决定）或用户亲眼看；MUST NOT SetForegroundWindow。PrintWindow 对 GPU 交换链无效（已实测），不写进判据。
