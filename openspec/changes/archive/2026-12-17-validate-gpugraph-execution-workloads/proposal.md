## Why

并行准备绘制数据的收益取决于实际构图和合并成本。需要确认线程边界、记录顺序以及输出保持一致，同时测量调度开销是否抵消准备阶段的节省。

## What Changes

- US1 在隔离样例中比较串行与并行准备，按稳定顺序交给原有构图接口。
- US2 核对图记录与双后端输出，分开报告 CPU 成本和 GPU 完成等待。

## Non-goals

不并发写共享 Graph，不改 GPU 同步、后端提交和渲染线程模型，不迁移正式渲染管线。

## Capabilities

### New Capabilities

- `gpugraph-preparation-workloads` — GPUGraph 的 CPU 准备、确定性归并和双后端验证。

### Modified Capabilities

无。

## Impact

T6c，依赖 T3b、T4b，按计划最后执行。预计 35 分钟，包含复核、验证与归档。

GPUGraph、现有 C# 图构建接口、GPUBackendTester 及调度基准。沿用现有资源同步与完成点。
