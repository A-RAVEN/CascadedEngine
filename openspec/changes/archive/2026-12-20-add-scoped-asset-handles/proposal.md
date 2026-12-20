## Why

多个实体可以引用同一份项目数据。ECS 的值组件要求 unmanaged，直接保存资源对象或路径字符串会破坏约束。场景持久身份与运行时访问也需要分开。

## What Changes

- 在托管资产层提供类型化、限定作用域的值句柄，允许从已登记的游戏数据资源取得句柄并解析当前值。AssetHandle<T> 可直接充当普通值组件，不需要额外身份组件。
- 让默认句柄、跨作用域、释放、同路径重建和脚本重载有明确的失效或回退行为。
- 复用 AssetDatabase 与 GameResourceReload 的登记和候选切换，检查未保存的共享值与旧程序集回收。

## Non-goals

不持久化句柄，不取代 3D-08 的稳定资源引用。不为材质单建资产库，不要求所有资源类型立即接入，不涉及 GPU 资源、Shader 和编辑器控件。

## Capabilities

### New Capabilities

- `scoped-game-asset-handles` — 已登记游戏数据资产的类型化访问、失效和重载隔离。

### Modified Capabilities

无。

## Impact

MAT-02，可与 MAT-01 并行。首批覆盖由已有生成器登记的游戏数据资产，涉及 Scripting/Managed/Assets、脚本重载边界和 GameScriptReload 夹具。资产模块不引用 ECS。
