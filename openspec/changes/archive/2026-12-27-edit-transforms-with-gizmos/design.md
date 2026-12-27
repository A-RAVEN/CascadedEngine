# Design: SceneView Transform Edit Contract & Optional 3D Gizmos (`3D-07`)

## Context

- `IImGui.h` 中的 `SceneViewRect` 已包含 `pointerX`、`pointerY`、`navFlags`（`uint32_t` 位掩码），且已用于视口指针交互与 `3D-06` 左键网格拾取。
- `ViewportFrame.RequestSelection` 已建立了"项目预览管线向编辑器宿主发起受控文档意图，宿主校验生命周期与试玩态后统一执行"的封装模式。
- 依据 `AGENTS.md` 接口封装规范及引擎精简原则：
  - **引擎/编辑器宿主层**只承载 2D/3D 通用的原始视口拖拽状态与 `Transform` 预览/提交/取消契约，不承载任何 3D 绘制设施、3D 几何或 3D 数学；
  - **可选包与项目层**（`Packages/Math3D` + 项目 `IViewportPipeline`）自行决定 Gizmo 外观、维度（2D 或 3D）、命中算法与叠加绘制方式。

## Decisions

### D1. 零 ABI 布局变更的通用视口工具标志
在 `IImGui.h` 现有 `navFlags`（`uint32_t`）继续向上分配位标志，不修改 `SceneViewRect` 结构体大小和字段偏移：
- `kSceneViewNavLeftDown = 1u << 7`（SceneView 捕获到非 `Alt` 左键按住）
- `kSceneViewNavLeftPressed = 1u << 8`（SceneView 悬停内本帧非 `Alt` 左键刚按下）
- `kSceneViewNavLeftReleased = 1u << 9`（左键本帧释放）
- `kSceneViewNavCancelPressed = 1u << 10`（拖拽期间按下 `Escape` 或右键取消）
- `kSceneViewNavToolTranslate = 1u << 11`（非右键漫游且非文本输入时按下 `W`）
- `kSceneViewNavToolRotate = 1u << 12`（同上按下 `E`）
- `kSceneViewNavToolScale = 1u << 13`（同上按下 `R`）

当 `RightHeld` 为真时，`W/E` 继续归属相机移动，不置位工具切换标志；`Alt+左键` 仍归属环绕手势，不置位 `LeftPressed`/`LeftDown`。该组标志完全维度无关，2D 项目可直接用于 2D 平移/旋转/缩放或框选工具。

### D2. `ViewportFrame.RequestTransformEdit` 预览/提交/取消三阶段契约
在 `Scripting/Managed/ProjectRendering.cs` 新增：
```csharp
public enum TransformEditPhase { Preview = 0, Commit = 1, Cancel = 2 }
```
`ViewportFrame.RequestTransformEdit(string entityId, TransformEditPhase phase, float3 position, float3 rotation, float3 scale)`：
- 仅在 `Live` 为真时允许调用（回调外抛生命周期异常）。
- 非 `ViewportPurpose.Preview` 或试玩中 / 待确认切换时静默忽略，不污染文档。
- `Preview` 与 `Commit` 校验所有 9 个浮点分量有限（非有限值拒绝且不改写实体）。
- `EditorSceneDocument` 在首个 `Preview` 时记录 `(preEntityId, prePosition, preRotation, preScale, preDirty)`：
  - `Preview`：实时写回选中实体 Transform 供本帧与 Inspector 同步展示，保持 `dirty = preDirty`（避免拖动中途取消留下假脏标记）。
  - `Commit`：写入最终 Transform，置 `dirty = true`，清除临时快照。
  - `Cancel`：将实体 Transform 精确恢复为 `pre*` 并还原 `dirty = preDirty`，清除临时快照。

### D3. `Packages/Math3D/TransformGizmo3D.cs`（可选 3D 包，纯 CPU 几何与求解）
- 仅在项目显式引用 `Packages/Math3D` 时编译与使用；2D 项目不引用该包，完全零开销。
- **枢轴与尺寸**：枢轴为选中实体的世界位置（来自 `3D-05` `TransformHierarchy3D`）；Gizmo 世界半径按 `distance(cameraPos, pivot) * 0.16f` 自适应，确保近远视角下屏幕大小恒定。
- **命中优先级**：`LeftPressed` 时优先对当前模式的 X/Y/Z 轴做射线命中检测（轴杆最近距离阈值与屏幕半径成比例；旋转环按射线与轴法平面交点半径落入 `[0.82R, 1.18R]` 判定）。命中 Gizmo 即进入 `ActiveAxis != None` 拖拽态，并消费本次左键事件（不再触发 `RayPicking3D` 选物）。
- **拖拽求解**：
  - **Translate**：将当前与起始视线射线投影到过枢轴的轴直线，得世界位移 `deltaWorld`；若实体存在父级，经 `TransformHierarchy3D.TryGetParentWorldMatrix` 求逆转换到父局部空间后加到初始局部 `Position`。
  - **Rotate**：在过枢轴、法线为所选世界轴的平面上求射线交点，计算相对起始交点的有符号夹角 `deltaAngle`，构造世界增量四元数 `Quaternion.CreateFromAxisAngle(axisWorld, deltaAngle)`，乘以初始世界旋转后按父世界旋转求逆换算为局部欧拉 XYZ（`Space3D.ApplyRigidPose`）。
  - **Scale**：沿实体局部轴方向在世界空间做射线直线投影，将沿轴位移比值映射为对应局部轴的缩放乘子（钳制绝对值 `>= 0.01f`，保持原有符号与有限性）。
- **项目侧叠加绘制**：`BuildOverlayTriangles(...)` 仅返回纯 CPU 顶点数据（位置 + RGB 颜色），由项目自身的 `IViewportPipeline`（如 `Samples/Mesh3D`、`Samples/PhysicsSandbox3D`）自行提交到自己的渲染通道中，引擎侧零 3D Gizmo 绘制代码。

### D4. Inspector Transform 同步完善
`EditorSceneDocument.DrawInspector` 当前仅提供 `Position` `X/Y/Z` 输入；本批同步补充 `Rotation` 与 `Scale` 输入框并做有限性校验，确保视口拖拽与 Inspector 显示/手输完全同源。

## Risks / Trade-offs
- **旋转环视线近乎平行平面时的退化**：当射线与旋转平面夹角过小时（`|dot(rayDir, axisNormal)| < 0.08f`），回退到屏幕切线投影角度计算，避免除零或角度跳变。
- **拖拽中途切换选中或重载脚本**：`DocumentGeneration` 或 `SelectedEntityId` 变化时自动中止拖拽状态，不向错误实体提交 Transform。
