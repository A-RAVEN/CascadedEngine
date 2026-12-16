## Why

T7a 测量显示只有少量对象运动时完整投影仍扫描并覆盖所有静止对象。游戏可以明确知道由模拟控制的对象，因此有必要分离一次性选择成本和逐帧位置投影，同时保护外部对其它对象的编辑。

## What Changes

- US1 在可选玩法适配器中提供可复用的 UUID 投影集合，保护重排、替换、删除及运行时句柄失效。
- US2 以相同逻辑世界比较完整与按需投影的初始化、稳定和重排成本，验证未选对象的位置不被覆盖。

## Non-goals

不增加全局脏标记，不改宿主、场景格式或默认全量投影行为，不为尚未提交的并行结果做投影。

## Capabilities

### New Capabilities

- `selective-scene-projection` — 按明确的场景 UUID 集合选择需要从 ECS 投影的位置。

### Modified Capabilities

无。

## Impact

T7c 计划在香港时间 07:45 前完成。涉及可选 Movement 示例、EcsGame 和 EcsBenchmark 测试及网页。
