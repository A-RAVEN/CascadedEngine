## Why

G2 报告的窗口变慢在 G3 跨进程对照中区间跨零，甚至路径相同的单批离屏也有较大波动。需要缩短对照间隔，检查同步开销与整帧变化能否一致复现。

## What Changes

为 Mesh3D 增加同进程交错实验，结合 G4 时间线审计回退并依据实测决定是否修复。

## Non-goals

不以单次追踪推断帧率，不提前削弱屏障或移除 WaitIdle。

## Capabilities

### New Capabilities

- `investigate-vulkan-submission-regression` — 为 Mesh3D 增加同进程交错实验，结合 G4 时间线审计回退并依据实测决定是否修复。

### Modified Capabilities

无。

## Impact

GPUBackendTester、VulkanRenderBackendNew 和 Tools 的提交分析流程。
