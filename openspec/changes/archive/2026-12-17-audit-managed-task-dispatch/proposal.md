## Why

原生显式提交优化并不直接表明托管场景任务也变快。C# 端还有委托、取消令牌、结果数组和汇合对象，需要从相同的实际结果出发量化小批逐项投递与较少次投递之间的差异。

## What Changes

- US1 对照每项 RunAsync、每项 SwitchToWorker、ParallelMapAsync 和一次 RunAsync 循环，拆出调用端发起、等待和托管分配。
- US2 逐项核对工作线程资格、覆盖与结果，检查零后台、取消和失效作用域，保留可重放配对报告。

## Non-goals

不调整公共任务 API 或默认调度策略，不让工作线程接触场景可变数据，不将托管字节等同于原生分配。

## Capabilities

### New Capabilities

- `managed-task-dispatch` — 区分托管小批任务的发起、等待和分配成本。

### Modified Capabilities

无。

## Impact

T8c 计划在香港时间 08:00 前完成。涉及ThreadManagedBench、配对报告和手册。
