## Why

编辑器需要让用户直接把 .mat 交给实体，并在场景中看到共享参数和单体覆盖各自的效果。需要把通用资产、场景编辑和 ECS 查询接通。

## What Changes

- 工程声明两种同后缀的材质资产，提供创建菜单、字段编辑和实体挂载。
- 将持久引用投影为直接可查询的 AssetHandle<T>，支持换类型、局部覆盖、撤销、保存重开和试玩隔离。
- 在真实编辑器中验证未保存改动的画面、引用错误和恢复。

## Non-goals

不要求引擎认识材质类型或预设 Shader。可选预览球、合批和性能优化独立安排。

## Capabilities

### New Capabilities

- `ecs-material-editing` — 材质资产在编辑、预览和试玩中的完整使用流程。

### Modified Capabilities

无。

## Impact

MAT-05，依赖 MAT-04、ASSET-01～04、3D-04。工程和测试负责材质样例，通用模块只提供公开能力。
