## Why

Mesh3D 依靠人工维护缓冲大小、矩阵转换和字符串绑定。SPIR-V 与 DXIL 可能只对齐不同，也可能是实质性字段错位，需要在生成阶段区分并给出可定位的失败。

## What Changes

- US1 在 Tools/CodeGen 提供消费 S1 两份 JSON 的独立着色器后端，生成显式字节布局、数组和强类型绑定入口。
- US2 用实际 .NET 编译、内存读数和负例证明布局、主序转换、标识冲突与目标间差异。

## Non-goals

不经 libclang 解析 Slang，不依赖其他运行时反射包，不更改原生槽位或覆盖现有通用接口。

## Capabilities

### New Capabilities

- `managed-shader-generation` — 从兼容的双目标参数布局生成可验证的 C# 数据与资源绑定。

### Modified Capabilities

无。

## Impact

S2 计划在香港时间 03:10 前完成。涉及Tools/CodeGen、ShaderLibraryCompiler 反射产物、ShaderParameters 测试与设计网页。
