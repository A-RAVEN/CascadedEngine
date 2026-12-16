## Why

已有 T0 延迟钩子记录入队和开始时刻，吞吐用例能对比不同任务数量。还需要固定相同的逻辑工作、任务数和队列，在相同后台预算下区分反复提交、空闲唤醒、节点复用和实际分配，避免凭均值修改调度策略。

## What Changes

- US1 使用独立测试目标核对同一批任务逐项提交和整批提交，并沿用现有空闲队列时间戳控制，对照首次与稳定状态。
- US2 记录一和四后台线程的分配、队列延迟与总耗时，按同版本噪声给出下一步建议和可重放证据。

## Non-goals

不改变调度策略、任务生命周期或原有执行接口，不把操作系统唤醒和队列等待等同。

## Capabilities

### New Capabilities

- `task-dispatch-measurement` — 在原生 ThreadManager 上分离小批创建、提交、就绪唤醒、汇合和分配成本。

### Modified Capabilities

无。

## Impact

T8 计划在香港时间 05:45 前完成。涉及TaskSchedulerTests、测试构建、调度基准与网页。
