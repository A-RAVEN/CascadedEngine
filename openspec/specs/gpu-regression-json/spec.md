# gpu-regression-json Specification

## Purpose

让 GPUBackendTester 的 JSON 报告在测试失败时也能可靠解析。为所有报告字符串生成合法 JSON 字面量，保留有效 Unicode 与原有报告结构，处理非法或截断 UTF-8。复现真实路径故障，正反例覆盖单条、多条、空报告和真实进程失败，检查现有回归脚本。

## Requirements
### Requirement: 测试结果的 JSON 文本

报告写入器 MUST 对所有字符串字段做合法编码，使 Windows 路径、引号、非 ASCII、控制字符和截断的 UTF-8 均能生成可解析报告。

#### Scenario: 失败路径

- **WHEN** 错误包含文件路径和控制字符
- **THEN** 标准 JSON 解析后保留有效字符，损坏的编码使用替换字符

#### Scenario: 无错误及多条记录

- **WHEN** 没有结果、只有成功记录或同时存在成功失败记录
- **THEN** 生成完整数组，结构、字段类型与可选错误字段保持不变

### Requirement: 真实失败进程

验收 MUST 用隔离工程制造真实失败并检查宿主返回码和输出。

#### Scenario: 导入器拒绝不匹配库

- **WHEN** 测试工程不匹配固定字节基准
- **THEN** 进程仍失败，读取器能得到具体诊断和原始路径
