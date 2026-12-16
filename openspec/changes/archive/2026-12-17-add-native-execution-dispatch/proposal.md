## Why

TryPostWorker 只覆盖后台投递。现有 NewTask 与 Execute 分步构图无法为外部续体提供统一的接纳结果，取消普通节点还可能跳过必要收尾。

## What Changes

- US1 提供主线程、纯后台和已注册具名队列的显式投递，返回可区分的接纳或拒绝结果。
- US2 固定接纳、取消、回调退出和关停的先后关系，保持旧入口的语义。

## Non-goals

不增加固定线程，不暴露 stdexec 类型，不修改现有 NativeWorkerScope C ABI。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `native-task-scheduling` — 新增要求，原生作用域向主线程、后台或具名队列可靠投递一次性回调。

## Impact

T3a，T1、T2 已归档。预计 35 分钟，包含复核、验证与归档。

ThreadManager、TaskScheduler、WorkerDispatcher、原生调度与作用域回归。新增接口需覆盖所有实现和测试替身，原生使用者一起重编。
