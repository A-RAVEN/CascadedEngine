## Why

GM-06B · 按物理 Buffer 统一 GPUGraph 同步。现有 Pass 分批、屏障和状态发布按 BufferHandle 进行。多个逻辑对象指向同一原生资源时，单独共享 GraphAccess 仍可能漏掉依赖或覆盖末态。

## What Changes

- 在既有 GPUGraph 规划、屏障收集和提交路径内切换同步身份，按需在同一传输 Pass 的复制命令间执行已规划的屏障。
- 按方案 A 在分批前解析持久资源身份，为每个物理 Buffer 生成统一的访问序列。
- 分配器保证单次 Draw 或 Dispatch 内的访问相容，图执行器在提交前复核实际绑定，拒绝无法在命令内部排序的冲突。命令之间的依赖和屏障由执行器负责。
- 统一处理传输内连续写、图内屏障、跨图队列等待和提交后发布，覆盖同步读回与异常前缀。
- 在后端内部用实际规划器验证多句柄同物理身份，生产分配继续一对一。

## Non-goals

不根据区间分离豁免写冲突，不启用生产池化，不改 Vulkan 或公开渲染接口。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-synchronization` D3D12 按原生 Buffer 建立整资源依赖。

## Impact

前置为 GM-06A 和 GM-07B。D3D12 GPUGraph 执行器、状态与队列规划、直接读回、后端内部检查和提交探针。保留 GM-07A 的拆分屏障配对和 GM-07B 的图内别名交接。
