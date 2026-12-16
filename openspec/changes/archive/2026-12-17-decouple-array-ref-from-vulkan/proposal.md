## Why

T8b 在纯线程管理器中实例化 array_ref 的 front 时出现 C3861。通用头还隐式依赖上游提供大小、类型特征等标准定义，导致独立使用受模块组合和头文件顺序影响。

## What Changes

- US1 改用标准断言并直接包含所需的标准头，保留视图的二进制布局和借用语义。
- US2 在纯 C++ 翻译单元中验证头首包含、单项和指针视图，再回归实际调度与图形消费端。

## Non-goals

不重写 CASTL，不新增所有权，不放宽空视图首尾访问条件，不改变现有转换重载。

## Capabilities

### New Capabilities

- `standalone-array-view` — 使只读数组视图可在没有图形后端和预编译头的模块内直接使用。

### Modified Capabilities

无。

## Impact

M1 计划在香港时间 05:20 前完成。涉及CACore、CoreTests、ThreadManager 及设计手册。
