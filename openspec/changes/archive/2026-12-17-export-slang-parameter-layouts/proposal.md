## Why

Mesh3D 手写 64 与 80 字节的缓冲以及矩阵转置，现有 ShaderStructData 描述绑定，无法直接核实结构化缓冲元素、矩阵方向和数组步长。需要从实际编译器导出可复验的布局。

## What Changes

- US1 为 ShaderLibraryCompiler 提供显式的离线 Slang 参数布局导出入口，保留每个目标的原始证据。
- US2 用 Mesh3D 与覆盖数组、资源和非方阵的样例校验偏移、步长、诊断与重复生成。

## Non-goals

不改变 .shLib 格式、现有着色器导入、运行时反射或 C# 公开接口。

## Capabilities

### New Capabilities

- `shader-parameter-layouts` — 面向代码生成的双目标着色器布局导出。

### Modified Capabilities

无。

## Impact

S1 计划在香港时间 02:36 前完成。涉及ShaderCompilerSlang、ShaderLibraryCompiler、独立测试与网页文档。
