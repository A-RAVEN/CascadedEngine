## Why

S17 · 单次请求内复用仍会在下一次保存或重新启动工具时编译全库。项目同时包含共享头、模块导入及平台条件分支，单查入口文件时间无法保证结果正确。

## What Changes

- [US1] 从实际编译记录依赖与解析环境，为每种目标及变体建立本地、可丢弃的编译缓存。
- [US2] 在 S16 共享构建中验证缓存、按依赖选择重编、隔离并发写入，保留可解释的编译次数与失效原因。

## Capabilities

### New Capabilities

- `shader-build-cache` 规定跨构建请求复用可验证的编译产物。

### Modified Capabilities

无。已有命令和产物的可观察语义保持不变。

## Non-goals

不缓存运行时 GPU 对象，不引入远程缓存、分布式服务或额外运行时文件依赖。

## Impact

依赖 S16（`share-shader-artifacts-with-codegen`）。涉及ShaderCompilerSlang 依赖采集、ShaderBuild、本地缓存目录及命令行构建报告。
