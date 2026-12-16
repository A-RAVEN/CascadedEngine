## Why

单个 CAMH 网格不能验证跨资源依赖、局部失败与多个消费者关闭时的寿命。需要实际资源组合的可复测证据。

## What Changes

- US1 构建有独立分支和依赖汇合的真实资源样本，比较调度与消费成本。
- US2 注入文件失败、取消和场景替换，核对旧结果保护、跨线程持有和释放。

## Non-goals

不改正式资源管理器、缓存协议、GPU 上传或图形后端。

## Capabilities

### New Capabilities

- `resource-execution-workloads` — 网格、纹理与材质的联合加载、汇合与场景消费对照。

### Modified Capabilities

无。

## Impact

T6b，依赖 T3b、T4b，按计划排在 T6a 后。预计 40 分钟，包含复核、验证与归档。

AsyncMesh、项目资源读取与解码、脚本任务和资源测试。复用只读结果及场景受保护提交。
