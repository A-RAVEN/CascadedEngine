## Why

延迟启动和多个独立结果的汇合可能已经能由现有 Task 与显式切换表达。增加另一套公开抽象前需要确认缺口。

## What Changes

- US1 对照现有 API、异步工厂和测试内的最小组合原型，验证启动、汇合及失败语义。
- US2 记录可读性、分配、延迟和操作寿命成本，给出沿用、另立项或证据不足的结论。

## Non-goals

不在本次发布组合库，不把采用新类型作为完成条件，不阻塞 T6。

## Capabilities

### New Capabilities

- `managed-execution-composition-evaluation` — 托管延迟启动与异步组合的选型证据。

### Modified Capabilities

无。

## Impact

T5，依赖 T4b，记录结论后可直接进入 T6。预计 30 分钟，包含复核、验证与归档。

托管任务测试与性能报告，可复用 ThreadManagedBench 和 T0 配对工具。
