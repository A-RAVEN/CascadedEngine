## Why

日常静默回归中挂载测试沿用升级前构造的错误版本样例，写死 shLib-v2 vulkan x。现在 Vulkan 走摘要错误，D3D12 走目标错误，测试无法回答挂载器是否拒绝未知版本。

## What Changes

- US1 基于本次已成功挂载的真实库，只改变一个清单字段，验证准确的失败原因。
- US2 在双端正反顺序和日常静默回归里核对挂载、编译失败保护和后续绘制。

## Non-goals

不修改生产解析器、支持的版本、目标后端名称和既有资源格式，不跳过已有失败判据。

## Capabilities

### New Capabilities

- `shader-mount-version-errors` — 让着色器挂载测试对未知版本、错误后端、错误摘要和非法结构独立验收。

### Modified Capabilities

无。

## Impact

S4c 计划在香港时间 07:53 前完成。涉及GPUBackendTester 的挂载实验、手册和路线图。
