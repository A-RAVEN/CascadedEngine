## Why

上次审计发现 256 个均匀重计算的 ParallelMapAsync 在四后台线程下两轮慢于逐项提交。一次分块数量等于容量，若慢线程决定整批完成时间，多放几个小块可能减少等待，却会额外分配任务和取消源。

## What Changes

- US1 在独立测试宿主改变分块预算，让真实 ParallelMapAsync 按 1、2、4、8 倍后台数切分，核对实际块数、工作线程、结果与退出。
- US2 对比均匀轻、均匀重、局部集中的重计算和交错负载，分别量化时间与内存并给出可复算的建议。

## Non-goals

不向运行时暴露虚拟容量，不修改生产任务池、C# 公共接口和默认分块策略。

## Capabilities

### New Capabilities

- `managed-map-granularity` — 测定场景任务按后台容量分块时，任务数、输入分布与延迟之间的关系。

### Modified Capabilities

无。

## Impact

T8d 计划在香港时间 05:40 前完成。涉及ThreadManagedBench 和测试用 WorkerTestHost。
