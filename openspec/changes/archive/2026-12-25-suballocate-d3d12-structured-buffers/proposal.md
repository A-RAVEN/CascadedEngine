## Why

GM-06C · D3D12 持久小 StructuredBuffer 子分配。即使共享一个 Heap，独立原生 Buffer 仍有放置对齐成本。需要在普通对齐下实际减少小对象的分配量，验证共页后的正确性及并行代价。

## What Changes

- 共页与独占回退统一复用 GM-06B 的屏障、访问历史及队列提交机制，分配器依据既有完成证明回收切片。
- 使用 D3D12MA VirtualBlock 管理持久页内区间，先覆盖只读结构化参数与传输更新。
- 分配器按全部合法用途保证单次 Draw 或 Dispatch 的访问兼容性，Shader 可写输出独占原生 Buffer。执行器按 GM-06B 防御性复核并同步命令之间的访问。
- 按执行槽引用和实际完成证明延迟回收，处理失败隔离、关停、空页预算与独立分配回退。
- 分别核算逻辑对象和物理分配，验证同页同步、内容、回收、分配收益及额外等待。

## Non-goals

不引入区间并行策略、在线搬迁或 Tight Alignment 依赖，不改业务批处理、Vulkan 持久资源或原有上传暂存池。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `d3d12-buffer-storage` 允许符合条件的持久 Buffer 共享页并安全回收。限定 GM-06A 的零基址与独立历史要求适用于独占和独占回退。
- `gpu-memory-statistics` 逻辑切片与持久物理页分账。

## Impact

前置为 GM-06B、GM-02A。D3D12 MemoryManager、物理存储、执行器、内存统计、GPUBackendTester 和检查工具。使用已引入的 D3D12MA。
