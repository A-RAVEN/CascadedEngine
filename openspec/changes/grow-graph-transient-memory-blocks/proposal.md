## Why

**GM-10B · P0 · 双后端图内虚拟块动态扩展**

Vulkan 同一兼容组的第五张并存 2K RGBA32F 在 256 MiB 虚拟块中找不到位置。D3D12 能放下九张 2K，却不能用默认 512 MiB 块容纳单张同总量的 6K。

## What Changes

- 按实际需求和对齐扩块，超大单体获得足够连续空间，按各块使用峰值提交。
- 按最终放置生成依赖、绑定和统计。隔离不兼容项，验证多块回收、失败撤销和同实例恢复。

## Non-goals

不把单资源切成多个不连续原生对象，不扩大固定上限代替按需增长，不跨图共享在途区间。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution` 按兼容条件动态增加虚拟块，保障超大单体与原子失败。
- `vulkan-resource-aliasing` 将组与块分离，保留合法扩展、专用分配和最终绑定历史。

## Impact

直接前置为 GM-10A、GM-02D、GM-07B。涉及D3D12 的 AliasedMemoryAllocator、VulkanResourceAliasing、两端图内资源管理与既有别名同步路径。使用既有 RenderInterface 契约，后端各自管理物理资源、状态和完成证据。
