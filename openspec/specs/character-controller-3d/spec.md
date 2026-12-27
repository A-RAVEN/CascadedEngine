# character-controller-3d Specification

## Purpose

在 `Scripting.Managed` 向后兼容地提供维度无关的五动作玩法输入快照（`MoveForward`/`MoveBackward`/`MoveLeft`/`MoveRight`/`Jump`），并在可选 `Packages/Jolt` 包中提供基于 `3D-10` 固定步长、`3D-11` 场景刚体与 `3D-12` 胶囊扫掠的 `CharacterController3D` 与 `[SceneComponent("physics.character")]` 组件，实现落地、可通行斜坡、陡坡阻挡、跳跃、推箱及试玩隔离写回。

## Requirements

### Requirement: 维度无关的四向移动与跳跃玩法输入快照

`Scripting.Managed` 的玩法输入通道与 `PlayerInputSnapshot` MUST 在保持既有 `MoveForward` 与双参构造 100% 兼容的前提下，扩展提供 `MoveBackward`、`MoveLeft`、`MoveRight` 与 `Jump` 动作状态，并遵循既有的焦点切换与释放边沿规则，且不引入任何 3D 或物理依赖。

#### Scenario: 五动作边沿检测与焦点切换保护
- **WHEN** 窗口输入分别触发 `W/S/A/D/Space` 的按下、按住、短按、释放及焦点目标切换
- **THEN** `PlayerInputSnapshot` 准确报告每个动作的 `Pressed`/`Held`/`Released` 状态，目标切换时已按住的按键需重新按下才触发，既有单键测试与调用方零回归

### Requirement: 固定步长 3D 物理角色控制器（落地、坡面、跳跃与推箱）

可选 `Packages/Jolt` 包 MUST 提供基于 `3D-10` 固定步长、`3D-11` 场景刚体与 `3D-12` 胶囊扫掠的 `CharacterController3D` 与 `[SceneComponent("physics.character")]` 组件，能够处理空中下落落地、可通行斜坡行走、超限陡坡阻挡、受控跳跃与推动动态箱子，并将角色位姿仅写回试玩副本而不污染编辑文档。

#### Scenario: 落地、可通行斜坡与超限陡坡判定
- **WHEN** 角色从空中下落至水平地面、沿 30° 可通行斜坡前进、以及向 65° 超限陡坡（高于 `MaxSlopeDegrees = 45°`）前进
- **THEN** 角色稳定落于地面并置 `IsGrounded = true`；沿 30° 斜坡可平滑上升且高度显著增加；面对 65° 陡坡无法攀爬（高度不持续上升）且不会穿模

#### Scenario: 固定步长跳跃与推动动态箱子
- **WHEN** 在落地态经帧间输入锁存触发跳跃（并在不同渲染帧率如 30Hz vs 120Hz 下对比固定步长结果），以及驱动角色水平撞向放在地面上的动态箱子
- **THEN** 跳跃后角色离地上升到预期高度区间并重新落地（空中重复按跳不二段跳），不同渲染帧率下经固定步长得到的跳跃顶点与水平位移一致；水平推撞箱子时箱子产生明显正向位移且角色与箱子速度位置全有限无 NaN，停止试玩后编辑文档保持原位
