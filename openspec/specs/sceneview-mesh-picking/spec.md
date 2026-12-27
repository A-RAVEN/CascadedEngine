# sceneview-mesh-picking Specification

## Purpose

在编辑器宿主提供维度无关的预览视口受控选中请求契约（`ViewportFrame.RequestSelection`），并在可选 3D 数学与示例工程层提供纯 CPU 视口像素反投影射线生成与两阶段网格拾取（AABB 粗筛 + Möller–Trumbore 精确相交），实现 SceneView 左键直接选物、点空清空与 Inspector/`F` 聚焦联动。

## Requirements

### Requirement: 维度无关的预览视口选中请求契约

宿主 MUST 在 `ViewportFrame` 上提供仅对预览视口生效的受控选中请求入口，用于同步更新编辑器当前选中实体并联动 Inspector 与 Hierarchy。在非预览视口、试玩运行中、待确认切换态或回调生命周期外调用时，系统 MUST 按既有生命周期守卫拒绝或忽略，不得破坏文档状态或暴露编辑器内部对象。

#### Scenario: 预览视口选中实体联动 Inspector 并受生命周期保护
- **WHEN** 预览管线在 `Render` 回调内调用 `frame.RequestSelection(entityId)`，随后在 `Render` 返回后再次调用该 `frame` 的 `RequestSelection`，或在试玩期间调用
- **THEN** 合法调用更新编辑器选中态并驱动 Inspector 展示该实体；回调外调用抛出生命周期异常；试玩期间调用不改写编辑文档选中态

### Requirement: SceneView 左键射线拾取最近可见网格

3D 预览管线 MUST 基于 `3D-01` 相机投影约定与 `3D-05` 世界变换，在 SceneView 左键单击（排除 `Alt+左键` 环绕、右键漫游及拖拽）时发射世界空间射线，选中沿射线最近的可见网格实体，点击空白区域时清空选中，且与 `F` 键聚焦无缝协同。

#### Scenario: 前后遮挡与非均匀缩放/层级实体的最近命中判定
- **WHEN** 场景中沿视线方向前后摆放两个网格（含经父子层级与非均匀缩放变换的网格），分别点击重叠区域、仅后方可见区域、上下非对称目标以及空白背景
- **THEN** 点击重叠区域命中前方较近实体；点击仅后方可见区域命中后方实体；上下非对称点击与双后端实际像素位置一致（无 Y 翻转）；点击空白清空选中；命中后按 `F` 键准确聚焦该实体

#### Scenario: 相机导航手势不误触发拾取
- **WHEN** 用户在 SceneView 中执行 `Alt+左键` 环绕、右键自由漫游或左键大幅拖拽
- **THEN** 不会触发 `LeftClicked` 拾取，原有实体选中状态保持不变
