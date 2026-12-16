## Why

T8 已定位预建 512 个任务逐个 Execute 时，生产者每批产生约 13 万次分配。提交函数在锁内重复为全部未提交节点建表，使普通的单项选择承担了任意子集筛选的成本。

## What Changes

- US1 增加单节点、空选和同序完整批次的直接路径，保留已有任意子集选择、依赖与关停语义。
- US2 用相同构建选项交替执行改动前后版本，比较生产者分配、提交、汇合和总耗时，并回归排队与取消。

## Non-goals

不改变公开接口、线程预算、等待语义和工作队列，不引入长期索引或任务生命周期外的裸指针保留。

## Capabilities

### New Capabilities

- `explicit-task-submission` — 消除显式单任务及同序整批提交时的重复散列表构造。

### Modified Capabilities

无。

## Impact

T8b 计划在香港时间 07:25 前完成。涉及ThreadManager、TaskSchedulerTests、配对报告和网页。
