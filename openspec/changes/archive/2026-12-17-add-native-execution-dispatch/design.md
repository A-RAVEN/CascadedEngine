## Context

T3a，T1、T2 已归档。TryPostWorker 只覆盖后台投递。现有 NewTask 与 Execute 分步构图无法为外部续体提供统一的接纳结果，取消普通节点还可能跳过必要收尾。

## Goals / Non-Goals

目标是原生作用域向主线程、后台或具名队列可靠投递一次性回调。不增加固定线程，不暴露 stdexec 类型，不修改现有 NativeWorkerScope C ABI。

## Decisions

### 执行前复核（2026-12-17）

当前唯一实现为 TaskScheduler_Impl。公开 ExecutionTarget::Main()、Worker()、Named(name) 与 PostResult。TryPostWorker 保留原签名并转发。空回调单独拒绝。关闭后停接，单纯 RequestCancel 不撤销必须交付的通知。接纳只承诺触发一次，错误由 RethrowIfFailed 观察。核对 WorkerDispatcher、NativeWorkerScope、延迟注入及测试替身。构造回调参数时可能发生的异常仍由调用方处理。

### 选择目标和接纳点

为 TaskScheduler 增加 TryPost(target, callback) 一类的一步式操作。用目标种类区分初始化主线程、纯后台和注册名，具名队列继承其成员表。CommonTask 允许主线程协助，不能代替纯后台。保留 TryPostWorker 并共用发布逻辑。拒绝原因至少区分目标无效、无容量、作用域关闭和发布失败，供上层选择错误或停止。

### 所有权和收尾

复用 T1 必须执行的节点路径。停接与计数在同一同步边界内裁决，插入失败撤销计数并在锁外释放捕获。发布后不再解引用节点，允许回调先于投递返回。取消请求由适配器转为停止结果，不能跳过已接纳的通知。等待者只协助有权消费的队列。

## Risks / Trade-offs

回调内重入或释放最后一个作用域引用可能死锁。保留自等待诊断，用闸门交错测试并在锁外调用用户代码。主线程任务依赖宿主推进，关停前必须由所属线程处理。

## Migration Plan

先验证旧入口再接入新入口，若出现漏结算则回退统一投递实现及其调用方，保留 T1 接口。
