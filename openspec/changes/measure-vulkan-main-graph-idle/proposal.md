## Why

审计的 Mesh3D 窗口样本中，Vulkan 已等完主图围栏，宿主仍在第一次设备等待中花费中位数 169 µs。需要单独验证省去该调用对整帧的影响及等待迁移。

## What Changes

- US1 依赖 H0 的完成结果，仅给自动游戏窗口主图增加默认关闭的对照开关，保留同一二进制的原始路径。
- US2 交错测量整帧、围栏、下一次取图、呈现、槽位与设备等待，分别报告正确性和性能。

## Non-goals

不动原生批次围栏、呈现后等待、D3D12、离屏、旧显式管线、预览或上传路径。此阶段不引入在途重叠。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `project-render-pipelines` — 规定主图外层等待的试验边界、回退和判定依据。

## Impact

H1 在 H0 之后执行。涉及 Scripting.Managed、内部原生适配器、GPUBackendTester 与 G 系列测量工具。无论是否有收益，H2 均可使用原同步对照。
