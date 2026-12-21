## Why

MAT-07D。D3D12 目前为每条小缓冲上传独占一页，32 页用完后逐条创建临时资源。千次 80 字节上传仅有 80 KB 数据，却会触发约 968 次额外资源创建请求。

## What Changes

- 在 D3D12 帧槽内按范围分配缓冲上传源，同页支持多条复制，单独处理大请求与容量溢出。
- 记录复制的真实源偏移，保留目标偏移与跨队列完成条件。
- 以逐字节读回、资源请求计数及录制和重置耗时核验收益。

## Non-goals

不改变 GPUGraph、材质或 C# 接口，不修改纹理上传布局和 Vulkan 分配策略，不把整帧提速设为保证。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `reuse-d3d12-frame-resources` 限制上传页常驻容量并按互不重叠的区间复用。

## Impact

仅修改 D3D12RenderBackend 的暂存分配、传输命令与相关测试。沿用 B 的录制失败报告，按计划在 C 后独立测量。
