## Why

合成短任务无法反映 ECS 快照、计算和提交的总成本。需要真实组件输入和会话失效对照，确认局部计算节省是否足以抵消采集、归并和整批写回的代价。

## What Changes

- US1 使用同一批实体、固定步长和组件快照，对照托管与原生计算。
- US2 验证失效批次零提交，区分计算、跨语言及端到端成本。

## Non-goals

不迁移世界存储，不让原生任务持有托管世界，不改正式更新调度。

## Capabilities

### New Capabilities

- `ecs-execution-workloads` — 用 ECS 更新验证串行、分块和执行器的正确性与成本。

### Modified Capabilities

无。

## Impact

T6a，依赖 T3b、T4b，T5 结论不阻塞。预计 40 分钟，包含复核、验证与归档。

Managed ECS、scene.Tasks、独立原生对照及调度报告。复用已有 managed-ecs 的身份和批量提交规则。
