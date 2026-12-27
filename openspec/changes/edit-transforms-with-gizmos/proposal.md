# Change: SceneView Transform Edit Contract & Optional 3D Gizmos (`3D-07`)

## Why

完成 `3D-01b` 自由相机与 `3D-06` SceneView 网格点选后，开发者可以在视口里浏览和点选实体，但修改实体的位置、旋转与缩放仍只能在 Inspector 里手填数字（且当前 Inspector 仅暴露了 `Position` 三个输入框，尚未展示 `Rotation` / `Scale`）。为了支撑后续 2D/3D 关卡的直观搭建，需要在引擎/编辑器侧提供**维度无关的视口拖拽输入与受控 Transform 编辑契约**（未来 2D 项目可复用同一契约实现 2D 矩形/平移/旋转/缩放 Gizmo），并将全部 3D Gizmo 数学、射线命中与叠加几何下放到可选 `Packages/Math3D` 包和项目渲染管线中，让不涉足 3D 的工程零额外依赖。

## What Changes

1. **宿主与 `Scripting.Managed` 维度无关编辑契约**（2D/3D 通用，零 3D/物理依赖）：
   - 在 `IMGUIContext`（`IImGui.h` / `IMGUIContext.cpp`）中仅通过扩展 `kSceneViewNav*` 位标志（不改动 `SceneViewRect` 结构体布局）传递预览视口的通用左键按下/按住/释放、取消键（`Escape`）与通用工具模式键（`W/E/R`，仅在非右键漫游且非文本输入时生效）。
   - 在 `Scripting/Managed/ProjectRendering.cs` 同步 `ViewportNavFlags` 位标志，并在 `ViewportFrame` 上新增受生命周期/预览/非试玩/有限值守卫的 `RequestTransformEdit(string entityId, TransformEditPhase phase, float3 position, float3 rotation, float3 scale)` 公开契约（2D 与 3D 项目共用）。
   - 在 `EditorSceneDocument` 实现预览态拖动（`Preview`：实时更新内存实体 Transform 并缓存拖动前快照与原始 `dirty` 标记）、提交（`Commit`：落定最终值并标脏）与取消（`Cancel`：精准恢复拖动前 Transform 与 `dirty` 状态）；同步在 Inspector 补齐 `Rotation` 与 `Scale` 有限数值编辑控件，与视口拖拽同源。
2. **可选 `Packages/Math3D/TransformGizmo3D.cs`（下放至可选 3D 包，纯 CPU、零 GPU/Jolt 依赖）**：
   - 提供 `GizmoMode`（`Translate` / `Rotate` / `Scale`）、`GizmoAxis`（`None` / `X` / `Y` / `Z`）与状态机 `TransformGizmo3D`。
   - 按相机到枢轴距离计算屏幕等大缩放，提供三轴射线命中检测（平移/缩放轴杆 + 旋转三正交圆环）、拖拽求解（通过 `3D-05` `TransformHierarchy3D` 父矩阵求逆正确写回带父级实体的局部 `Transform`；旋转遵循 `3D-01` 四元数/欧拉约定；缩放保持非零有限）以及用于项目渲染器绘制的三轴彩色三角形网格生成（红 X / 绿 Y / 蓝 Z / 悬停与激活轴高亮黄）。
3. **项目侧接入示例（`Samples/Mesh3D`）**：
   - 在 `Samples/Mesh3D/CAResources/Game/SceneRenderer.cs` 由项目管线自主集成 `TransformGizmo3D`：`W/E/R` 切换模式，左键优先命中 Gizmo 轴进行拖拽/提交/`Esc` 取消（命中 Gizmo 时不误触发背后网格拾取），并在预览视口选中实体时由项目自身渲染管线叠加绘制三轴 Gizmo。
4. **三层验证与回归**：
   - `Test/Math3DTests`：平移/旋转/缩放三轴命中与拖拽求解、带父级实体的局部坐标换算、`Esc` 取消恢复、非有限输入拦截与错轴反例。
   - `Test/GameInputTests`：`ViewportFrame.RequestTransformEdit` 的生命周期/试玩/非预览/取消不标脏/提交标脏守卫（纯维度无关验证）。
   - `TestEditorAgentControl`（Vulkan 与 D3D12）：验证 SceneView 渲染可见 Gizmo 像素、合成拖拽修改 Transform 并保存重开一致、取消操作精准回滚且不误标脏；同时核查 `Samples/Empty` 与 `Samples/TwoPass2D` 零 `Math3D`/Gizmo 依赖。

## Impact

- Affected specs: 新增 `sceneview-transform-gizmos` 主规范；扩展 `IMGUIContext` `kSceneViewNav*` 通用位标志（保持 `SceneViewRect` 布局不变）。
- Affected code: `IMGUIContext/header/IMGUIContext/IImGui.h`、`IMGUIContext/IMGUIContext.cpp`、`Scripting/Managed/ProjectRendering.cs`、`Scripting/Managed/Editor/EditorSceneDocument.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`Packages/Math3D/TransformGizmo3D.cs`、`Samples/Mesh3D/CAResources/Game/SceneRenderer.cs`、`Test/Math3DTests/`、`Test/GameInputTests/`、`Test/GPUBackendTester/`。
- Interface encapsulation: `IMGUIContext` 与 `Scripting.Managed` 保持 100% 维度无关，不引入任何 3D Gizmo 几何、矩阵求解、绘制设施或 Jolt 引用；2D 项目（`Samples/TwoPass2D`）与空工程（`Samples/Empty`）零受影响。
