## Context

`3D-10` 提供了工程主导顺序的固定步长时钟 `FixedStepClock`；`3D-11` 在 `Packages/Jolt` 提供了 `JoltSceneWorld`、静态/运动学/动态多形状刚体与试玩副本写回；`3D-12` 提供了按对象层掩码与 `ignoreBodyId` 过滤的 `SweepCapsule` / `Raycast`。目前 `PlayerInputSnapshot` 只有 `MoveForward` 单键，尚无角色控制器能消费移动/跳跃并在坡面与动态箱子间稳定运动。

## Goals / Non-Goals

**Goals:**
- 在 `Scripting/Managed/GameInput.cs` 向后兼容地扩展 `PlayerInputSnapshot` 为 `MoveForward`/`MoveBackward`/`MoveLeft`/`MoveRight`/`Jump`，复用统一输入边沿与窗口焦点切换规则。
- 在可选 `Packages/Jolt` 实现 `CharacterMotor3D` 组件与 `CharacterController3D`：支持平面与坡面行走、超限陡坡阻挡滑落、落地与跳跃、多轮扫掠防穿墙、推动动态箱子及试玩副本安全写回。
- 严格通过 `3D-10` 固定步长消费输入（含帧间 `Jump` 锁存），保证不同渲染帧率下跳跃高度与移动距离一致。

**Non-Goals:**
- 不在 `Scripting.Managed` 引入任何 3D 角色或 Jolt 依赖。
- 不在本 change 内实现第三人称跟随相机或完整关卡（留给 `3D-14`）。

## Decisions

1. **向后兼容的多动作玩法输入（`GameInput.cs` & `GameSession.cs`）**：
   - 将单通道 `GameInput` 重构为多通道 `ButtonChannel` 数组（`W` = Forward、`'S'` = Backward、`'A'` = Left、`'D'` = Right、`32` = Space/Jump），所有通道共享完全相同的 `RouteTo` 目标切换、`waitForRelease` 与边沿语义；
   - `PlayerInputSnapshot` 保留双参构造函数 `PlayerInputSnapshot(ulong Update, ButtonState MoveForward)`（其余四键默认 `default`），新全参构造函数填充全部 5 个动作；既有 `Test/GameInputTests` 与 `TestReferencedSceneMeshes` 零回归。
2. **基于 `3D-12` `SweepCapsule` 的固定步长角色移动管线（`CharacterController3D`）**：
   - 角色在 `JoltSceneWorld` 中拥有一个 `Kinematic` 胶囊体（`ObjectLayer = PhysicsLayers.Character = 2`），所有自身地面/移动扫掠均传入 `ignoreBodyId = characterBodyId`，并默认碰撞 `Static | Dynamic` 层。
   - **输入锁存（Latch）**：可变渲染帧调用 `LatchInput(PlayerInputSnapshot)` 或 `LatchInput(CharacterInput3D)`，把 `Jump.Pressed` 锁存直到下一个固定步长消费，保证低/高帧率下短按跳跃绝不丢失。
   - **固定步长更新顺序（每 `FixedDeltaSeconds`）**：
     1. **落地探测**：向下执行短距离 `SweepCapsule`（`probeDistance = SkinWidth + GroundSnapDistance`）。计算命中法线与 `+Y` 的夹角 `slopeDeg = Acos(Clamp(normal.Y, -1, 1)) * 180 / PI`；当 `slopeDeg <= MaxSlopeDegrees` 时判定 `IsGrounded = true`、`GroundNormal = normal`（并将向下速度归零）；若命中超限陡坡（`slopeDeg > MaxSlopeDegrees`）则 `IsGrounded = false` 且记录 `SteepSlopeNormal` 施加沿坡面向下滑动分量。
     2. **跳跃与重力**：当 `IsGrounded && jumpQueued` 时设置 `Velocity.Y = MathF.Sqrt(2f * Gravity * JumpHeight)` 并切为离地态；否则在离地态按 `Velocity.Y -= Gravity * dt` 积分重力。
     3. **水平移动与坡面投影**：将单位化水平期望方向投影到地面切平面（在可通行斜坡上沿坡面切线行走，上坡不卡顿、下坡贴合坡面）；
     4. **多轮扫掠-滑动（MoveAndSlide，最多 4 轮）**：每轮调用 `JoltSceneWorld.SweepCapsule`：
        - 前进安全距离 `max(0, hit.Distance - SkinWidth)`；
        - 若命中物体是 `Dynamic` 刚体且碰撞法线偏水平（非踩在箱顶），经 `JoltWorld.AddImpulse` / `AddImpulseAtPosition` 施加有界水平推力冲量（与角色质量/推力系数成正比且有速度上限保护），推动箱子平滑移动；
        - 沿命中法线裁剪剩余位移（若是墙面或超限陡坡，禁止向上攀爬分量）进入下一轮。
     5. **同步运动学胶囊与试玩场景**：调用 `JoltWorld.SetPose(characterBodyId, newPos, rot)` 更新 Jolt 世界中的角色胶囊，再经 `Space3D.ApplyRigidPose` 写回试玩副本 `Entity.Transform`。
3. **数值与边界保护**：
   - 校验胶囊半径 `> 0`、半高 `>= 0`、最大坡度 `∈ (0, 89]`、跳跃高度 `>= 0`、重力 `> 0`、移动速度 `>= 0`；非法参数构造时立即抛出明确异常，步进过程严格保证位置与速度有限无 `NaN`。

## Risks / Trade-offs

- **胶囊贴面浮点微小穿透导致下一帧 `fraction == 0` 卡死** → 保留 `SkinWidth = 0.02f` 安全退让距离，并在 `fraction == 0` 时按命中法线做极小脱出偏置（`normal * SkinWidth`）后再投影剩余位移。
- **推箱子时推力过大导致箱子飞出或穿墙** → 冲量按 `dt` 与目标推速上限封顶，且单步内推箱后由同一固定步长的 `JoltSceneWorld.Step` 统一解算刚体碰撞与摩擦，保证箱子稳定滑行不飞出。
