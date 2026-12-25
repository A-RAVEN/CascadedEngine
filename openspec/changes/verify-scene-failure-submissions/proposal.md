## Why

**RA-07 · P0 · 统一场景错误语义并核验真实提交**（A06、A07）

场景探针改变异常传播，成功帧计数也不足以证明失败场景未提交。恢复场景失败路径的验收依据。

## What Changes

- 让普通运行和探针共用错误路径，在实际提交处区分场景与清屏。
- 改用诊断、真实提交和恢复帧验证缺网格与错误着色器。

## Non-goals

本项不涉及强制普通 Tick 抛异常、禁止宿主正常清屏或更改场景格式。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-scene`：按普通错误语义证明失败场景没有提交。

## Impact

涉及 Scripting/Managed、场景绘制管线与 GPUBackendTester。原始证据与反例见本 change 的设计审查。
