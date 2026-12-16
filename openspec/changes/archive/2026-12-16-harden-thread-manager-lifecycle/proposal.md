## Why

ThreadManager 的初始化固定为一个主线程和四个后台 Worker。未注册的队列名可能产生没有对应队列的索引，普通任务抛错可能跳过依赖结算，而自行驱动 RunFrame 的宿主缺少显式处理主线程任务的入口。

## What Changes

- US1 让宿主配置线程预算，校验队列成员、名称与投递目标，保留已有队列的执行权限。
- US2 给原生任务作用域定义接纳、异常、协作取消、失败传播和关闭语义，验证嵌套等待、事件等待与并发关停。
- US3 提供主线程主动处理任务的有界入口，验证自行推进的宿主和原有 Run 循环。清理相关路径中废弃的队列实现与失效引用。

## Non-goals

不建立专职渲染线程，不改变 GPU 同步、场景写权限、现有 C ABI 或 C# 公开接口。不引入 stdexec，不替换任务图。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `native-task-scheduling` — 补充线程配置、任务终态、生命周期和主线程处理契约，保留既有依赖、帧事件、等待和亲和性规则。

## Impact

多线程第一批 T1，在 T0 归档后复核。涉及 ThreadManager、WorkerDispatcher、原生宿主与测试。扩展 C++ 能力时同步重编同仓模块，保持旧调用方式和 native-worker-scopes、scoped-script-tasks 的接纳与退出保证。
