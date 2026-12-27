## 1. 维度无关视口选中回调契约

- [x] 1.1 [P] [US1] 核实 `ProjectRendering.cs`、`ImGuiEditorShell.cs` 与 `EditorSceneDocument.cs` 现状，记录改前 SceneView 无法向编辑器请求更新选中的红态基线。
- [x] 1.2 [US1] 在 `ViewportFrame` 新增预览视口受控选中入口 `RequestSelection(string entityId)`（带 `Live` 生命周期守卫、仅预览有效、试玩/待切换期忽略），在 `ImGuiEditorShell` / `EditorSceneDocument` 中应用选中并同步 Inspector 与 Hierarchy 高亮。

## 2. 3D 射线生成与网格拾取实现

- [x] 2.1 [US2] 基于 `3D-01` 相机投影约定与 `3D-05` 世界变换，实现纯 CPU 视口像素反投影射线生成器与两阶段网格拾取器（世界 AABB 粗筛 + Möller–Trumbore 局部/世界三角形精确相交、按真实世界距离选取最近可见命中）。
- [x] 2.2 [US2] 在 `Samples/Mesh3D` 的 `SceneRenderer` 中响应 `frame.Navigation.LeftClicked` 调用射线拾取与 `frame.RequestSelection`（点空清空），确认 `Alt+左键` 环绕、右键漫游与拖拽不误触发拾取，并与 `F` 键聚焦无缝联动。

## 3. CPU/双后端验证、文档同步与编译验证

- [x] 3.1 [US1] [US2] 新增纯 CPU 单元测试覆盖前后遮挡、上下非对称像素 Y 方向、非均匀缩放与父子层级网格拾取、点空清空及 `RequestSelection` 生命周期/试玩守卫；在 Vulkan 与 D3D12 双后端验证点选网格→Inspector 联动→`F` 键聚焦与导航手势隔离，运行 `Tools/run_gpu_regression.py` 与 `Tools/check_interface_encapsulation.py`。
- [x] 3.2 [US1] [US2] 同步更新 `openspec/specs/sceneview-mesh-picking/spec.md`、`docs/testing.md` 与 `docs/ROADMAP.md` 并留存轻量化验收证据。
- [x] 3.3 [US1] [US2] 编译验证与修复：运行 `build.bat --offline-fetch --with-tracy --render-fixtures`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
