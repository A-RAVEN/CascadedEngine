## 1. 玩法四向移动与跳跃输入扩展

- [ ] 1.1 [P] [US1] 核实 `Scripting/Managed/{GameInput.cs,GameSession.cs}` 与 `Test/GameInputTests/` 现状，记录改前仅支持 `MoveForward` 且无角色控制器的红态基线。
- [ ] 1.2 [US1] 在 `Scripting/Managed/{GameInput.cs,GameSession.cs}` 扩展多动作通道（`MoveForward`/`MoveBackward`/`MoveLeft`/`MoveRight`/`Jump`），保留旧构造兼容、共享焦点切换语义并保持 `Scripting.Managed` 零 3D/物理依赖。

## 2. 3D 角色控制器实现

- [ ] 2.1 [US2] 在 `Packages/Jolt/CharacterController3D.cs` 实现 `[SceneComponent("physics.character")]`（`CharacterMotor3D`）、`CharacterInput3D`、`CharacterState3D` 与 `CharacterController3D`：基于 `3D-12` `SweepCapsule` 与 `3D-11` 运动学胶囊实现落地探测、可通行斜坡行走、超限陡坡阻挡、帧间跳跃锁存、固定步长重力/跳跃、多轮扫掠防穿墙、动态箱子推力与试玩副本位姿写回。

## 3. 验证、文档同步与编译验证

- [ ] 3.1 [US1] [US2] 在 `Test/GameInputTests/` 新增五动作输入与焦点切换单测；在 `Test/Jolt/` 新增角色控制器完整物理验收（下落落地、30° 斜坡攀爬、65° 陡坡阻挡、跳跃与空中禁二段跳、30Hz vs 120Hz 固定步长一致性、推箱位移、试玩隔离与释放）；运行 `Tools/check_interface_encapsulation.py` 与 `Tools/run_gpu_regression.py`。
- [ ] 3.2 [US1] [US2] 同步更新 `openspec/specs/character-controller-3d/spec.md`、`docs/testing.md` 与 `docs/ROADMAP.md` 并留存轻量化验收证据。
- [ ] 3.3 [US1] [US2] 编译验证与修复：重建 `out/jolt` 并运行 `build.bat --offline-fetch --with-tracy --render-fixtures` 与 Debug 构建直到 `BUILD SUCCESSFUL`。
