## Why

GM-07B · P0。D3D12 图内临时资源按逻辑批次归还虚拟范围，同堆重叠放置的不同原生对象可能被两条队列同时访问。执行器按句柄产生的屏障和等待无法覆盖全部物理冲突。

## What Changes

- 将别名依赖合入现有 GPUGraph 批次、屏障收集和队列 Fence 规划，在首次物理操作前完成交接。分配器仅提供放置事实。
- 在 D3D12GraphLocalResourceManager 和 AliasedMemoryAllocator 中保留真实重叠区间及前驱。对无法证明安全的放置先选择不重叠的存储。
- 由 GPUGraph 执行器把交接落实到实际命令和队列，处理 Buffer、常量初始化和纹理首次使用。保留有证据的安全复用。
- 扩展现有离屏和测试探针，分别验证真实重叠与保守回退，核对内容、提交、等待和分配成本。

## Non-goals

不合并不同资源的状态，不实现 GM-06 的持久页或区间并行策略，不改 Vulkan、公开渲染接口或业务 Shader。禁用全部别名仅可作为诊断对照或临时保护。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-synchronization` 约束 D3D12 图内重叠放置的依赖、交接、回退与失败隔离。

## Impact

前置为 GM-07A。复用 GM-01 统计、现有执行槽局部围栏、GPUBackendTester 及测试构建。在 GM-06B 改造相同执行路径前完成。
