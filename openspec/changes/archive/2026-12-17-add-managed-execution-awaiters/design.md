## Context

T4b，依赖 T4a。RunAsync 与 ParallelMapAsync 已能交付结果，普通 Task 完成无法指定随后脚本代码的执行位置。

## Goals / Non-Goals

目标是通过 scene.Tasks 显式切换异步脚本下一段的执行位置。不让普通 await 自动保留线程亲和性，不授予场景或 GPU 写权限，不引入自定义通用 Task 类型。

## Decisions

### 执行前复核（2026-12-17）

T4a 的 PostContinuation 将接纳与回调退出分开计数。每次 GetAwaiter 创建独立等待状态，成功时总是入队，已取消的请求可直接在 GetResult 观察取消。拒绝时由等待状态保存异常并恢复失败路径，禁止从 OnCompleted 抛出普通投递异常。实际游戏程序集验证使用 TestScopedScriptTasks 的准备和应用两个阶段，在两次 Tick 之间由原生测试宿主显式限量推进主队列，避免主线程同步阻塞自身。

### 显式切换语义

建议在 scene.Tasks 上提供 SwitchToMainThread、SwitchToWorker、SwitchTo(executor)，支持 CancellationToken。使用自定义 awaitable 将状态机续体直接交给 T4a。仅完成 TaskCompletionSource 会让恢复位置受外部上下文影响。首版即使同目标也排队，保证串行通道 FIFO，并避免内联递归。串行意味着互斥，连续两次可能由不同 Worker 执行。

### 错误与访问权

切换成功只约束下一段同步代码，随后普通 await 按其自身语义执行。验证执行器归属，拒绝和参数错误可观察，取消经 GetResult 传出。拒绝时也要使异步方法退出，避免从注册方法抛出未捕获异常。失败路径不承诺目标亲和性。场景写入继续经 TryCommit 校验。示例覆盖后台计算、主线程归并及串行资源缓存。

## Risks / Trade-offs

旧脚本仍可能长时间挂起。只对引擎接纳和跟踪的恢复负责，验证旧程序集排空及替换后零写入，不承诺任意第三方等待可取消。

## Migration Plan

以加法方式交付，保留已有 RunAsync、ParallelMapAsync 和 CreateSerialExecutor。回退公开入口时同步回退示例。
