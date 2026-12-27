## 1. 父引用组件与层级变换求解器

- [ ] 1.1 [P] [US1] 核实 `3D-01` 数学约定及 `3D-02`～`3D-04` 自定义场景组件注册与持久化路径，设计可选 `[SceneComponent("transform.parent")]` 与 `TransformHierarchy` 契约并记录改前子节点不随父节点移动的红态基线。
- [ ] 1.2 [US1] 实现可选 `TransformParent` 场景组件与 `TransformHierarchy` 世界矩阵/位姿求解器：按行向量约定 `World(child) = Local(child) * World(parent)` 拓扑求值，支持多级嵌套与非均匀缩放/旋转组合。
- [ ] 1.3 [US2] 实现自引用、任意长度循环引用与缺失父引用的显式检测、可读诊断与安全降级，以及带环拒绝和 `keepWorldPose` 选项的 `Reparent`（退化矩阵拒绝写 NaN）。

## 2. 示例集成、双后端验证、文档同步与编译验证

- [ ] 2.1 [US1] 将 `TransformHierarchy` 接入 `Samples/Mesh3D`（含 `SceneRenderer`、`MeshEcs` 的 `MeshViews` 与 `EditorSceneCamera` 世界包围盒计算），保持无父组件历史场景完全向后兼容。
- [ ] 2.2 [US1] [US2] 新增纯 CPU 单元测试覆盖三级嵌套、非均匀缩放、`Reparent(keepWorldPose)`、自引用/环/缺失父引用诊断与无 NaN 保护；在 Vulkan 与 D3D12 双后端验证父子联动像素、保存重开一致及试玩副本隔离，运行 `Tools/run_gpu_regression.py` 与 `Tools/check_interface_encapsulation.py`。
- [ ] 2.3 [US1] [US2] 同步更新 `openspec/specs/scene-transform-hierarchy/spec.md`、`docs/testing.md` 与 `docs/ROADMAP.md` 并留存轻量化验收证据。
- [ ] 2.4 [US1] [US2] 编译验证与修复：运行 `build.bat --offline-fetch --with-tracy --render-fixtures`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
