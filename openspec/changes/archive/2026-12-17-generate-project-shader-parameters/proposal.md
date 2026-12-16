## Why

目前 Mesh3D 的脚本把资源目录、模块名、命名空间和类名写死。其他项目需要手工导出两种布局并多次调用生成器。逐个覆盖还会在最后一个模块出错时留下混合版本，容易把参数错误带进绘制阶段。

## What Changes

- US1 工程显式列出同库模块及其 C# 类名，通过统一命令反射、交叉验证并生成一份完整的 .g.cs。
- US2 复用现有生成器并迁移 Mesh3D，通过只读检查、冲突与失败保护和实际工程编译验证兼容性。

## Non-goals

不扫描用户工程、不引入运行时 Python 依赖、不自动删除旧文件，不扩展 Slang 支持的类型或改变图形 API。

## Capabilities

### New Capabilities

- `project-shader-generation` — 为一个工程中的多个 Slang 模块提供一次生成或检查 C# 参数的入口。

### Modified Capabilities

无。

## Impact

S5 计划在香港时间 06:25 前完成。涉及Tools/CodeGen、示例生成命令、Mesh3D、渲染夹具和网页手册。
