## Why

工程或包声明碰撞盒、刚体参数时，现有资源生成器面向独立资产，无法直接为附属实体的值生成读写和字段编辑入口。

## What Changes

- 复用 Scripting/AssetGenerator 的 Roslyn 生成路径，提供稳定组件 ID、版本、字段描述、强类型读写和编辑访问。
- 让脚本版本显式汇总工程和包提供的描述，对冲突或非法声明给出诊断。

## Non-goals

不创建独立资源工厂，不引入场景格式变更、反射序列化、ImGui、ECS 或 Jolt 依赖。

## Capabilities

### New Capabilities

- `generated-scene-components` — 组件声明、生成代码、跨包登记和隔离。

### Modified Capabilities

无。

## Impact

3D-02。覆盖 Scripting/Managed、游戏与包的生成器引用、GameScriptVersion 和重载测试。与 3D-01 可并行，向量使用 System.Numerics.Vector3。
