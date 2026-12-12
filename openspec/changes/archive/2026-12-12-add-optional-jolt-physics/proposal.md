## Why

游戏工程需要一种按需引入 3D 物理的方式。Jolt 在模拟中动态产生细粒度任务，适合检验引擎 worker 池面对外部原生库时的并行度、调度开销和退出行为。

## What Changes

- 宿主显式注入原生 worker C ABI。外部库可查询调用线程归属、从 C++ 提交工作、独立收尾。补齐调度器提交失败时的回滚保障。
- 提供工程可引用的 C# Jolt 包及其原生库。游戏代码持有世界、创建刚体、推进固定步长、读取位姿。移除全局构建配置和 GPU 测试程序对 Jolt 的历史依赖。
- 工程显式选择物理对象的使用期限，可跨多轮试玩复用或按轮释放。宿主在候选失败、版本退休与退出时兜底回收。
- 增加无窗口物理验收，覆盖单 worker 长时间连续步进、提交失败和实际物理计算并发，比较单线程、引擎共享池和 Jolt 自带池。

## Capabilities

### New Capabilities

- `native-worker-scopes` — 工程原生模块可通过版本化 C ABI 查询 worker 归属、按作用域提交和回收任务，拒绝提交后数据仍由调用方持有。
- `optional-jolt-physics` — 工程自选的 Jolt 包、脚本物理世界及原生任务适配。

### Modified Capabilities

- `editor-game-script-reload` — 候选失败和旧版本退出时，回收该版本拥有的原生模块工作后才能释放其代码和状态。

## Non-goals

完整物理编辑器、通用多后端物理抽象、ECS 刚体组件、场景自动同步、物理世界序列化、运行中物理状态迁移和更换正在加载的原生 DLL 二进制留给后续需求。

## Impact

涉及 `ExternalLib`、`GPUBackendTester`、`ThreadManager`、`CSharpHost`、托管脚本宿主、工程包部署及 CPU 验收。沿用 Jolt 5.2.0、现有 worker 池、工程依赖解析与脚本代际回收机制。
