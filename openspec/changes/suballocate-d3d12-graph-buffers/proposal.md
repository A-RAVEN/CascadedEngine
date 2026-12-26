## Why

**GM-10D · P1 · D3D12 通用图内临时 Buffer 子分配**

同图千个 80 B 目标合计占 62.5 MiB，一个等量目标只占 128 KiB。独立原生资源的对齐成本无法靠错峰复用消除。

## What Changes

- 从整图实际访问推导可共页的传输目标和只读输入，保留独立句柄与逻辑边界。
- 在 Heap 别名规划之前建立物理页，聚合整页状态并验证单命令写冲突、跨队列代价和回退。

## Non-goals

不依赖 Tight Alignment，不改持久池，不合并业务对象，不给同一原生 Buffer 的不同范围虚构独立状态。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `d3d12-buffer-storage` 按访问、范围与对齐为临时 Buffer 提供通用子分配。
- `gpu-graph-synchronization` 把图内共页的物理访问纳入现有同步与别名交接。

## Impact

直接前置为 GM-10C、GM-06B、RA-02。涉及D3D12GraphLocalResourceManager、物理 Buffer 访问计划、视图生成、命令录制、别名规划及 GS 回归。使用既有 RenderInterface 契约，后端各自管理物理资源、状态和完成证据。
