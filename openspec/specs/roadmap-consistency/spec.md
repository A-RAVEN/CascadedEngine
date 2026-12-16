# roadmap-consistency Specification

## Purpose

实现路线图第五节约定的本地一致性检查。提供无外部依赖的只读检查工具，跳过模板片段，检查真实归档、任务数与本轮已归档项。增加独立错误样例与修复建议，修订过期说明、日期和网页使用方法。

## Requirements
### Requirement: 路线图本地检查

工具 MUST 在缺失反引号路径、阶段二缺归档或阶段三统计不符时非零退出，诊断可定位。

#### Scenario: 路径与模板

- **WHEN** 出现 docs 下 Markdown 或 openspec/changes 下的具体路径及带尖括号模板
- **THEN** 核对真实路径，模板不触发误报，坏路径报告所在行

#### Scenario: 阶段二与三

- **WHEN** 表格缺失、无对应归档、勾选数或总数不符
- **THEN** 返回失败并指出可核对的记录，不把缺表当作零行通过

### Requirement: 近期已完成记录

检查 MUST 区分工作顺序表中的计划与已归档内容。

#### Scenario: 尚未完成的计划

- **WHEN** 仅声明将来要做的 change
- **THEN** 不要求已经创建目录

#### Scenario: 已归档声明

- **WHEN** 工作顺序表内明确标为已归档
- **THEN** 定位对应日期的归档并检查任务全部完成
