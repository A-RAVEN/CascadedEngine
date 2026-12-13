## Why

预留容量仍会把完整批次复制进 Pass，再把 Pass 复制进图。本次实测每个原生 DrawCall 的对象本体有 376 字节，需区分工程保留的源对象与解码器独占的临时对象。

## What Changes

- 允许内部独占记录在校验完成后转移所有权，保留公开追加的快照语义。
- 按层统计复制、移动和析构成本，补齐失败回滚及资源释放测试。

## Non-goals

修改公开链式签名、搬走调用者仍持有的数据、重写图存储。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution` — 独占记录转移与可复用源记录的隔离。

## Impact

E2 · P0，基于 E1 的基线。涉及 GPUGraph、字段解码器和命令回放生成器。
