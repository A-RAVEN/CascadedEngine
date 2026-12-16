## Why

现有并行移动基准把场景提交、逐实体失效检查和写入合并，无法区分多次查池与场景投影的负担。先把所有者线程路径分开测量，才能判断批量写回是否值得引入。

## What Changes

- US1 在真实 World 与 SceneProjection 上测量稠密、稀疏及空交集，比较逐实体查找与批量查询捕获。
- US2 用独立进程配对、输出校验、可离线重放报告和失效验收，给出后续优化的判断标准。

## Non-goals

本次只改测试和文档，不改变 World、任务调度、默认移动模式或投影逻辑。

## Capabilities

### New Capabilities

- `ecs-writeback-measurement` — 可重复测量 ECS 所有者线程上查询、校验、写回和场景投影的独立成本。

### Modified Capabilities

无。

## Impact

T7a 计划在香港时间 04:40 前完成。涉及EcsBenchmark、已有执行负载对照工具、网页和路线图。
