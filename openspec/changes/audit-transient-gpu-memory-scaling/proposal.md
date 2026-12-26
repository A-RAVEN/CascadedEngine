## Why

**GM-10F · P2 · 双后端临时资源压力、碎片与同步成本审计**

单项节省可能伴随新增等待、碎片或频繁重建。需要在相同图工作量下独立证明新策略是否生效、在哪些负载上值得保留。

## What Changes

- 重放大纹理、碎 Buffer、常量、混合上传和多队列多图负载，保留原始失败与优化前后等量对照。
- 按物理放置核算碎片、回收、等待、耗时和异常恢复，交付离线核验及自包含中文网页。

## Non-goals

不发布新策略，不用项目样例限定生产能力，不将合成数据外推到真实游戏或其他设备。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-memory-statistics` 建立双后端等量重放、碎片及同步归因和可复算交付。

## Impact

直接前置为 GM-10E（含 GM-10A 至 D、GM-04）、GS-04。涉及GPUBackendTester、Tools、两端已有统计与同步探针、引擎设计网页。使用既有 RenderInterface 契约，后端各自管理物理资源、状态和完成证据。
