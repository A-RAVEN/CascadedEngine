## Why

当前在编辑器中选中场景对象只能去左侧 Hierarchy 列表点击，无法在 `SceneView` 里直接点选看到的 3D 网格，与自由相机浏览（`3D-01b`）和后续 Gizmo 变换操作（`3D-07`）之间存在交互断点。现在 `3D-01` 数学约定、`3D-01b` 视口指针/导航契约与 `3D-05` 世界变换已齐备，可以把左键视口射线拾取接入闭环。

## What Changes

- 在维度无关的 `ViewportFrame` 上增加预览视口专用的受控选中请求入口（例如 `frame.RequestSelection(string entityId)`）：仅在 `ViewportPurpose.Preview` 且编辑器未处于试玩或待切换确认态时生效，更新 `EditorSceneDocument.Selection` 并同步 Inspector 与 Hierarchy 选中高亮；在 `Game` 视口或回调失效后调用显式忽略或拒绝，不泄露编辑器内部对象。
- 基于 `3D-01` 投影/视口坐标约定与 `3D-05` 世界变换，在可选 3D C# 代码中实现纯 CPU 射线拾取模块：将视口像素坐标（遵循 Vulkan/D3D12 统一的屏幕 Y 向下约定）反投影为世界空间射线，经世界 AABB 粗筛 + Möller–Trumbore 射线-三角形精确相交测试，返回沿射线最近的可见网格实体。
- 在 `Samples/Mesh3D` 的预览管线中响应 `SceneView` 左键单击（`LeftClicked` 且无 `Alt` 轨道或右键漫游激活）：命中最近可见物体即请求选中该实体，点击空白区域清空选中；与 `3D-01b` 的 `Alt+左键` 环绕、右键漫游、`F` 键聚焦选中物体无缝衔接。
- 新增纯 CPU 射线与遮挡/非均匀缩放/父子层级拾取测试，以及双后端（Vulkan / D3D12）SceneView 点击选物→Inspector 联动→`F` 键聚焦验证。

## Non-goals

- 不在本 change 内实现框选、多选、透明物体过滤、GPU ID Buffer 拾取或 BVH 加速结构。
- 不在本 change 内实现视口内移动/旋转/缩放 Gizmo 拖拽操作（归 `3D-07`）。
- 不把 3D 网格或射线类型放入 `Scripting.Managed` 公共引擎核心（拾取算法归可选 3D 代码与工程管线）。

## Capabilities

### New Capabilities

- `sceneview-mesh-picking`: 维度无关的视口选中回调契约与基于工程相机及世界变换的 3D 网格射线拾取。

### Modified Capabilities

无。

## Impact

- `3D-06`（前置：`3D-01` `verify-3d-math-conventions`、`3D-01b` `add-unity-sceneview-camera`、`3D-05` `add-transform-3d-relations`）。
- 涉及 `Scripting/Managed/ProjectRendering.cs`、`Scripting/Managed/Editor/{ImGuiEditorShell,EditorSceneDocument}.cs`、可选 3D C# 射线拾取代码、`Samples/Mesh3D/CAResources/Game/SceneRenderer.cs` 与 CPU/双后端回归用例。
