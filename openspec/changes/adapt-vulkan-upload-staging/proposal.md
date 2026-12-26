## Why

**GM-04 · P1 · Vulkan 上传页按需增长、对齐与超页上传**

原路线要求调查每槽 64 MiB 页的留存、增长、收缩、对齐和失败成本。当前小上传也占一整页，两个执行槽保留 128 MiB，超页请求直接失败。

## What Changes

- 保留原路线的实测和复用成本比较，实施按需增长、按用途对齐、空闲收缩与大请求独立暂存。
- 迁移旧固定容量和超页拒绝用例，增加混合上传真实失败与恢复对照。

## Non-goals

不改变图内目标放置，不增加纹理格式或子资源上传语义，不统一假设主机可见内存位于独立显存。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `vulkan-frame-manager` 以需求驱动页增长、独立超页暂存和安全裁剪替代固定页及无条件保留。
- `resource-leak-prevention` 合法超页上传可执行，保留申请、映射和溢出失败的原子性。

## Impact

直接前置为 GM-02A。涉及VulkanLinearMemoryManager、VulkanGraphExecutor、帧槽资源管理、GPUBackendTester 和 GM-01 核验工具。使用既有 RenderInterface 契约，后端各自管理物理资源、状态和完成证据。本项从 RoadMap 条目补建，可独立于 D3D12 路线实施。
