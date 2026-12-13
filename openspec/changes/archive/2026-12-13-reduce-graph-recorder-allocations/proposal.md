## Why

一万次带顶点绑定的绘制中，生成回放传输约 1.05 MB，却累计申请约 11.67 MB 托管内存。每条命令独立持有字节数组和引用列表，批次复制进一步增加了分配。

## What Changes

- 减少生成记录器的缓冲扩容、重复编码和引用表复制。
- 覆盖共享和不同资源、追加后修改、过期资源和异常恢复。

## Non-goals

要求工程管理内存池、替换旧字段入口、逐方法补写 C# 包装。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `generated-graph-builders` — 低分配录制与嵌套快照的资源隔离。

## Impact

F · P1，按计划在 E2 后验证。涉及 GraphRecord 模板、graph_records 生成器、托管探针及独立工程。
