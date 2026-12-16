## Why

AsyncMesh 的 Schedule 只包装原型队列。引擎模块需要能组合的 scheduler 并共享现有线程预算。

## What Changes

- US1 从网格原型提取可选适配模块，验证实际 stdexec 的调度与组合。
- US2 覆盖错误、停止及操作寿命，复跑同一网格的 TaskGraph 对照。

## Non-goals

不把依赖放进默认构建、基础头或 C ABI，不切换正式资源加载路径，不再创建线程池。

## Capabilities

### New Capabilities

- `native-execution-schedulers` — 可选的引擎队列 scheduler 与 sender 完成协议。

### Modified Capabilities

无。

## Impact

T3b，依赖 T3a。预计 55 分钟，包含复核、验证与归档。

可选 CMake 目标、ThreadManager 接口、Test/AsyncMesh 与原生验收。沿用锁定的 NVIDIA/stdexec v0.11.0。
