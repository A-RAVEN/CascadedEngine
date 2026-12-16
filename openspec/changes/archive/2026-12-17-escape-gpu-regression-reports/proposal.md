## Why

本轮两个导入器失败报告直接插入了含 Windows 反斜杠的路径，标准 JSON 读取器报无效转义，把真正错误遮住。测试工具还可能记录引号、换行、制表符和被静态缓冲截断的非 ASCII 诊断。

## What Changes

- US1 为所有报告字符串生成合法 JSON 字面量，保留有效 Unicode 与原有报告结构，处理非法或截断 UTF-8。
- US2 复现真实路径故障，正反例覆盖单条、多条、空报告和真实进程失败，检查现有回归脚本。

## Non-goals

不改测试退出码、判定、图形 API 或其他进程协议，不用忽略解析异常来绕过失败。

## Capabilities

### New Capabilities

- `gpu-regression-json` — 让 GPUBackendTester 的 JSON 报告在测试失败时也能可靠解析。

### Modified Capabilities

无。

## Impact

Q1 计划在香港时间 07:41 前完成。涉及GPUBackendTester JSON 报告写入和命令行验收。
