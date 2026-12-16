## Why

T10 发现四张纹理都驻留时，仍然投递六项工作会增加交付开销。需要验证在不把文件读取移回主线程的条件下，把缓存引用、网格和材质读取合并到更少的后台任务是否值得，并补齐只缺一张的边界。

## What Changes

- US1 通过共享只读驻留集计算恰好覆盖各分支的分组，至少一个后台任务，最多与线程预算和缺失纹理数相符。
- US2 在 0、2、3、4 个命中时对比原生 TaskGraph、execution 与托管切换，保持内容、失败处理与消费者寿命。

## Non-goals

不更改正式资产系统，不模拟缓存淘汰，不将主线程同步读取作为生产建议，不以合成数据推断磁盘冷启动。

## Capabilities

### New Capabilities

- `cache-aware-resource-loading` — 按未命中的纹理数量决定后台任务数，并与逐项调度及串行读取对照。

### Modified Capabilities

无。

## Impact

T10b 计划在香港时间 06:50 前完成。涉及AsyncMesh 和 ThreadManagedBench 的测试程序及测量网页。
