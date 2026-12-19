## Why

Slang 2026.24.2 的 multi 和 mixed 都暴露 12 项纹理范围，直出 SPIR-V 仍违反 04655。仅修改 CPU 端索引无法改变目标类型。

## What Changes

- 在编译器所属模块对受影响的定长资源路径做语义等价的展平，保留原有逻辑声明、作用域及组合索引。
- 校验并发布真正供后端使用的最终字节码与对应映射，避免工具和库导入分叉。

## Capabilities

### New Capabilities

- `nested-resource-lowering` — 保留多维资源语义并生成合法的 Vulkan 产物。

### Modified Capabilities

无。

## Impact

S12 · 保留多维资源语义并生成合法的 Vulkan 产物。依赖 S6、S8、S10。涉及 ShaderCompilerSlang、ShaderLibraryCompiler、Vulkan 导入路径、两语言生成契约。

## Non-goals

不要求开发者把二维数组改成一维，不承诺无界数组或额外的非一致索引能力，不改写 DXIL 原生布局。
