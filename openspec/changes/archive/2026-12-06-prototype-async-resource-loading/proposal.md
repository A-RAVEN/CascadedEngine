## Why

真实网格加载可以检验两种调度实现能否把数据交给任意消费者。资源就绪、调用方选择在哪里继续执行、场景何时允许写入，是三个独立决定。现有 CAMH 网格与同步加载器提供了可逐字节核对的样本。

## What Changes

- 提供原生 `LoadMeshAsync(path, stopToken)` 原型。调用者在数据就绪时取得可跨线程持有的只读网格，或者收到带路径和阶段的错误、协作停止结果。
- 允许调用者组合后续任务并选择执行器。用场景消费任务验证局部写入与关闭之间的同步，并用独立消费者验证网格寿命。
- 用相同输入、消费者和取消时序比较现有 `ThreadManager` 与 NVIDIA `stdexec`，记录可复跑证据及接入代价，给出资源加载的选型建议。

## Capabilities

### New Capabilities

- `async-mesh-loading-prototype` 涵盖执行线程无关的异步网格加载、消费位置选择和消费者关闭。

### Modified Capabilities

无。

## Non-goals

本批范围限于 CPU 网格与原生消费用例。C# 绑定、通用场景并发框架、帧内 ParallelFor 基准、网格 GPU 上传及编辑器模型放置留给后续 change。

## Impact

涉及 `ThreadManager`、原生测试入口及原型专用构建目标。格式和结果对照来自 `Scripting/Managed/Assets/Mesh.cs`、`AssetDatabase.cs`。候选库仅由对照目标依赖。
