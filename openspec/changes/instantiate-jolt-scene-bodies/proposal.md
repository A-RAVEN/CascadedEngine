## Why

当前可选 Jolt 包（`Packages/Jolt`）只支持创建默认无旋转的 `Box` 刚体并读取其位姿，既没有与场景自定义组件（`3D-02`～`3D-04`）及父子世界变换（`3D-05`）打通，也缺少球体/胶囊体、斜坡旋转、物理材质参数、试玩副本自动写回与停止试玩释放闭环。要把场景里摆放的地面、斜坡与动态箱子真正跑起来，需要基于 `3D-01`/`3D-04`/`3D-05`/`3D-10` 在可选 Jolt 包内建设完整的场景物理实体实例化与写回层。

## What Changes

- 扩展可选原生模块 `Packages/Jolt/{World.h,Native.cpp}` 与托管层 `Packages/Jolt/JoltRuntime.cs`：
  - 支持多物体层（如 `Static` / `Dynamic` / `Character` / `Trigger` 等至多 16 层）与旋转位姿（`position` + `quaternion`）创建 `Box`、`Sphere`、`Capsule` 三类碰撞体；
  - 支持静态（`Static`）、运动学（`Kinematic`）与动态（`Dynamic`）三种运动类型，以及质量、摩擦、弹性、阻尼、重力系数与休眠配置；
  - 支持刚体销毁、位姿设置、线速度读写、冲量施加与活跃/计数查询。
- 在可选 `Packages/Jolt` 包中声明场景物理组件（经 `3D-02`～`3D-04` 编解码与持久化体系接入，不进入 `Scripting.Managed` 核心）：`BoxCollider3D`（`physics.box_collider`）、`SphereCollider3D`（`physics.sphere_collider`）、`CapsuleCollider3D`（`physics.capsule_collider`）与 `RigidBody3D`（`physics.rigidbody`）。
- 实现 `JoltSceneWorld`（实现 `IDisposable` 并支持挂接 `PlayLifetime`）：从试玩副本 `Scene` 按 `3D-05` 世界变换实例化全部碰撞体/刚体，建立 `BodyId ↔ EntityId` 双向映射；经 `3D-10` `FixedStepClock` 驱动物理步进，并通过 `3D-01` `Space3D.ApplyRigidPose` 仅把动态刚体位姿写回试玩副本（保留缩放、不触碰编辑源文档）；停止试玩后自动释放原生世界与刚体，再次试玩从完全一致的初始状态开始。

## Non-goals

- 不向 `Scripting.Managed` 或 C++ 引擎核心引入任何 Jolt 头文件、类型或依赖（空工程、2D 工程与未引用 Jolt 的 `Mesh3D` 保持零物理依赖）。
- 不在本 change 内实现任意三角网格碰撞体（MeshCollider）、关节约束或布娃娃系统。
- 不在本 change 内实现空间射线/扫掠查询（归 `3D-12`）或角色控制器（归 `3D-13`）。

## Capabilities

### New Capabilities

- `jolt-scene-bodies`: 可选 Jolt 包的多形状/多层级场景刚体实例化、固定步长步进、试玩副本位姿写回与试玩生命周期释放。

### Modified Capabilities

无。

## Impact

- `3D-11`（前置：已归档 `3D-01`/`3D-04`/`3D-05`、`3D-10` `add-fixed-step-simulation` 及已归档可选 Jolt 包）。
- 涉及 `Packages/Jolt/{World.h,Native.cpp,JoltRuntime.cs,Cascaded.Jolt.csproj}`、新增 `Packages/Jolt/{JoltSceneComponents.cs,JoltSceneWorld.cs}` 及 `Test/Jolt/{WorkerTests.cpp,Fixture/,Managed/}`。
