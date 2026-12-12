## Why

计算分派的维度赋值、内核与参数保存、非连续上传的阶段索引存在疑点。需要先把 C++ 行为变成可信的对照。

## What Changes

- 为 ComputeDispatch 和 ComputeBatch 建立原生记录断言，修复确认的字段丢失。
- 统一两类 ScheduleData 的分段规则，验证交错上传和两后端执行。

## Non-goals

重写调度器、引入异步计算优化或修改 C# 表面。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution` — 定义分派记录和传输阶段的次序与索引。

## Impact

独立于 CodeGen，可并行。涉及 RenderInterface、GPUBackendTester、Vulkan 与 D3D12 执行路径。
