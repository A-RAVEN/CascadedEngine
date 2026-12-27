# sceneview-transform-gizmos Specification

## Purpose

在引擎/编辑器宿主提供 2D/3D 通用的维度无关视口拖拽与受控 Transform 编辑契约（`IImGui` `kSceneViewNav*` 位标志与 `ViewportFrame.RequestTransformEdit` 的 `Preview`/`Commit`/`Cancel` 三阶段及 Inspector 旋转/缩放编辑），并将全部 3D 三轴 Gizmo 射线命中、拖拽求解、父级矩阵逆变换与叠加顶点构造下放至可选 `Packages/Math3D` 包及项目渲染管线。

## Requirements

### Requirement: 维度无关的预览视口 Transform 编辑与撤销契约

宿主与 `Scripting.Managed` MUST 在不引入任何 3D 几何或物理依赖的前提下，在 `IImGui` 视口标志与 `ViewportFrame` 上提供预览视口拖拽输入与受控 Transform 编辑契约（支持 `Preview`、`Commit`、`Cancel` 三阶段），并在非预览、试玩中、回调外或非有限数值时拒绝或忽略，确保取消操作精准恢复拖动前状态与脏标记。

#### Scenario: 拖拽提交与取消的生命周期和脏标记保护
- **WHEN** 预览管线在 `Render` 回调内对选中实体执行 `Preview` 更新随后 `Cancel`，再执行新一轮 `Preview` 并 `Commit`，以及在 `Render` 返回后或试玩期间调用 `RequestTransformEdit`
- **THEN** `Cancel` 精确恢复实体的原始 `Position`/`Rotation`/`Scale` 与原始 `Dirty` 状态；`Commit` 落定新 Transform 并置 `Dirty = true`；回调外调用抛出生命周期异常；试玩期间或非有限数值调用不改写编辑文档

### Requirement: SceneView 3D 平移/旋转/缩放 Gizmo 交互与渲染

可选 `Packages/Math3D` 与 3D 预览管线 MUST 提供针对选中实体的三轴平移、旋转与缩放 Gizmo（支持 `W/E/R` 切换模式、左键优先命中轴拖拽、`Esc`/右键取消、父子层级局部坐标换算及场景顶层叠加绘制），与自由相机导航和网格拾取零冲突，提交后可保存并重开保持一致。

#### Scenario: 平移、旋转、缩放拖拽、层级换算与取消回滚
- **WHEN** 在 SceneView 选中一个实体（含带父级旋转/缩放的子实体），分别切换 `Translate`/`Rotate`/`Scale` 模式命中 X/Y/Z 轴拖拽，测试中途取消以及提交后保存并重新打开场景
- **THEN** 拖拽沿目标轴准确更新实体局部 Transform（非目标轴无漂移）；中途取消恢复到拖动前位姿；提交后保存并重开场景读取到一致的 Transform；点击 Gizmo 轴时不误选中后方网格，相机导航手势不误触发 Gizmo 拖拽

#### Scenario: 双后端 SceneView Gizmo 可见渲染与交互验收
- **WHEN** 在 Vulkan 与 D3D12 的编辑器预览视口中选中 3D 网格实体并执行 Gizmo 渲染与拖拽验收
- **THEN** SceneView 输出像素中出现可见的三轴 Gizmo 颜色（红/绿/蓝），且拖拽提交后实体在场景中的渲染位置与保存字节同步变化
