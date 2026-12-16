## Why

T9 中 32,769 个实例只有约一百多项需要绘制，每帧仍要为所有实例构造并复制 80 字节记录，然后再次遍历剔除空槽。需要单独验证减少中间结果的作用。

## What Changes

- US1 让每块交回有序可见记录，在所有分块成功后合并一次，原生和托管两端都保留原始实例编号。
- US2 复用 T9 输入、调度方式、独立参考和 GPU 输出，逐路径对照发布字节、准备成本和端到端时延。

## Non-goals

只改隔离实验，不给编辑器引入默认剔除路径、固定线程或新的公共图形 API。

## Capabilities

### New Capabilities

- `compact-visibility-results` — 对照可见项紧凑输出与逐实例预留记录。

### Modified Capabilities

无。

## Impact

T9b 计划在香港时间 06:10 前完成。涉及GPUBackendTester、ThreadManagedBench、T9 对照证据和网页。
