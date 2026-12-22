## Why

GM-02B · 消除 Vulkan 图内重复资源登记。一个顶点句柄在七次绘制中登记七次，四张外部输出还产生临时纹理候选。重复候选进入虚拟规划和物理绑定，改变资源数量与成本。

## What Changes

- 先识别资源归属，按图内句柄归并用途和排程后的生存期。
- 保持各 Pass 的读写与外部资源同步，核对别名绑定、输出及前后分配差异。

## Non-goals

不改变持久 VkBuffer、上传页、公开 GPUGraph 或 D3D12 的分配策略。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `vulkan-resource-aliasing` 图内资源唯一登记及外部资源排除。

## Impact

前置为 GM-02A。VulkanGraphExecutor、VulkanGraphLocalResourceManager、别名统计及现有离屏验证工具。
