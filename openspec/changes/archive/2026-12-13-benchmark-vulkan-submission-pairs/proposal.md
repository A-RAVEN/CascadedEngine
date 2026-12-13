## Why

G2 的 Mesh3D 窗口数据来自不同进程和时间段，短样本受机器漂移影响。

## What Changes

建立同一二进制逐批和合并路径的交错对照，记录硬件环境、逐帧数据和配对置信区间。

## Non-goals

不改变生产默认提交策略，不移除任何交换链等待。

## Capabilities

### New Capabilities

- `benchmark-vulkan-submission-pairs` — 建立同一二进制逐批和合并路径的交错对照，记录硬件环境、逐帧数据和配对置信区间。

### Modified Capabilities

无。

## Impact

GPUBackendTester、VulkanRenderBackendNew 和 Tools 的提交分析流程。
