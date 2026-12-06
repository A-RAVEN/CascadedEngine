## Why

批量文件 I/O 和 C# 渲染宿主已依赖原生调度器。Debug 探针中，仅绑定 worker 4 的队列连续三次等待 4 秒超时，外部线程执行了主线程任务，等待未发出事件的任务提前运行；向更多子系统开放任务接口前，应先让这些行为可验证。

## What Changes

- 修复专用队列唤醒和主线程任务归属，区分注册 worker 与外部等待者。
- 让帧事件与任务依赖共同决定任务何时可运行。
- 验证同一调度器两批异步任务均恰好执行一次，且 `WaitAll()` 在两批完成后返回。该项来自代码审查，先测量现状，再按结果修复。
- 建立经过公开接口、具有进程超时的 CPU 回归用例，覆盖现有隐式提交和协作等待用法。

## Capabilities

### New Capabilities

- `native-task-scheduling` 定义原生任务队列的线程归属、事件放行和批次完成语义。

### Modified Capabilities

无。

## Non-goals

异步资源加载、`stdexec` 选型、C# 游戏脚本任务接口和并行性能调优另行交付。

## Impact

主要涉及 `ThreadManager` 的调度器、队列、节点与事件管理，以及 CPU 测试入口。通过 `IOManager_FS` 批读写和 C# 渲染宿主的既有调用检查兼容性。[近期优先级](../../../../docs/ROADMAP.md)
