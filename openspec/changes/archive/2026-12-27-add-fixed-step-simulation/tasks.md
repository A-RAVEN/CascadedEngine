## 1. 固定步长模拟时钟与会话接入

- [x] 1.1 [P] [US1] 核实 `Scripting/Managed/GameInput.cs`、`GameSession.cs`、`Host.cs` 与 `Test/GameInputTests/` 现状，记录改前缺少固定步长累加器与会话时钟控制的红态基线。
- [x] 1.2 [US1] 在 `Scripting/Managed/FixedStepSimulation.cs` 实现 `FixedStepClock`、`FixedStepContext`、`FixedStepResult`（固定步长、暂停、时间缩放、最大帧时长、最大补帧上限、浮点边界容差与非法参数校验）。
- [x] 1.3 [US1] 将每会话独立 `FixedStepClock` 接入 `GameSession` / `GameUpdateContext.Simulation`（试玩启动/重置时清零状态），保留全部既有 `GameUpdateContext` 构造兼容性与零 3D/物理依赖。

## 2. 单测、回归、文档同步与编译验证

- [x] 2.1 [US1] 在 `Test/GameInputTests/` 新增完整单测覆盖常规累加、`Alpha`、时间缩放（0 / 0.5 / 2.0）、暂停冻结、长帧补帧上限防螺旋退化、非法输入不污染状态、工程自定义更新顺序与试玩重启重置；运行 `CoreTests.exe`、`Tools/check_interface_encapsulation.py` 与 `Tools/run_gpu_regression.py`。
- [x] 2.2 [US1] 同步更新 `openspec/specs/fixed-step-simulation/spec.md`、`docs/testing.md` 与 `docs/ROADMAP.md` 并留存轻量化验收证据。
- [x] 2.3 [US1] 编译验证与修复：运行 `build.bat --offline-fetch --with-tracy --render-fixtures` 与 Debug 构建直到 `BUILD SUCCESSFUL`。
