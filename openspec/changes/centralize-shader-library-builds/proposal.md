## Why

S15 · Vulkan 和 D3D12 导入器各自枚举文件、设置编译器并驱动整个编译流程。两条路径的输入和失败处理容易漂移，也无法把已编译的模块交给别的消费者。

## What Changes

- [US1] 建立可独立调用的 ShaderBuild 模块，按请求收集模块、统一编译配置并调度 S14 产物。
- [US2] 让两个后端通过公开入口接收编译结果，继续负责专用布局、程序去重、校验及库发布。原生导入及命令行入口复用该路径。

## Capabilities

### New Capabilities

- `shader-library-builds` 规定统一编译计划与按目标装配的职责。

### Modified Capabilities

无。沿用 shader-importer-goldens 及 shader-library-mounts。

## Non-goals

不把后端类型放入公共编译接口，不引入图形设备或编译常驻进程，不变更现有库格式。

## Impact

依赖 S14（`unify-shader-compile-artifacts`）。涉及ShaderCompiler、两端 ShaderImporter、ShaderLibraryCompiler、编辑器资源导入和 CMake 宿主库构建。
