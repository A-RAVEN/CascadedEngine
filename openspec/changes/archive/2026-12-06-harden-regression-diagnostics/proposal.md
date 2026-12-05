# 让托管回调失败与无人值守回归异常及时可见

## Why

编辑器曾在 C# 的 OnFrame 回调中途失败，原生侧仍沿用上一帧读数。另一次回归漏传帧数，交互循环运行 24 分钟并写出 5.3 GB 日志。这两种故障都会让验收人员无法及时判断本轮是否成功。

## What Changes

- CodeGen 生成的反向 void 回调代理在本次调用内向原生宿主报告托管异常。
- 为常规双后端回归提供固定的无人值守入口，显式指定有限帧数，区分成功、用例失败、超时及日志超限。
- 给回调异常、进程超时、日志超限分别配置可以独立触发的验收用例。

## Capabilities

### New Capabilities

- `unattended-gpu-regression` 定义双后端回归的调用方式、进程边界、输出预算和失败结果。

### Modified Capabilities

- `csharp-reverse-interface` 补充 void 回调抛错时的交付时机、错误码和消息。

## Non-goals

已完成的空图修复独立归档。CEF 正常关闭后的文件锁仍需单独复现，场景编辑按后续产品里程碑推进。

## Impact

涉及 Tools/CodeGen、反向绑定的运行时用例、GPUBackendTester 的日志与报告，以及仓库回归工具和测试文档。现有交互式单跑方式仍可使用。
