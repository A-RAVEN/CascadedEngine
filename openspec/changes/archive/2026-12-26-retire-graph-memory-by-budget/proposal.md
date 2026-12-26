## Why

**GM-10E · P2 · 按完成证明回收图内存储并约束缓存预算**

逐图等完成仍可让 D3D12 四个轮转槽保留合计 250 MiB 图内分配。Vulkan 本次已归还图内目标，上传页仍保留，需要分开处理两类所有者。

## What Changes

- 将大块回收与槽位整体重置解耦，保留多队列未知状态隔离。
- 按后端实例、内存域与真实预算裁剪可释放的闲置缓存，验证小图恢复及反复增长成本。

## Non-goals

不复用在途图的存储，不按逻辑帧数猜测完成，不搬迁存活资源，不承诺底层立即降低驻留。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-synchronization` 在安全维护点按实际完成证据提前释放图内物理所有权。
- `memory-cache-cleanup` 窗口按实际退役 view 失效依赖，保留无关且仍有效的缓存。
- `gpu-memory-statistics` 独立记录压力裁剪、再申请和仍在使用的存储。

## Impact

直接前置为 GM-10D、GM-04。涉及两端后端提交与退休入口、FrameContext、图资源管理、上传缓存和 GPU 内存统计。使用既有 RenderInterface 契约，后端各自管理物理资源、状态和完成证据。
