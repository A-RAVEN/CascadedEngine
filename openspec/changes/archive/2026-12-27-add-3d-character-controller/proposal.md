## Why

进入 `3D-14` 第三人称 3D 物理沙盒前，需要在 `3D-10` 固定步长、`3D-11` 场景刚体与 `3D-12` 空间查询之上完成一套稳定的 3D 角色控制器：能够按固定步长消费玩法移动与跳跃输入，在平面与可通行斜坡上顺畅行走并阻挡过陡峭壁，可靠落地与跳跃，并能稳定推动场景中的动态箱子。同时需要把通用玩法输入从单键 `MoveForward` 扩展为完整的四向移动 + 跳跃（保持 100% 向后兼容）。

## What Changes

- 在 `Scripting/Managed/GameInput.cs` 与 `GameSession.cs` 维度无关地扩展 `PlayerInputSnapshot`：新增 `MoveBackward`（`S`）、`MoveLeft`（`A`）、`MoveRight`（`D`）、`Jump`（`Space`）四个 `ButtonState`（保留既有 `MoveForward` 与双参构造函数 100% 兼容，沿用同一焦点切换/释放守卫），不引入任何 3D 或物理依赖。
- 在可选 `Packages/Jolt` 包中新增角色控制器组件与运动学物理驱动（`CharacterMotor3D` `[SceneComponent("physics.character")]`、`CharacterInput3D`、`CharacterState3D`、`CharacterController3D`）：
  - 基于 `3D-12` 胶囊体扫掠（`SweepCapsule`）实现贴地检测、可通行坡度判定（默认 `MaxSlopeDegrees = 45°`，可通行斜坡沿切面平滑上下、超限陡坡滑落不攀爬）、多轮滑动防穿墙与微间距防卡滞；
  - 严格按 `3D-10` 固定步长消费输入（支持帧间跳跃按键锁存，避免高/低帧率下短按丢失），实现受控重力、跳跃起跳速度与落地复位；
  - 与 `3D-11` `JoltSceneWorld` 协同：在 Jolt 世界中维护角色运动学胶囊刚体（占用独立 `Character` 层且查询自动忽略自身），碰撞动态刚体（如箱子）时施加有界水平推力冲量推动箱子移动，并将最新位姿经 `3D-01` 写回试玩副本 `Transform`（零修改编辑文档、停止试玩释放）。

## Non-goals

- 不把角色控制器放进 `Scripting.Managed` 核心或强加给空工程/2D 工程。
- 不在本 change 内实现第三人称跟随相机、出生点或完整关卡搭建（归 `3D-14`）。
- 不在本 change 内实现台阶自动攀爬（Step-up）、蹲伏缩放、移动平台继承速度或动画状态机。

## Capabilities

### New Capabilities

- `character-controller-3d`: 维度无关的玩法四向移动/跳跃输入快照扩展与基于 Jolt 空间查询和固定步长的 3D 角色控制器（落地、坡面、跳跃、推箱）。

### Modified Capabilities

无。

## Impact

- `3D-13`（前置：`3D-10` `add-fixed-step-simulation`、`3D-11` `instantiate-jolt-scene-bodies`、`3D-12` `add-jolt-spatial-queries`；为 `3D-14` `build-third-person-sandbox` 的直接前置）。
- 涉及 `Scripting/Managed/{GameInput.cs,GameSession.cs}`、新增 `Packages/Jolt/CharacterController3D.cs`、`Test/GameInputTests/` 与 `Test/Jolt/`。
