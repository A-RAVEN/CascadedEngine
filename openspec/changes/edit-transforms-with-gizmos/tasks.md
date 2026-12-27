# Tasks: SceneView 3D Transform Gizmos (`3D-07`)

## 1. 复核与红态基线
- [ ] 1.1 在 `Test/Math3DTests` 与 `Test/GameInputTests` 补充 `TransformGizmo3D` 与 `ViewportFrame.RequestTransformEdit` 红态基线用例，确认实现前编译/断言失败。

## 2. 宿主与托管维度无关视口编辑契约
- [ ] 2.1 在 `IMGUIContext/header/IMGUIContext/IImGui.h` 与 `IMGUIContext/IMGUIContext.cpp` 扩展通用 `kSceneViewNav*` 位标志（左键按下/按住/释放、`Esc` 取消、非漫游非输入通用工具切换键 `W/E/R`），保持 `SceneViewRect` ABI 布局不变且零 3D 耦合。
- [ ] 2.2 在 `Scripting/Managed/ProjectRendering.cs`、`EditorSceneDocument.cs` 与 `ImGuiEditorShell.cs` 实现 `ViewportNavFlags` 映射、2D/3D 通用的 `ViewportFrame.RequestTransformEdit` 三阶段守卫（`Preview`/`Commit`/`Cancel`）及 Inspector `Rotation`/`Scale` 编辑控件。

## 3. 可选 `Packages/Math3D` 3D Gizmo 求解与项目侧 `Samples/Mesh3D` 接入
- [ ] 3.1 实现 `Packages/Math3D/TransformGizmo3D.cs`（屏幕等大缩放、三轴射线命中、平移/旋转/缩放拖拽与父级局部坐标换算、纯 CPU 顶点生成，零 GPU/Jolt 依赖）。
- [ ] 3.2 在 `Samples/Mesh3D/CAResources/Game/SceneRenderer.cs` 由项目管线自主接入 `TransformGizmo3D`（模式切换、优先命中防误选、拖拽提交与取消、项目侧清深度顶层叠加绘制）。

## 4. 验证与文档同步
- [ ] 4.1 补齐并运行 `Test/Math3DTests`（正向 + `--negative`）与 `Test/GameInputTests` 回归，验证三轴求解、父子换算、取消回滚、非有限拒绝与生命周期守卫。
- [ ] 4.2 扩展 `TestEditorAgentControl`（Vulkan 与 D3D12）验证 Gizmo 顶层像素可见、拖拽取消回滚不标脏、拖拽提交保存重开一致，并运行 RelWithDebInfo `--render-fixtures` + Debug 构建、`CoreTests`、`check_interface_encapsulation.py`、`Samples/Empty` & `Samples/TwoPass2D` 零 `Math3D`/Gizmo 依赖核查及 `run_gpu_regression.py`；写入 `evidence/verification.md` 并同步 `docs/testing.md` 与 `docs/ROADMAP.md`。
