## Why

G 的 D3D12 窗口帧中，局部围栏重建中位数 0.279–0.404 ms。分配器重置 0.406–0.811 ms，未观察到帧槽系统等待。

## What Changes

- 按已有 FrameContext 生命周期复用两条队列的局部围栏和常用小上传缓冲。跳过未使用的命令分配器重置。
- 通过 G 探针核对复用、队列依赖、像素和开销。

## Non-goals

不改呈现时序、跨帧并行度或脚本 API。

## Capabilities

### New Capabilities

- reuse-d3d12-frame-resources — 帧槽隔离及队列进度。

### Modified Capabilities

无。

## Impact

D3D12RenderBackend 的帧管理、GPUGraph 执行器和 Tools 提交诊断。
