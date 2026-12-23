## Why

GM-02A · 双后端持久 Buffer 生命周期基线。GM-01 量出了千个小对象的分配差距，但原夹具只创建和释放对象。需要分辨实际用途、更新、在途保留及碎片，给 GM-06 提供可复现对照。

## What Changes

- 用 GPUBackendTester 在两端固定用途、对象集、更新轨迹和释放阶段，保留原始 GM-01 场景。
- 在现有只读统计和离屏工具中补足用途及阶段归因，记录分配和 CPU 开销，核查 D3D12 普通对齐路径。
- 保留 Vulkan 别名场景的原生绑定与内存对照，并给出按用途排序的结果。

## Non-goals

不改变分配策略、图调度或 Mesh3D 的数据组织，不以系统预算推断资源驻留。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-memory-statistics` 可重复的持久缓冲生命周期对照与证据边界。

## Impact

前置为 GM-01。RenderInterface 的可选统计、两个后端的计量、GPUBackendTester、Tools 和审计页。
