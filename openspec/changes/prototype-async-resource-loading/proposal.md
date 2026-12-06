## Why

任务调度正确性修复已经归档。下一项选型需要回答一个具体问题：加载网格时，后台读取和解码、主线程发布以及场景中途关闭，各需要引擎维护多少调度和生命周期代码？现有 CAMH 网格与同步加载器提供了可逐字节核对的样本。

## What Changes

- 提供一个原生、场景作用域内的 `LoadMeshAsync(scope, path)` 原型。调用方能区分成功、带路径和阶段的失败、因场景关闭而停止。
- 让现有 `ThreadManager` 和候选 NVIDIA `stdexec` 各自驱动同一条加载链。在相同输入、主线程发布点和取消时序下运行同一套验收。
- 记录两种实现的接入代价和可复跑证据，给出资源加载是否采用 `stdexec` 的结论，供后续 C# 任务接口设计使用。

## Capabilities

### New Capabilities

- `async-mesh-loading-prototype` 覆盖 CAMH 网格异步加载、主线程发布、作用域关闭及两种后端的对照验收。

### Modified Capabilities

无。

## Non-goals

C# 绑定、通用任务框架、帧内 ParallelFor 基准、网格 GPU 上传及编辑器模型放置分别留给后续 change。本批沿用已有资产格式与同步登记策略。

## Impact

涉及 `ThreadManager`、原生测试入口及原型专用构建目标。格式和结果对照来自 `Scripting/Managed/Assets/Mesh.cs`、`AssetDatabase.cs`。原型在原生作用域内发布可查询的网格结果，产品资产登记继续由现有 C# 门面负责。候选库仅由对照目标依赖。
