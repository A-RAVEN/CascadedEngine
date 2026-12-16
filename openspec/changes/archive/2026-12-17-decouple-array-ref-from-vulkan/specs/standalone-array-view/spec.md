## ADDED Requirements

### Requirement: 独立的只读数组视图

数组视图头 MUST 可在没有图形后端、外部断言宏或先行标准头的普通 C++ 翻译单元包含和使用。

#### Scenario: 纯 CPU 入口

- **WHEN** 包含头并实例化 front 和 back
- **THEN** 调试与发布均能编译并在非空时返回原数据的只读引用

#### Scenario: 视图的非拥有性

- **WHEN** 底层数组内容更新或实参为指针数组
- **THEN** 视图观察到当前值并保留首尾顺序，传参和布局与旧用法一致
