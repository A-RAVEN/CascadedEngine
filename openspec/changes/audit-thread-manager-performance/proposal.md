## Why

旧版 Vulkan 已尝试用 TaskGraph 并行录制，新版编辑器的 Tracy 录制只看到主线程上的图执行。现有插桩基准按固定队列摊销整批时间，仍无法回答一次任务要等多久、工作多小适合串行，以及 C# 投递占多少开销。

## What Changes

- US1 建立可重复的 CPU 调度基准，对照直接计算、原生任务图、ParallelFor 和现有场景脚本任务，核对工作量和实际执行位置。
- US2 分别测量创建、入队、排队、执行、汇合与关停，覆盖嵌套、跨批、多生产者、空闲唤醒和负载不均。用 Tracy 解释选定样本。
- US3 保存可离线复算的原始数据与独立 HTML 报告，给出 T1 风险和 T2 优化项的证据、复测场景与判定规则。

## Non-goals

不调整生产调度算法、线程默认值或公开接口。不把编辑器帧率当作调度基准，不引入 stdexec、内置采集器或 GPU 依赖。

## Capabilities

### New Capabilities

- `thread-manager-benchmarks` — 调度工作负载、可比较的采样与回归判定。

### Modified Capabilities

无。

## Impact

多线程第一批 T0。复用 TaskSchedulerTests、ProfilerTests、现有 C# 场景任务和 Tracy 后端，新增测试与报告工具。沿用 profiler-overhead-audit 的配对方法，保留独立于采集器的基线。
