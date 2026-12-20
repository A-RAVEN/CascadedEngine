## Why

S14 · Slang 的 CompileLayout 与 Compile 都会链接程序并生成字节码，前者跳过入口元数据和字节码保存，后者又不保留生成器所需的完整参数投影。下游无法从一次成功编译取得相互匹配的程序与反射。

## What Changes

- [US1] 为同一模块、变体及目标提供一份可在编译任务结束后持有的结果。
- [US2] 让反射导出和库构建按需读取这份结果，保留各自的适用范围、错误诊断及旧入口。

## Capabilities

### New Capabilities

- `shader-compile-artifacts` 规定一次目标编译同时保留程序、反射和可用的参数投影。

### Modified Capabilities

无。沿用 shader-target-layouts 与 nested-resource-lowering。

## Non-goals

不更改 shLib-v3 或语言接口，不负责目录遍历、缓存和工程发布。

## Impact

承接已归档的 S6～S13。涉及Interface/ShaderCompiler、ShaderCompilerSlang、ShaderLibraryCompiler 及双目标反射测试。
