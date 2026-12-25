## Why

**RA-03 · P0 · Vulkan 录制失败传播与状态发布**（B01）

Vulkan 同步录制可能丢掉一个渲染阶段，再以其他工作的成功发布整图状态。防止漏画后报告成功。

## What Changes

- 让必须录制的帧缓冲创建失败通过图执行器传给调用方。
- 用真实提交边界控制完成证明、状态发布、失败清理和后续重试。

## Non-goals

本项不涉及重写调度器、取消合法空图、把延迟路径直接判为已损坏。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution`：同步录制失败保留真实提交边界。

## Impact

涉及 VulkanRenderBackendNew 的帧缓冲所有者、VulkanGraphExecutor 与图提交回归。原始证据与反例见本 change 的设计审查。
