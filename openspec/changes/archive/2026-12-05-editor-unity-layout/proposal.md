# editor-unity-layout：默认布局改 Unity 风格

## 为什么

用户 2026-12-05 裁定（原话）：「你这个默认布局不是我定的我也不喜欢，给我参考unity做」。现状布局（左 Hierarchy / 中 SceneView / 下左 Console / 下右资产浏览器，四个独立节点）是 imgui-asset-browser 批为「两窗同屏可见」的测试便利定的，从未经用户认可；资产页缩在右下角 35% 宽的小格子里，用户两次投诉看不清。

Unity 默认布局（目标形态）：左 Hierarchy、中 Scene（大）、右 Inspector、底部 Project + Console **同面板页签**（默认显示 Project）。

## 做什么

1. **C++ 默认布局改 Unity 风格**（IMGUIContext DockBuilder）：左=Hierarchy；右=Inspector（新增右栏拆分）；中=SceneView；底部=单节点，资产浏览器与 Console **同节点页签**，默认选中资产浏览器页签。比例复用既有值：左 0.25 沿用、右=左同款 0.25（对称复用）、底 0.55 沿用——不发明新数字。
2. **Inspector 占位窗落地**：C# ImGuiEditorShell 补画 Inspector 窗（窗口名沿用 C++ 名单既有 `Inspector` 契约，内容=「未选中对象」占位；真实检查器内容留后续 change）。原规范「检查器面板本批不做」由本 change 取代。
3. 受影响测试断言按实更新（节点 ID 默认值、窗口矩形、可见性前置），逐处留改前改后对照。

## 不做什么

- 不做布局持久化/用户自定义布局（imgui.ini 持久化是 editor-imgui-docking-sceneview 已声明的后续项）。
- 不做真实 Inspector 内容（选中对象属性显示——接 asset-browser-v2 的选中态是后续 change）。
- 不动拖出/拖回机制（原生停靠已接管）；不动资产页面内容与协议。
- SceneView2/多视口维持现状（右栏只放 Inspector）。

## 验收总纲

- 读数：默认态 Hierarchy 在左栏矩形、Inspector 在右栏矩形、SceneView 居中、资产与 Console 节点 ID **相等**（同节点页签）、`cef_tab_visible=1`（资产页默认选中）；点 Console 页签 → `cef_tab_visible=0`（输入隔离既有机制兜底）。
- 视觉：默认布局全景截图（四区+底部页签可辨）+ Console 页签切换截图，present 给用户。
- 回归：全量两后端与基线一致；四个独立用例单列；dock-drop 的拖出/拖回用例在新布局下仍过（拖出→拖回 Console 区=并入同一节点页签）。
