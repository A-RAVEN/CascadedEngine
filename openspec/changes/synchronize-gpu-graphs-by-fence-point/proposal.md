## Why

不同 GPUGraph 可能先后写入和采样同一资源。现有末态记录描述布局和用途，无法回答哪个队列仍在读写，逐图阻塞也掩盖了提前回收的问题。

## What Changes

- US1 在 RenderInterface 内部用 GPUFencePoint 表示实际队列的完成值，Vulkan 使用 Timeline Semaphore，D3D12 使用 ID3D12Fence。
- US2 在后端跨图跟踪外部资源的最近写者、各队列读者与状态，按访问推导屏障、GPU 等待和队列族所有权转移。
- US3 让提交记录持有资源直至最后使用完成。先验证同步路径，再以受控的原生异步测试证明两张图可安全衔接。

## Non-goals

不要求项目 C# 手传 FencePoint，不改 GPUGraph 录制模型，不引入视口双帧策略，不改变默认呈现行为。

## Capabilities

### New Capabilities

- `gpu-graph-synchronization` — 完成点、跨图访问跟踪、提交失败处理与延迟回收。

### Modified Capabilities

- `batch-vulkan-graphics-submissions` — 保留普通合并提交的等待承诺，为明确选择延迟回收的路径规定返回条件。

## Impact

H2 依赖 H0 的内部结果，排在 H1 后以隔离性能变量。涉及 RenderInterface、两后端的图执行器、外部状态与资源管理、GPUBackendTester。H3 复用这套能力。
