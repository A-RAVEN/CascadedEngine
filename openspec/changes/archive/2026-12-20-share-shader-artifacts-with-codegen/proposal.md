## Why

S16 · 工程启用双目标参数生成时，Python 逐模块启动 --reflect，随后导入器再次编译相同输入。两次读取之间若修改源码，生成代码和库还可能来自不同的内容。

## What Changes

- [US1] 在 S15 的同一构建请求中合并工程清单与库模块，按输入去重，将 S14 反射交给现有 Python 生成器。
- [US2] 保留独立生成、只读检查、无清单导入及可选原生输出，为编辑器提供成套候选产物。

## Capabilities

### New Capabilities

- `shader-build-codegen` 规定共享编译结果完成项目参数生成和库装配。

### Modified Capabilities

明确 shader-library-builds 的单目标纯库请求和额外参数投影的区别。沿用 project-shader-generation 和 typed-shader-objects。

## Non-goals

不要求独立启动的两个命令在内存中共享状态，不做持久化缓存和编辑器激活。

## Impact

依赖 S15（`centralize-shader-library-builds`）。涉及ShaderBuild、ShaderLibraryCompiler、Tools/CodeGen、工程生成命令、构建脚本和项目导入入口。
