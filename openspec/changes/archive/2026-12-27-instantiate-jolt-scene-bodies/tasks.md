## 1. Jolt 原生 C ABI 与托管刚体能力扩展

- [x] 1.1 [P] [US1] 核实 `Packages/Jolt/{World.h,Native.cpp,JoltRuntime.cs}` 与 `Test/Jolt/` 现状，记录改前仅支持无旋转 `Box` 且无场景组件实例化的红态基线。
- [x] 1.2 [US1] 扩展 `Packages/Jolt/{World.h,Native.cpp}` 与 `JoltRuntime.cs`：支持 16 对象层、带旋转的 `Box`/`Sphere`/`Capsule` 刚体创建、`Static`/`Kinematic`/`Dynamic` 运动类型、物理材质与阻尼/重力参数、刚体销毁、位姿/线速度读写与冲量施加（保留旧 `AddBox` 兼容）。

## 2. 可选场景物理组件与 `JoltSceneWorld` 实现

- [x] 2.1 [US1] 在 `Packages/Jolt` 新增 `BoxCollider3D`、`SphereCollider3D`、`CapsuleCollider3D`、`RigidBody3D` 自定义场景组件并启用 `Cascaded.AssetGenerator` 编译期生成编解码器，确认 `Scripting.Managed` 与 `Samples/Empty` 零 Jolt 依赖。
- [x] 2.2 [US1] [US2] 实现 `JoltSceneWorld`（基于 `3D-05` 世界变换实例化静态/动态/父子实体、`BodyId ↔ EntityId` 映射、接入 `3D-10` `FixedStepClock` 步进、经 `3D-01` `Space3D.ApplyRigidPose` 仅写回试玩副本保留缩放、非法实体诊断、挂接 `PlayLifetime` 释放）。

## 3. 验证、文档同步与编译验证

- [x] 3.1 [US1] [US2] 在 `Test/Jolt/` 补充 C++ 与托管验收用例：地面+斜坡+动态箱子/球体/胶囊体物理运动、父子静态平台、非法尺寸诊断、编辑文档零修改、停止试玩释放、重复试玩一致性与可回收程序集卸载（`NativeModuleTests` + `JoltWorkerTests`）；运行 `Tools/check_interface_encapsulation.py` 与 `Tools/run_gpu_regression.py`。
- [x] 3.2 [US1] [US2] 同步更新 `openspec/specs/jolt-scene-bodies/spec.md`、`docs/testing.md` 与 `docs/ROADMAP.md` 并留存轻量化验收证据。
- [x] 3.3 [US1] [US2] 编译验证与修复：重建 `out/jolt`（`CascadedJoltNative` + `JoltWorkerTests`）并运行 `build.bat --offline-fetch --with-tracy --render-fixtures` 直到 `BUILD SUCCESSFUL`。
