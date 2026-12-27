## Why

当前场景实体只有扁平的自身 `Transform`，编辑器里的组织和运行时空间跟随尚未分离，也无法表达“灯挂在移动平台上”或“复合关卡道具随父节点整体变换”的空间关系。进入 `3D-06` 视口拾取、`3D-07` Gizmo 编辑和 `3D-11` 物理沙盒前，需要一套按 UUID 表达父子空间跟随、可校验循环与悬空引用的可选 3D 层级变换能力。

## What Changes

- 基于已归档的 `3D-02`～`3D-04` 自定义场景组件机制，新增可选 3D 空间父节点组件 `[SceneComponent("transform.parent")]`（保存父实体 UUID），与编辑器分组/Hierarchy 列表排序严格解耦，兼容无父组件的历史 v1～v3 场景。
- 基于 `3D-01` 已验证的 3D 数学约定实现可复用的 C# `TransformHierarchy` 解析器：按拓扑顺序计算局部到世界矩阵与世界位姿（支持非均匀缩放与多级嵌套）、支持带保持世界位姿选项的 `Reparent`（重挂父节点）。
- 显式处理异常拓扑与边界条件：检测并拒绝自引用与任意长度循环引用（如 `A → B → A`）并产出可读诊断且不产生 NaN 或栈溢出；父节点缺失或被删除时安全回退为根节点并报告失效引用，不破坏场景原始数据。
- 接入 `Samples/Mesh3D` 的渲染遍历（含 `MeshEcs` 与普通路径）以及 `EditorSceneCamera` 的世界包围盒计算，验证编辑保存重开、试玩副本隔离与 Inspector 编辑父节点引用后的双后端渲染结果。

## Non-goals

- 不修改 C++ 核心或 `Scene` 内核结构（不引入引擎级全局场景树，不把层级关系强加给空工程或纯 2D 工程）。
- 不在本 change 内实现编辑器 Hierarchy 面板的拖拽重排 UI 或编辑器文件夹分组持久化。
- 不在本 change 内实现刚体物理回写或骨骼动画层级。

## Capabilities

### New Capabilities

- `scene-transform-hierarchy`: 按 UUID 表达的可选 3D 父子空间跟随、局部/世界变换传播、循环检测与失效父引用保护。

### Modified Capabilities

无。

## Impact

- `3D-05`（前置：`3D-01` `verify-3d-math-conventions`、已归档 `3D-03`/`3D-04`）。
- 涉及可选 3D C# 空间变换代码、`Samples/Mesh3D/CAResources/Game/{SceneRenderer,EditorSceneCamera,SceneView}.cs`、`Samples/Mesh3D/CAResources/Game/Ecs/MeshViews.cs`、CPU 单元测试与双后端离屏渲染验证。
