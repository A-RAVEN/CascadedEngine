## Why

早期容器试验发现公开的引用可能在写入后继续被使用，临时转换表会打破这一行为。两个后端还会遍历、按名查找或借用整张表，先验证这些访问模式与实际成本才能判断是否值得逐步解耦。

## What Changes

- US1 在真实图上验证借用、按名访问、遍历和写后可见性，核实双后端和生成绑定依赖。
- US2 对照直接查表和无状态只读操作的读取消耗，复跑真实绘制并发布证据。

## Non-goals

保留全部公开容器类型、绑定写法、反射格式和生产执行路径。

## Capabilities

### New Capabilities

- `graph-binding-read-access` — 明确 GPUGraph 绘制绑定的只读依赖与兼容边界。

### Modified Capabilities

无。

## Impact

E0b 计划在香港时间 07:30 前完成。涉及GPUBackendTester、图形绑定测试与文档。
