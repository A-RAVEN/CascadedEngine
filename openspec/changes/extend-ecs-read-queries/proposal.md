## Why

工程希望用组件类型区分材质。按位姿、网格和材质取交集时，Packages/Ecs 的 World.Read 目前只提供两个只读参数，调用方需要自己补查其余必需组件。

## What Changes

- 为 World.Read 增加三项和四项只读交集，复用现有组件池与实体有效性规则。
- 用已有 Has 和 TryGet 在命中行上表达排除项与可选项，给出带空标记、缺失组件和相同数据形状的用例。
- 保持只读查询的修订号、回调寿命及异常退出行为。

## Non-goals

不改变写查询、分块写回、调度器或存储布局。不将材质、资产或图形接口引入 ECS 包。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `managed-ecs` — 增加三项和四项只读查询及其与成员检查的组合契约。

## Impact

MAT-01，可独立实施。涉及 Packages/Ecs、Test/EcsCore 和现有 EcsGame 回归。供工程的可见性、物理、绘制等系统复用。
