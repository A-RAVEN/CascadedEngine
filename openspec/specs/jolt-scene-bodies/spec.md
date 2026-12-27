# jolt-scene-bodies Specification

## Purpose

在可选 `Packages/Jolt` 包中提供多对象层、多形状（`Box`/`Sphere`/`Capsule`）与 `Static`/`Kinematic`/`Dynamic` 场景刚体组件及 `JoltSceneWorld` 桥接层，按 `3D-05` 世界变换实例化场景物理体、按 `3D-10` 固定步长推进并仅将动态位姿按 `3D-01` 约定写回试玩副本，停止试玩后自动释放并保持 `Scripting.Managed` 与空/2D 工程零 Jolt 依赖。

## Requirements

### Requirement: 可选 Jolt 场景碰撞体与刚体组件及多形状实例化

可选 `Packages/Jolt` 包 MUST 提供可由场景组件系统持久化与编辑的碰撞体和刚体组件（`Box`、`Sphere`、`Capsule` 与 `Static`/`Kinematic`/`Dynamic`），并能基于 `3D-05` 世界变换在原生 Jolt 世界中正确实例化静态地面、旋转斜坡与动态刚体，同时保持 `Scripting.Managed` 核心与未选用物理的工程零 Jolt 依赖。

#### Scenario: 地面、旋转斜坡与动态箱子/球体/胶囊体实例化与模拟
- **WHEN** 场景包含静态水平地面、绕轴倾斜的静态斜坡（可带父节点变换）以及上方摆放的动态箱子/球体/胶囊体，经 `JoltSceneWorld` 实例化并使用 `3D-10` `FixedStepClock` 步进
- **THEN** 静态地面与斜坡保持静止，动态箱子在重力下落到斜坡后沿斜坡方向滑动/滚落并最终稳定停在地面上，球体与胶囊体均按真实物理姿态更新且无 NaN

#### Scenario: 非法尺寸或非有限变换的安全诊断
- **WHEN** 某实体碰撞体尺寸非正（`<= 0`）或包含 `NaN`/`Infinity` 变换
- **THEN** `JoltSceneWorld` 拒绝为该非法实体创建刚体并产出包含实体 ID 的可读诊断，绝不崩溃，场景内其余合法刚体继续正常模拟

### Requirement: 试玩副本位姿写回隔离与生命周期释放

`JoltSceneWorld` MUST 仅将动态刚体位姿通过 `3D-01` 约定写回试玩副本 `Scene`（保留实体原始缩放），不得修改编辑文档；试玩停止或 `Dispose()` 后 MUST 释放底层原生世界与刚体，保证再次试玩从完全一致的初始状态开始且脚本程序集可正常回收。

#### Scenario: 试玩隔离、停止释放与重复试玩一致性
- **WHEN** 从同一 `SceneAsset` 实例化编辑文档与试玩副本，在试玩副本上运行 `JoltSceneWorld` 步进后停止试玩并释放，随后发起第二轮试玩
- **THEN** 试玩期间编辑文档 `Transform` 零变化、试玩副本动态实体保留原始 `Scale` 并更新位置与旋转；停止后旧 `JoltSceneWorld` 拒绝后续 `Step`（抛 `ObjectDisposedException`）；第二轮试玩从相同初始位姿起跑并产生一致轨迹，可回收 `AssemblyLoadContext` 正常卸载
