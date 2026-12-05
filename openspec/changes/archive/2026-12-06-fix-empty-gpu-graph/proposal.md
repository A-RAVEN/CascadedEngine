# 修复双后端执行空渲染图时挂起

## Why

编辑器验收中曾向 Vulkan 提交空图，依赖批处理在零项时发生无符号下溢，进程挂起。D3D12 源码也有同一循环边界，当前 ImGui 用例在调用前拦截空帧，无法验证原生入口对空图的处理。

## What Changes

- 为普通原生 `CRenderBackend::ExecuteGraph` 定义空图语义。传入有效图对象，且 stage 和 finalize 同时为空时，调用正常返回。
- 修正两个后端的执行路径，保证仅含传输或 finalize 工作的图仍能执行，并验证紧接空图提交的正常图有正确的 GPU 输出。
- 在 GPUBackendTester 中增加经公共入口执行的回归用例，从进程外限定验收时长。

## Capabilities

### New Capabilities

- `gpu-graph-execution` 规定普通原生图提交遇到空图时的行为，以及空图与可执行工作的边界。

### Modified Capabilities

无。

## Non-goals

计时提交沿用现有计时约定，C# 提交前校验沿用 `csharp-rendering`。空指针、通用图调度改造和全量回归运行器另行处理。

## Impact

涉及 VulkanRenderBackendNew、D3D12RenderBackend 和 GPUBackendTester。沿用现有 GPUGraph 表达、普通提交签名和像素读回设施。
