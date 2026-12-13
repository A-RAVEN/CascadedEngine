## Why

三个离屏样例在两种后端的 ExecuteGraph 调用中位数都高于末尾 WaitIdle。该调用可能同时包含资源准备、命令录制和内部等待，现有逐 Pass GPU 时间无法解释 CPU 调用成本。

## What Changes

- 增加可关闭的 CPU 阶段测量，区分线程工作、等待和端到端墙钟时间。
- 复测离屏和窗口，定位可重复的热点，给出后续调度决策。

## Non-goals

改变执行顺序、默认开启 GPU 查询、一次性优化全部后端阶段。

## Capabilities

### New Capabilities

- `gpu-graph-submission-profiling` — 双后端提交阶段归因与可复跑报告。

### Modified Capabilities

无。

## Impact

G · P1，排在 F 后，测量设施可独立开发。涉及 VulkanRenderBackendNew、D3D12RenderBackend、GPUBackendTester 和托管视口。
