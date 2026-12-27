# `instantiate-jolt-scene-bodies`（3D-11）验收记录

## 交付内容

1. **可选 Jolt 原生 C ABI 与托管层扩展（`Packages/Jolt/{World.h,Native.cpp,JoltRuntime.cs}`）**
   - 扩展为 16 对象层（`0..15`）+ 2 宽相层（`NonMoving`/`Moving`），新增纯 C POD `BodyCreateDesc` 与 `AddBody`/`RemoveBody`/`SetBodyPose`/`SetLinearVelocity`/`GetLinearVelocity`/`AddImpulse`/`AddImpulseAtPosition`/`IsBodyActive`/`GetBodyCount`/`OptimizeBroadPhase`，支持带旋转的 `Box`/`Sphere`/`Capsule` 与 `Static`/`Kinematic`/`Dynamic`，保留旧 `AddBox` 100% 兼容。
2. **可选场景物理组件与 `JoltSceneWorld`（`Packages/Jolt/{JoltSceneComponents.cs,JoltSceneWorld.cs,Cascaded.Jolt.csproj}`）**
   - 新增 `[SceneComponent]`：`BoxCollider3D`（`physics.box_collider`）、`SphereCollider3D`（`physics.sphere_collider`）、`CapsuleCollider3D`（`physics.capsule_collider`）、`RigidBody3D`（`physics.rigidbody`），由 `Cascaded.AssetGenerator` 编译期生成编解码器；`Scripting.Managed` 与 `Samples/Empty` 零 Jolt 依赖。
   - `JoltSceneWorld` 基于 `3D-05` 世界变换实例化地面、旋转斜坡、父子平台与动态刚体，结合 `3D-10` `FixedStepClock` 步进并仅将动态位姿按 `3D-01` `Space3D.ApplyRigidPose` 写回试玩副本（保留原始缩放），对非法尺寸/非有限变换记录含实体 ID 的诊断并安全跳过，绑定 `PlayLifetime` 自动释放。

## 验证结果

- **原生 Jolt worker 与确定性回归**：`out/jolt/build.bat` 编译成功；`JoltWorkerTests.exe` → `max position error 0.0000000`、`PASS`。
- **托管场景物理与生命周期卸载回归（`Test/Jolt/Managed/NativeModuleTests`）**：
  - `Jolt 3D-11 scene bodies verified (bodies=5, rampSlideBox=<11.694713, 0.49021313, -0.0016147783>, diags=1)`：覆盖地面+父子 `-30°` 旋转斜坡+动态非均匀缩放箱子滑落（缩放保留）+球体/胶囊体精确落地、非法负尺寸诊断、编辑文档零改动、释放后拒绝 `StepFixed`、重复试玩确定性一致，以及 `PASS startup, repeat play, compiled candidate rollback/retry, collected=3`。
- **工程构建、封装门禁与双后端 GPU 回归**：
  - `.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`：**BUILD SUCCESSFUL**；`EMPTY_NO_JOLT=PASS`；`check_interface_encapsulation.py`：**0 violations**；`run_gpu_regression.py`：Vulkan 16/16 + D3D12 16/16 **PASS**。
