# fixed-step-simulation Specification

## Purpose

在 `Scripting.Managed` 提供维度无关、零 3D/物理依赖的固定步长模拟时钟（`FixedStepClock`）及游戏会话控制契约（`GameUpdateContext.Simulation`），支持固定步长累加、暂停、时间缩放、补帧上限防螺旋退化与试玩重启重置，并把每帧更新顺序完全交由工程决定。

## Requirements

### Requirement: 维度无关的固定步长模拟时钟与参数控制

`Scripting.Managed` MUST 提供维度无关的固定步长模拟时钟（`FixedStepClock`）并通过游戏会话的 `GameUpdateContext.Simulation` 暴露，支持独立配置固定步长、暂停、暂停态单步推进（`RequestSingleStep()`）、时间缩放与单帧补帧上限，同时把每帧内固定步长与其它系统的执行顺序完全交由工程脚本决定。非法参数与非有限时间增量 MUST 被显式拒绝。

#### Scenario: 固定步长累加、时间缩放与插值系数
- **WHEN** 配置 `FixedDeltaSeconds = 1/60`、`TimeScale = 1.0`，依次输入零散帧时间（如多帧 `0.010s`）或调整 `TimeScale = 0.5` / `2.0`
- **THEN** 仅在累加达到固定步长时按顺序执行固定步长回调，`StepIndex` 与 `ElapsedFixedTime` 严格递增，`Alpha ∈ [0, 1)` 准确反映剩余累加比例，时间缩放按比例改变步进频率

#### Scenario: 暂停冻结、单步推进与补帧上限防螺旋退化
- **WHEN** 将时钟置为 `Paused = true` 并输入正帧时间；随后调用 `RequestSingleStep()` 再输入 2 帧正时间；最后取消暂停并输入极大卡顿帧时间（如 `2.0s`，超过 `MaxFrameDeltaSeconds` 或 `MaxSubStepsPerFrame`）
- **THEN** 暂停期间执行 `0` 步且 `Accumulator` / `StepIndex` / `ElapsedFixedTime` 保持不变；调用 `RequestSingleStep()` 后首帧精确执行 `1` 步（`StepIndex + 1`、`ElapsedFixedTime + FixedDeltaSeconds`）、次帧执行 `0` 步并维持 `Paused = true`；恢复后大卡顿帧最多执行 `MaxSubStepsPerFrame` 步且丢弃多余积压、递增 `ClampedCatchUpCount`，后续正常帧立即恢复稳定步进

#### Scenario: 非法参数拒绝与试玩会话隔离重置
- **WHEN** 传入 `NaN` / `Infinity` / 负 `deltaSeconds`、非正固定步长、负 `TimeScale` 或 `< 1` 补帧上限，或停止并重新进入试玩会话
- **THEN** 非法输入抛出参数异常且不污染时钟状态；每次新试玩会话从 `StepIndex = 0`、`Accumulator = 0`、`ElapsedFixedTime = 0`、`PendingSingleSteps = 0` 开始，且工程可通过显式编排决定更新顺序
