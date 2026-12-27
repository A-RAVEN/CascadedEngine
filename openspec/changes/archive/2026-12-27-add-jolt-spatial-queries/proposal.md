## Why

有了 `3D-11` 的 Jolt 场景刚体实例化之后，玩法系统（包括 `3D-13` 3D 角色控制器的地面检测、坡面法线判定、前向防穿墙扫掠以及后续触发器/视线检测）需要向物理世界发射按层过滤的射线与形状扫掠，并将命中的底层刚体准确关联回场景实体 UUID。当前 `Packages/Jolt` 尚未暴露任何窄相查询或层过滤能力。

## What Changes

- 在 `Packages/Jolt/{World.h,Native.cpp}` 新增线程安全的物理空间查询 C ABI：
  - 按 16 位对象层掩码（`uint32_t layerMask`）与可选忽略刚体 ID（`uint32_t ignoreBodyId`）过滤；
  - 支持最近命中射线检测（`Raycast`）与按距离排序的多命中射线检测（`RaycastAll`）；
  - 支持形状扫掠（`SweepSphere`、`SweepCapsule`、`SweepBox`），返回命中分数 `fraction`、距离、世界命中点、世界表面法线、对象层与刚体 ID；
  - 支持球体重叠查询（`OverlapSphere`），返回所有重叠刚体 ID 与层信息。
- 在 `Packages/Jolt/JoltRuntime.cs` 与 `JoltSceneWorld.cs` 暴露强类型托管查询 API（`JoltQueryHit`、`Raycast`、`RaycastAll`、`SweepSphere`、`SweepCapsule`、`SweepBox`、`OverlapSphere`），自动将命中的 `BodyId` 解析为对应场景实体 UUID（`EntityId`），并对非有限输入、零长度方向、非正半径/最大距离与已销毁世界显式拒绝。

## Non-goals

- 不把物理查询接口放进 `Scripting.Managed` 核心或引擎渲染模块（查询完全归可选 `Packages/Jolt`）。
- 不在本 change 内实现连续碰撞事件回调队列（ContactListener）或异步多线程查询批。
- 不替换 `3D-06` 编辑器 SceneView 基于渲染网格的 CPU 射线拾取。

## Capabilities

### New Capabilities

- `jolt-spatial-queries`: 可选 Jolt 包的按层过滤射线、球体/胶囊体/盒体扫掠与重叠查询及场景实体 UUID 关联。

### Modified Capabilities

无。

## Impact

- `3D-12`（前置：`3D-11` `instantiate-jolt-scene-bodies`；为 `3D-13` `add-3d-character-controller` 的直接前置）。
- 涉及 `Packages/Jolt/{World.h,Native.cpp,JoltRuntime.cs,JoltSceneWorld.cs}` 与 `Test/Jolt/{WorkerTests.cpp,Fixture/,Managed/}`。
