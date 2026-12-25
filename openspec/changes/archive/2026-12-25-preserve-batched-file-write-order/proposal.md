## Why

**RA-05 · P0 · 核清并保持批写的可观察顺序**（B03）

同一写批内发生桥接覆盖时，区间拼接可能让旧字节盖回新字节。优先消除静默写错数据的可能。

## What Changes

- 核对 Seek、分批提交、失败重试的公开语义，明确同一批内合法覆盖的效果。
- 按接受顺序保留最终字节，逐字节对照文件内容与返回计数。

## Non-goals

本项不涉及引入异步 I/O、跨批事务或规定不同调用线程的先后次序。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `synchronous-io-submission`：同批重叠写遵守顺序覆盖。

## Impact

涉及 IOManager_FS 的写队列、合并算法与同步提交回归。原始证据与反例见本 change 的设计审查。
