## Why

G 测到 Vulkan Game 窗口帧有 4–6 次批次围栏等待。普通图形批次都在同一队列上，现状仍让主机参与逐批排序。

## What Changes

- 对完全使用图形队列的图，保留各批次命令缓冲和资源屏障，用一次提交和完成等待替代逐批提交与等待。
- 保留图形与独立计算混合的原序列。验证别名、上传、交换链、计时与主机等待。

## Non-goals

不移除图尾完成保证，不改动视口帧尾等待或 C# 接口，不重排跨队列依赖。

## Capabilities

### New Capabilities

- batch-vulkan-graphics-submissions — Vulkan 单队列批次合并。

### Modified Capabilities

无。

## Impact

VulkanRenderBackendNew 图执行器、帧资源生命周期注释、提交阶段回归。
