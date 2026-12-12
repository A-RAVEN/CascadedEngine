## Why

工程绘制入口和 Jolt 分别需要随脚本版本登记能力、在试玩结束或版本退休时释放资源。下一步 ECS 也会遇到这些问题。先用独立的纯 C# 包验证通用生命周期，可以避免每个包都要求宿主增加专用分支。

## What Changes

- 工程通过现有项目引用引入 Package，在游戏入口显式组合 Module。包通过公开的托管接口提供或消费强类型能力。
- 每个脚本版本独立校验注册和依赖，每轮游戏会话创建独立实例。启动失败逆序回收，候选登记失败沿用旧版本。
- 用纯 C# 计数与采样模块验证跨包依赖、反复试玩、移除引用和编辑器重载。

## Non-goals

不实现 ECS、System 调度、包分发或版本求解。不迁移现有渲染和 Jolt 入口，不修改原生模块管理器，不提供跨轮状态迁移。

## Capabilities

### New Capabilities

- `managed-game-modules`：工程显式组合托管模块、校验能力依赖、管理会话实例及版本隔离。

### Modified Capabilities

无。沿用 `editor-game-script-reload` 的切换时机和 `module-lifecycle` 的逆序释放原则，原生模块行为保持不变。

## Impact

涉及 `Scripting/Managed` 中的 GameScriptVersion、GameAssembly、游戏会话和编辑器试玩路径，新增独立测试工程与回归检查。已有 IGameScript 实现无需改动。无新增原生 ABI 或外部运行时依赖。
