## Why

H6 允许 CPU 在 GPU 完成前返回，CPU 提交耗时无法直接说明某个 Pass 在 GPU 上运行了多久。需要把显式计时结果与发起它的那次图执行可靠关联。

## What Changes

- US1 在现有 ExecuteGraphTimed 路径连接调用事件、执行身份、实际队列及原始 Pass 身份。
- US2 分开呈现 CPU 时间、GPU 队列时间和等待区间，只有校准证据充分时才对齐时间轴。
- US3 扩展内置报告与 CLI，在 Vulkan、D3D12 和能力缺失条件下验证，复查普通 ExecuteGraph 行为。

## Non-goals

不改变公开图提交签名，不给普通执行插入查询或额外等待，不扩展传输和最终处理的计时范围。

## Capabilities

### New Capabilities

- `profiler-gpu-correlation` — 显式 GPU 计时与 CPU 插桩的执行级关联。

### Modified Capabilities

无。

## Impact

依赖 P1、P4 及已生效的 gpu-graph-timing、gpu-graph-synchronization。涉及双渲染后端、内置报告与 GPUBackendTester。Tracy 无 GPU 映射时继续保留 CPU 事件。
