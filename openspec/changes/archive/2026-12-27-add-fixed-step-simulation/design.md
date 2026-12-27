## Context

`Scripting/Managed/GameInput.cs` 当前只把帧间隔 `DeltaSeconds` 传给 `IGameScript.OnUpdate(GameUpdateContext)`。物理、角色移动与计时器逻辑在可变 `DeltaSeconds` 下会出现数值漂移、窗口卡顿后单步过大穿模以及暂停/慢动作难以统一控制的问题。按 `docs/ROADMAP.md` 与 `AGENTS.md` 接口封装原则，引擎核心只提供维度无关的模拟时钟与会话控制对象，更新顺序完全由工程脚本掌握。

## Goals / Non-Goals

**Goals:**
- 提供纯 C#、零 3D/物理依赖的 `FixedStepClock`、`FixedStepContext`、`FixedStepResult`，支持固定步长、暂停、时间缩放、帧时长上限与单帧最大补帧上限。
- 每个 `GameSession` / 试玩会话持有独立 `FixedStepClock` 实例（经 `GameUpdateContext.Simulation` 访问），停止试玩或新会话启动时重置状态。
- 工程在 `OnUpdate` 中显式编排固定步长回调与常规更新的先后顺序，并通过 `Alpha = Accumulator / FixedDeltaSeconds` 支持表现层插值。

**Non-Goals:**
- 不在 `IGameScript` 新增强制的 `OnFixedUpdate` 虚方法（避免破坏既有工程脚本与接口封装）。
- 不引入任何 3D 数学或 Jolt 物理类型到 `Scripting.Managed`。

## Decisions

1. **显式拉取式 `FixedStepClock`（工程决定更新顺序）**：
   - API 形状：
     - `FixedStepClock(double fixedDeltaSeconds = 1.0 / 60.0, int maxSubStepsPerFrame = 8, double maxFrameDeltaSeconds = 0.25)`
     - 可写属性：`FixedDeltaSeconds`（有限且 `> 0`）、`MaxSubStepsPerFrame`（`>= 1`）、`MaxFrameDeltaSeconds`（有限且 `> 0`）、`TimeScale`（有限且 `>= 0`）、`Paused`（`bool`）。
     - 只读状态：`Accumulator`、`Alpha`（`Clamp(Accumulator / FixedDeltaSeconds, 0, 1)`）、`StepIndex`（`ulong`）、`ElapsedFixedTime`（`double`）、`ClampedCatchUpCount`（`ulong`）。
     - 推进方法：`FixedStepResult Advance(double frameDeltaSeconds, Action<FixedStepContext> onStep)` 与 `void Reset()`。
   - 理由：工程可在固定步长前采样/锁存输入、在每步内按需执行「角色 → 物理 → 触发器」、步后执行相机插值与渲染提交，彻底避免框架隐式调度顺序冲突。
2. **防螺旋退化（Spiral-of-Death）截断规则**：
   - 合法 `frameDeltaSeconds`（有限且 `>= 0`）先经 `Math.Min(frameDeltaSeconds, MaxFrameDeltaSeconds) * TimeScale` 缩放后累加；
   - 若 `Paused` 或 `TimeScale == 0`，本帧执行 `0` 步，`Accumulator` 与 `Alpha` 保持冻结；
   - 单帧最多执行 `MaxSubStepsPerFrame` 步；若达上限后 `Accumulator >= FixedDeltaSeconds`，将 `Accumulator` 归零并递增 `ClampedCatchUpCount`，确保恢复流畅后立即回到正常节奏而不是把积压带入后续帧。
   - 若回调 `onStep` 抛异常，不吞异常且保留已完成的步数计数，不破坏时钟有限不变量。
3. **会话隔离**：
   - `GameSession` 持有会话级 `FixedStepClock` 并通过 `GameUpdateContext.Simulation` 透传；每次试玩会话启动（`PlayLifetime` 切换）提供全新/重置的时钟，确保两次试玩从完全一致的初始步数与零累加器开始。

## Risks / Trade-offs

- **浮点累加误差导致 `60 * (1/60)` 差 `1e-16` 少跑一步** → 步进循环判定使用极小容差（如 `Accumulator + 1e-12 >= FixedDeltaSeconds`），并在扣减后将微小负残差夹回 `0.0`，避免确定性测试出现偶发掉步。
- **既有 `new GameUpdateContext(dt, input)` 调用方兼容** → `Simulation` 使用 `init` 可选属性并默认 `null`（会话启动路径自动填充），不破坏现有签名与单测。
