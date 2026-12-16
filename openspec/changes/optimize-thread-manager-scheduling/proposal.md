## Why

原生 ParallelFor 按索引创建和提交任务，部分提交路径还会扫描待提交集合。调度成本可能超过短工作本身，尤其在小批次和不均匀负载下。需要在 T1 的正确性保证下，按 T0 的工作负载验证收益。

## What Changes

- US1 为独立迭代提供分块与串行执行策略，保留任务图的依赖、事件、执行权限和完成语义。
- US2 按实测结果改进任务创建、批量发布、队列查找、争用和唤醒。仅在有剩余负载失衡证据时评估工作窃取。
- US3 以 T1 完成后的版本为直接对照，复跑 T0，核对收益、回退与兼容性，补齐独立网页设计文档。

## Non-goals

不要求换成无锁队列，不改变 C# 公开接口，不迁移 ECS、物理或渲染后端，不添加 stdexec 依赖。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `native-task-scheduling` — 补充并行迭代的覆盖、粒度、完成和批量发布规则，与 T1 增量顺序合并。

## Impact

多线程第一批 T2，依赖 T0 和 T1。涉及 ThreadManager 内部实现、TaskSchedulerTests 和调度报告。复用 T0 的比较工具，保留既有 TaskGraph、具名队列和 Worker 作用域。
