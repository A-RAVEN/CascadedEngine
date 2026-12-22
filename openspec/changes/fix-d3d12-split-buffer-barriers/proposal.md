## Why

GM-07A · P0。D3D12 的 Buffer 在隔批使用时，起始屏障已按值存入旧批次，结束标志却写回旧变量，实际获取屏障缺少 SPLIT。需要先在无别名的场景中独立修正，避免混淆后续别名交接的判断。

## What Changes

- 沿用 GPUGraph 的屏障收集、批次与队列提交路径，验收时追踪拆分两端从规划到实际录制的完整路径。
- 修复 GPUGraph 执行器对 Buffer 拆分屏障的配对，保留原有访问范围及必要队列依赖。
- 在后端核对最终录制字段，用无别名的隔批、相邻批和非法配对样本验证，记录数据结果。

## Non-goals

不改变资源放置、持久小 Buffer 池、纹理路径或公开接口。不通过额外全局等待或逐批提交掩盖错误。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-synchronization` 规定 D3D12 Buffer 拆分屏障的有效起止和不适用时的处理。

## Impact

前置使用当前 D3D12 执行器、GPUBackendTester 与已有测试构建。可独立实施，不依赖 GM-02 或 GM-06。GM-07B 沿用本项验证过的屏障行为。
