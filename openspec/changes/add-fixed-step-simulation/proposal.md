## Why

当前游戏脚本的 `OnUpdate(GameUpdateContext)` 只接收渲染帧的可变 `DeltaSeconds`，既没有固定步长累加器、暂停、时间缩放与补帧上限控制，也缺乏跨试玩会话的确定性模拟时钟抽象。进入 `3D-11` Jolt 场景刚体、`3D-12` 空间查询与 `3D-13` 3D 角色控制前，必须先提供维度无关、由工程掌控更新顺序的固定步长模拟时钟能力，防止变帧率引起物理穿模或长帧螺旋退化（spiral of death）。

## What Changes

- 在 `Scripting/Managed` 新增维度无关的固定步长模拟时钟与会话控制契约（`FixedStepClock` / `FixedStepContext` / `FixedStepResult`）：支持配置固定步长 `FixedDeltaSeconds`、暂停 `Paused`、时间缩放 `TimeScale`、单帧最大输入时间裁剪 `MaxFrameDeltaSeconds` 与单帧最大补帧上限 `MaxSubStepsPerFrame`。
- 将每个游戏会话独立的 `FixedStepClock` 通过 `GameUpdateContext.Simulation` 暴露给游戏脚本，宿主不替工程隐藏执行固定步长回调——工程在 `OnUpdate` 中显式调用 `Advance(update.DeltaSeconds, step => ...)` 决定输入采样、角色控制、物理步进与渲染准备的先后顺序。
- 明确异常输入与边界保护：对 `NaN` / `Infinity` / 负 `deltaSeconds`、非正固定步长、负 `TimeScale` 或非法补帧上限抛出确定性参数异常；暂停或 `TimeScale == 0` 时零步进且保留累加余量与插值系数 `Alpha ∈ [0, 1)`；触发补帧上限时截断多余积压并统计 `ClampedCatchUpCount`，避免长帧后持续滞后。
- 保证试玩会话切换与重启时模拟时钟完全重置，不遗留上一轮累加器或步进计数，且不向空工程/2D 工程引入任何 3D 或物理依赖。

## Non-goals

- 不在 C++ 宿主或 `Scripting.Managed` 内强行接管工程的 `OnFixedUpdate` 调度顺序或新增隐藏回调接口。
- 不在本 change 内引入网络回滚、确定性状态快照录制或多线程物理步进。
- 不修改渲染帧循环或 `IMGUIContext` 帧时间契约。

## Capabilities

### New Capabilities

- `fixed-step-simulation`: 维度无关的固定步长模拟时钟、暂停/时间缩放/补帧上限控制及工程自主更新顺序契约。

### Modified Capabilities

无。

## Impact

- `3D-10`（可独立推进，为 `3D-11` `instantiate-jolt-scene-bodies` 与 `3D-13` `add-3d-character-controller` 的直接前置）。
- 涉及 `Scripting/Managed/FixedStepSimulation.cs`、`Scripting/Managed/GameInput.cs`、`Scripting/Managed/GameSession.cs`、`Scripting/Managed/Host.cs` 及 `Test/GameInputTests/`。
