## Why

现有 ThreadManager 仍记录任务和空闲区间，原先推进 TimerSystem 历史的测试入口已经移除。需要确认真实运行时是否积累数据、哪些模块在写入，以及计时对任务基准的影响。

## What Changes

- US1 建立可重放的原生计时对照，覆盖无采集、旧采集和主动推进历史三种条件。
- US2 跟踪各线程事件数量、容量、发布进度和模块实例身份，分开报告常驻内存与仍被引用的数据。
- US3 留存可供新后端复用的测试负载、判据和脱敏基线，结论允许未复现。

## Non-goals

不把静态推断定为泄漏，不在本次改写调度、修订线上帧定义或引入第三方库。

## Capabilities

### New Capabilities

- `profiler-overhead-audit` — 插桩对照实验与可核验证据。

### Modified Capabilities

无。

## Impact

P 系列起点。涉及 TimerSystem、TimerSystem_Impl、ThreadManager、原生测试和 Tools。观测辅助只进测试配置，旧实现退出后仍可离线复算。
