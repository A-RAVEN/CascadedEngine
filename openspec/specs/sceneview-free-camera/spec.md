# sceneview-free-camera Specification

## Purpose

为编辑器宿主与 `IMGUIContext` 定义维度无关的视口导航输入与焦点契约，并基于 `3D-01` 已验证数学约定在可选 3D 数学包及 `Samples/Mesh3D` 中提供 Unity 风格自由 SceneView 相机手势、聚焦与热重载保态。

## Requirements

### Requirement: 维度无关的视口导航与焦点输入契约

编辑器宿主与 `IMGUIContext` MUST 通过纯标量 `SceneViewRect` 与托管 `ViewportFrame` 向预览视口提供帧间隔、自由飞行移动轴、`Alt+左键` 环绕增量、局部指针坐标、状态标志位及当前选中实体 UUID，同时 MUST 保留既有 `ViewportPointer` 字段兼容且不在宿主侧引入任何 3D 依赖。文本输入焦点激活或 SceneView 不可见时，飞行与聚焦按键 MUST 保持为零。

#### Scenario: 文本输入与非悬停隔离保护
- **WHEN** `ImGui::GetIO().WantTextInput` 为真或 SceneView 窗口不可见/未激活漫游，用户按下 `W/A/S/D/Q/E/F`
- **THEN** `SceneViewRect` 输出的飞行轴为 `(0, 0, 0)` 且 `FrameSelectedPressed` 为假，相机状态零变化

#### Scenario: 空工程与纯 2D 工程保持零 3D 依赖
- **WHEN** 构建并运行空工程或纯 2D 渲染管线工程
- **THEN** 工程仍只消费公开 `ViewportFrame`，不引入 3D 相机或 3D 数学依赖，既有 `ViewportPointer` 调用零回归

### Requirement: Unity 风格自由 SceneView 相机手势与状态连续性

3D 预览相机 MUST 基于 `3D-01` 已验证的右手 Y 向上数学约定支持完整 Unity 风格导航：右键按住自由视角（绕眼点旋转并同步焦点）与 `WASD/QE` 自由飞行、`Shift`/`Ctrl` 变速、右键滚轮调节飞行速度、`Alt+左键` 绕焦点环绕、中键平移、非右键滚轮缩放，以及 `F` 键聚焦选中实体（无选中时回退全场景），并在脚本热重载间保留完整相机状态（含飞行速度）。

#### Scenario: 右键自由视角与 WASD/QE 飞行及变速
- **WHEN** 预览相机处于右键按住态，分别输入鼠标偏移、前移/横移/升降轴（`W/D/E`）、`Shift` 加速、`Ctrl` 减速及滚轮调速
- **THEN** 仅旋转时眼点位置保持不变且焦点同步随朝向更新（切到 `Alt+左键` 环绕或缩放无视角跳变）；移动方向严格与相机局部前/右及世界 Y 轴一致，速度随 `deltaSeconds`、变速倍率与滚轮调节精确缩放，俯仰角夹紧在合法范围内

#### Scenario: Alt+左键环绕、中键平移、滚轮缩放与 F 键聚焦选中实体
- **WHEN** 非右键态下分别执行 `Alt+左键` 拖拽、中键拖拽、滚轮缩放，以及选中偏离原点的实体后触发 `F` 键聚焦
- **THEN** `Alt+左键` 保持焦点不变绕其旋转；中键按视角平面平移焦点与眼点；滚轮缩放与焦点距离；`F` 键将焦点移至选中实体世界包围盒中心并调整距离以容纳目标，同时保持当前朝向不变，双后端离屏像素反映相机视角的真实变化
