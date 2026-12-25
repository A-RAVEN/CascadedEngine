## Why

**RA-12 · P1 · 让读回故障注入经过真实能力判定**（A16）

后缓冲读回模拟拒绝可以绕过真实能力判断，变量值为 0 也可能触发。区分生产能力与调试输入。

## What Changes

- 将调试故障限制在能力输入端，生产判断处理真实和模拟输入。
- 分别证明调试开关、正常读回、拒绝原因和非调试构建行为。

## Non-goals

本项不涉及虚构 D3D12 能力位、改变呈现时序或把模拟当作实际硬件不支持的证据。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `resource-readback`：后缓冲拒绝经过同一生产判定。

## Impact

涉及 VulkanRenderBackendNew、D3D12RenderBackend、读回探针与宿主说明。原始证据与反例见本 change 的设计审查。
