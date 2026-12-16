## Why

T7a 的 16,384 个匹配实体上，单步校验约 588 微秒、逐项写入约 327 微秒，远高于数值计算。批量访问组件池可以减少重复查找，但必须证明最后一项失效也不会造成前面部分提交。

## What Changes

- US1 提供类型化查询行和完整快照写回，保留现有读查询和按实体 Set，拒绝过期、异世界、乱序、重复、缺项和取消。
- US2 对照逐项校验加 Set，复核稠密、稀疏与空交集的尾部和分配。通过门槛才接入可选的异步移动示例。

## Non-goals

不改变默认串行移动、场景投影、World 单所有者约束和每次成功写入的修订增量。

## Capabilities

### New Capabilities

- `ecs-batch-writeback` — 为完整双组件查询提供验证后一次写回的入口，保留世界修订与失效语义。

### Modified Capabilities

无。

## Impact

T7b 计划在香港时间 05:10 前完成。涉及Packages/Ecs、Samples/Ecs/Movement、EcsBenchmark、网页和路线图。
