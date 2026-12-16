## Context

T3b，依赖 T3a。AsyncMesh 的 Schedule 只包装原型队列。引擎模块需要能组合的 scheduler 并共享现有线程预算。

## Goals / Non-Goals

目标是可选的引擎队列 scheduler 与 sender 完成协议。不把依赖放进默认构建、基础头或 C ABI，不切换正式资源加载路径，不再创建线程池。

## Decisions

### 执行前复核（2026-12-17）

已核对本地 out/stdexec-mesh 与锁定版本一致。抽出独立的 ThreadManager_Execution 接口目标，显式设置 CASCADED_STDEXEC_SOURCE 时启用，兼容原 CASCADED_MESH_STDEXEC_SOURCE。ExecutionScheduler 持有 T3a 作用域和目标，发出成功时才保证目标线程。无后台容量和无效队列走带 PostResult 的错误通道，关闭和取消走 stopped。用测试专用构建注入发布失败和回调早完成，避免用真实内存耗尽触发验证。

### 可选依赖与队列身份

沿用 AsyncMesh 锁定的 fc5937a544db908edbde37c9aa67b8d308e6a788 与本地头文件入口。用可选 CMake 目标隔离模板和编译选项，未启用时无需网络。scheduler 值携带作用域寿命及目标身份，比较时区分实例与队列。单独的 static_thread_pool 会绕过既有线程预算。

### 启动和完成

以实际 stdexec scheduler 概念、schedule、then、continues_on 和 when_all 编译运行验证。connect 持有 receiver，start 才向 T3a 投递。读取 receiver 环境停止令牌，启动前及执行前检查。停接或取消进入 stopped，错误目标、发布异常进入 error，成功在目标位置交付 value。终态通知可同步销毁操作，通知后不得访问其成员。调用方持有操作直到终结，业务异常由组合算法传递。

## Risks / Trade-offs

关闭与 stop 同时到达可能重复完成。单一终态仲裁并核对析构计数。等待主线程任务时避免在所属线程无推进地 sync_wait。

## Migration Plan

先接测试目标，再让可选网格样例使用共享适配。关闭选项后默认 TaskGraph 和原网格测试仍可独立编译运行。
