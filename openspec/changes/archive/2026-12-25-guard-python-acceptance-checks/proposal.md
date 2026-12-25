## Why

**RA-01 · P0 · 验收脚本在优化模式下仍能拦截错误**（A13）

Tools 下的验收程序在 Python 删除断言后仍可能打印 PASS。先保护后续验收依据。

## What Changes

- 清点所有能决定结果的 Python 入口及其导入模块，标出藏在断言中的调用。
- 把核心比较和有副作用的调用改成显式检查，无法安全运行的入口在任何工作前拒绝优化模式。

## Non-goals

本项不涉及修改引擎算法、推断历史命令用过优化模式。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `engine-delivery-verification`：优化模式下保持验收失败可见。

## Impact

涉及 Tools、Tools/CodeGen 与调用它们的批处理和汇总程序。原始证据与反例见本 change 的设计审查。
