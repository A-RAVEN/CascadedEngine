## Context

当前 `Scripting/Managed/Scene/Scene.cs` 中的实体只保存平级 `Transform`，编辑器的层级/排序与运行时空间跟随按设计应解耦（见 `docs/ROADMAP.md` 阶段 5）。已归档的 `3D-02`～`3D-04` 已提供源生成自定义场景组件、持久化与 Inspector 编辑能力；`3D-01` 将固化局部 TRS 矩阵、四元数与位姿转换约定。

## Goals / Non-Goals

**Goals:**
- 以可选自定义场景组件 `[SceneComponent("transform.parent")]` 表达实体间的空间跟随关系（父实体 UUID），不修改 `Scene` 内核结构，完全兼容不含该组件的旧场景。
- 提供可复用的 C# `TransformHierarchy` 世界变换解析器（复用 `3D-01` 数学约定）：支持多级父子组合（含非均匀缩放与旋转传播）、循环/自引用检测与拒绝、缺失父引用安全降级以及可选保持世界位姿的 `Reparent`。
- 将世界变换接入 `Samples/Mesh3D` 渲染（普通路径与 `MeshEcs` 路径）与预览相机包围盒计算，在双后端验证父节点平移/旋转后子节点跟随渲染、保存重开一致及试玩副本隔离。

**Non-Goals:**
- 不在 C++ 或 `Scripting.Managed` 核心中内置强制的父子场景树数据结构。
- 不实现编辑器 Hierarchy 面板的拖拽重排或文件夹分组。
- 不在本 change 内做局部增量脏标记优化（后续随大规模场景负载再评估）。

## Decisions

1. **按 UUID 表达父引用组件（与编辑器分组解耦）**：
   - 定义可选组件 `[SceneComponent("transform.parent")] public struct TransformParent { public string ParentId; }`（空或空白视为无父节点）。
   - 理由：直接复用 `3D-02`～`3D-04` 的源生成编解码器、场景 JSON 持久化与 Inspector 编辑，零引擎核心改动，旧 v1～v3 场景无需迁移即可加载。
2. **带环检测与拓扑缓存的世界矩阵求解（`TransformHierarchy`）**：
   - 每次求解按实体 ID 建索引表，维护三态标记（未访问 / 栈上访问中 / 已求值）。
   - 按 `3D-01` 行向量约定组合：`World(child) = Local(child) * World(parent)`（行向量 `v * M_local * M_parent`）。
   - 若遇到自引用（`parentId == entity.Id`）或回边（访问中节点），记录可读诊断（点名参与环的实体 ID），将断开边后的节点按局部矩阵安全求值，绝不栈溢出或输出 NaN。
   - 若 `ParentId` 指向不存在的实体，记录缺失父引用诊断并回退为局部矩阵，不篡改源场景组件数据（便于用户修复或重开）。
3. **保持世界位姿的重挂（`Reparent`）**：
   - 当调用方请求重挂且 `keepWorldPose = true` 时，利用 `3D-01` 的刚体/矩阵逆计算新局部变换 `Local' = World_old * Inverse(World_newParent)`（对不可逆退化父矩阵显式返回错误，不写 NaN），并在成环前直接拒绝重挂。
4. **渲染与预览集成**：
   - `Samples/Mesh3D` 的 `SceneRenderer`（含 `MeshEcs` 的 `MeshViews`）与 `EditorSceneCamera.Fit` / `FrameSelected` 统一经 `TransformHierarchy` 获取每个实体的世界矩阵，确保预览画面、试玩副本与相机聚焦三处一致。

## Risks / Trade-offs

- **父节点存在非均匀缩放叠加子节点旋转时产生切变（shear）** → `WorldMatrix` 精确保留完整 4×4 矩阵用于渲染与拾取；提取 `WorldPose`（平移 + 旋转）或 `Reparent(keepWorldPose)` 时明确文档化并校验非退化缩放，禁止写入 NaN。
- **多处重复求解世界矩阵的开销** → 每帧快照内只求一次世界矩阵表供当帧绘制与相机复用，复杂度 `O(N)`。
