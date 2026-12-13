# generated-graph-builders Specification

## Purpose
TBD - created by archiving change generate-gpu-graph-builders. Update Purpose after archive.
## Requirements
### Requirement: 按原生声明生成可组合录制方法

CodeGen MUST 从显式选择的 C++ 录制类型生成同名工厂、链式方法、重载和默认参数。不得要求工程拼写内部字段或维护逐方法手写 C# 实现。

#### Scenario: 同一批次多次绘制
- **WHEN** 独立游戏程序集用 RenderPass.New、Batch、VertexStream、DrawCall 和 Draw 录制左右两个物体
- **THEN** 图只有一次清屏、一个光栅 Pass、一个 Batch 和两个顺序正确的 Draw，读回两物体及背景均符合原生基准

### Requirement: 记录的复制、默认值与错误行为

生成路径 MUST 保持 C++ 追加时的值语义、资源存活期和默认参数。无效输入不得留下半个 Pass。

#### Scenario: 改变已追加的绘制
- **WHEN** 追加默认实例数的 Draw，修改同一构造对象后再追加索引绘制，另尝试使用过期句柄
- **THEN** 首条仍为一次非索引实例，第二条的偏移和计数匹配原生，失效引用被定位且图中已完成的 Pass 数不变

### Requirement: 相同输入的跨语言验证与选择依据

交付 MUST 包含原生对照、两后端结果和可复跑的成本记录。

#### Scenario: 混合图和规模对比
- **WHEN** 执行含多批、深度、参数、传输与计算的图，并在 1、100、1000、10000 次绘制时比较三种调用路径
- **THEN** 两端阶段和输出一致，报告列出环境、样本数、CPU 中位数与 P95、分配字节、跨界次数和选型依据，GPU 等待单列
