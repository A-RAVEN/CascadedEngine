## Context

已归档的 `add-optional-jolt-physics` 已验证 `CascadedJoltNative.dll` 经引擎共享 worker 池并行运行与可回收 `AssemblyLoadContext` 卸载；`3D-01` 验证了 `JoltPose ↔ RigidPose3D ↔ Transform` 的四元数/欧拉互通与缩放保留；`3D-05` 提供了迭代式世界变换求解；`3D-10` 提供了 `FixedStepClock`。当前 `Packages/Jolt/World.h` 仅支持无旋转 `Box` 与 2 个固定层（0/1），无法表达斜坡旋转、球/胶囊碰撞体、对象层过滤及场景实体绑定。

## Goals / Non-Goals

**Goals:**
- 在 `Packages/Jolt` 原生 C ABI 与托管层支持带旋转的 `Box`/`Sphere`/`Capsule` 碰撞体、`Static`/`Kinematic`/`Dynamic` 运动类型、至多 16 个对象层及完整刚体参数/速度/冲量接口。
- 定义可选 `[SceneComponent]`（`physics.box_collider`、`physics.sphere_collider`、`physics.capsule_collider`、`physics.rigidbody`），可保存进 `.scene` JSON（v4）并在 Inspector 编辑。
- 实现 `JoltSceneWorld`：从试玩副本场景经 `3D-05` 世界变换创建静态地面、旋转斜坡与动态箱子/球体/胶囊体，按 `3D-10` 固定步长推进并仅向试玩副本写回动态位姿，停止试玩后释放并支持重复试玩与程序集回收。

**Non-Goals:**
- 不修改 `Scripting.Managed` 核心或 `Scene` 数据结构，不让空工程/2D 工程产生任何 Jolt 依赖。
- 不实现复杂凸包/静态三角网碰撞体与约束关节。

## Decisions

1. **多对象层与宽相分层策略（`World.h`）**：
   - 保持 2 个宽相层（`0 = NonMoving`、`1 = Moving`）并扩展为 16 个对象层（`0..15`）：
     - 约定 `Layer 0`（Default Static）映射到 `NonMoving`；`Layer 1..15`（Dynamic / Character / Trigger / 自定义层）映射到 `Moving`；
     - 静态运动类型（`Static`）与动态/运动学碰撞（不与同宽相静态互碰），动态/运动学默认与其他层发生碰撞；保留现有 `AddBox(x,y,z,hx,hy,hz,moving)` 旧 C ABI 100% 兼容。
2. **原生 C ABI 扩展（`Native.cpp`）**：
   - 新增纯 C POD `BodyCreateDesc`（`shapeType: Box=0/Sphere=1/Capsule=2`、`pos[3]`、`rot[4]`、`dims[3]`、`motionType: Static=0/Kinematic=1/Dynamic=2`、`objectLayer`、`mass`、`friction`、`restitution`、`linearDamping`、`angularDamping`、`gravityFactor`、`allowSleeping`、`userData`）与 `AddBody(world, const BodyCreateDesc*)`；
   - 新增 `RemoveBody`、`SetBodyPose`、`SetLinearVelocity`、`GetLinearVelocity`、`AddImpulse`、`AddImpulseAtPosition`、`IsBodyActive`、`GetBodyCount`，全部 `noexcept` 且校验空指针/非法数值/非正尺寸返回安全错误码。
3. **场景组件与世界变换对齐（`JoltSceneComponents.cs` & `JoltSceneWorld.cs`）**：
   - `Cascaded.Jolt.csproj` 引用 `Packages/Math3D/Cascaded.Math3D.csproj` 与 `Cascaded.AssetGenerator`（分析器），自动生成 `Cascaded.Generated.Cascaded.Jolt.SceneComponents.Register(registry)`，工程按需在 `IProjectSceneComponents.RegisterSceneComponents` 中登记；
   - 实例化时先用 `TransformHierarchy3D.Solve(scene)` 获取每个实体的世界矩阵与无缩放世界刚体位姿（`TryExtractWorldPose`），将实体世界绝对缩放分别乘入碰撞体局部偏移 `Center` 与尺寸（Box 各轴独立缩放；Sphere 取最大轴绝对缩放；Capsule 半径取 `max(|sx|, |sz|)`、半高取 `|sy|`）；
   - 有碰撞体但无 `RigidBody3D` 的实体默认实例化为 `Static` 静态刚体（方便直接摆放地面与斜坡）；尺寸非正或变换非有限时跳过该实体并记录可读诊断，绝不崩溃或写入 NaN；
   - 物理步进后仅对 `Dynamic` 刚体写回试玩副本 `Transform`：根实体直接 `Space3D.ApplyRigidPose` 保留缩放；若动态实体有父节点，则按父节点世界矩阵的逆计算局部刚体位姿再写回（不可逆父矩阵安全跳过并记录诊断）。
4. **试玩隔离与释放**：
   - `JoltSceneWorld` 实现 `IDisposable`，由工程通过 `update.Play.TryRegister(sceneWorld)` 绑定到当次 `PlayLifetime`；试玩结束时 `PlayLifetime.Finish()` 自动调用 `Dispose()` 销毁原生 `JoltWorld` 并清空全部映射，编辑文档全程零改动。

## Risks / Trade-offs

- **胶囊体最小半高/半径约束**：Jolt `CapsuleShape` 要求 `halfHeight >= 0` 且 `radius > 0`（总高度 = `2 * (halfHeight + radius)`），托管侧与原生侧双端校验并拒绝非正值。
- **父节点存在非均匀缩放时动态刚体回写局部姿态**：提取刚体位姿时用 `TryExtractWorldPose` 与父逆矩阵安全回写，并在文档和单测中覆盖根动态体、静态斜坡与父级静态平台的标准用法。
