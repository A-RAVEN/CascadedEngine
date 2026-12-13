## Why

G3 的配对统计无法解释 CPU 等待时 GPU 在做什么。手动检查采集工具的退出码也无法发现空报告、缺少标记和采集权限问题。

## What Changes

用可关闭的 NVTX 阶段、Vulkan 调试标签和 Nsight 命令行追踪同一窗口负载，提取机器可读时间线和硬件计数。

## Non-goals

不修改 C# 接口，不自动提权，不将采集结果当作无探针耗时。

## Capabilities

### New Capabilities

- `trace-vulkan-with-nsight` — 用可关闭的 NVTX 阶段、Vulkan 调试标签和 Nsight 命令行追踪同一窗口负载，提取机器可读时间线和硬件计数。

### Modified Capabilities

无。

## Impact

GPUBackendTester、VulkanRenderBackendNew 和 Tools 的提交分析流程。
