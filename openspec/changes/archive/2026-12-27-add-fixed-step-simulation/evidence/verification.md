# `add-fixed-step-simulation`（3D-10）验收记录

## 交付内容

1. **维度无关固定步长模拟时钟（`Scripting/Managed/FixedStepSimulation.cs`）**
   - 实现 `FixedStepClock`、`FixedStepContext`、`FixedStepResult`：支持配置 `FixedDeltaSeconds`、`MaxSubStepsPerFrame`、`MaxFrameDeltaSeconds`、`TimeScale`、`Paused`、`Reset()` 与 `Advance(frameDeltaSeconds, onStep)`。
   - 浮点边界容差（`1e-12`）保证 `60 × (1/60)` 精确触发 60 步；长帧触发补帧上限后丢弃多余积压并统计 `ClampedCatchUpCount` 防止螺旋退化；非法/非有限参数抛出 `ArgumentOutOfRangeException` 且不污染时钟状态。
2. **会话级隔离接入（`Scripting/Managed/GameInput.cs` & `GameSession.cs`）**
   - 每个 `GameSession` 持有独立 `FixedStepClock` 并通过 `GameUpdateContext.Simulation` 暴露，宿主不替工程隐藏调度，工程在 `OnUpdate` 中显式编排执行顺序；每次试玩重启创建独立会话时钟，初始状态归零；`Samples/Empty` 保持零 3D/Jolt 依赖。

## 验证结果

- **纯 CPU 单测（`Test/GameInputTests`）**：`dotnet run --project Test\GameInputTests\GameInputTests.csproj -p:NuGetAudit=false` → **PASS**（`FixedStepTests` 覆盖 60 帧精确累加、`Alpha`、暂停冻结、`TimeScale` 0/0.5/2.0、补帧上限截断恢复、非法参数不污染状态、工程自定顺序及 `EditorScenePlay` 两轮试玩独立时钟重置）。
- **双配置构建、核心单测、接口封装与 GPU 回归**：
  - RelWithDebInfo（`.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`）与 Debug（`python build.py --config Debug --no-configure --offline-fetch --with-tracy`）：均 **BUILD SUCCESSFUL**，`CoreTests.exe` **PASS**，`check_interface_encapsulation.py` **0 violations**。
  - `python Tools\run_gpu_regression.py --exe out\build\x64-relWithDebugInfo\bin\GPUBackendTester.exe`：Vulkan 16/16 + D3D12 16/16 **PASS**；`EMPTY_NO_JOLT=PASS`。
